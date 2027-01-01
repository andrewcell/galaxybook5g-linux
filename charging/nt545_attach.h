/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Adapter attachment after boot for the NT545XLA.
 *
 * Both USB-C ports have a PD controller at 0x33 behind their own bus. It
 * negotiates 5 V by itself. The host selects a better offer, closes the
 * consumer switch and programs the BQ25710 input limit. The order and the
 * limits per voltage follow Samsung's Windows driver (EmuEC.sys).
 *
 * All hardware access goes through struct nt_hw, so test_attach.c runs this
 * file against a simulated board with injected faults.
 */
#ifndef NT545_ATTACH_H
#define NT545_ATTACH_H

#include "nt545_policy.h"

#define NT_REG_STATUS	0x20
#define NT_REG_OPTION0	0x12
#define NT_REG_CURRENT	0x14
#define NT_REG_VOLTAGE	0x15
#define NT_REG_HOST	0x3f

#define NT_HOST_LOW	0x0900	/* 450 mA until the supply is verified */
#define NT_SOFT_MA	512	/* vendor precharge current */
#define NT_SOFT_S	15
#define NT_MAX_ATTEMPTS	2	/* per attachment */

struct nt_port {
	unsigned char state[4], lp[4], cp[4], caps[32];
	unsigned int rdo;
};

struct nt_hw {
	void *ctx;
	int (*port)(void *ctx, int i, struct nt_port *p);
	int (*select)(void *ctx, int i, int pos);	/* request an offer */
	int (*sw)(void *ctx, int i, int on);		/* consumer switch */
	int (*get)(void *ctx, int reg);
	int (*set)(void *ctx, int reg, int val);	/* verified write */
	int (*vbus)(void *ctx);				/* mV, 0 below 3.2 V */
	void (*wait)(void *ctx, int ms);
};

struct nt_offer {
	int pos, mv, ma;
};

struct nt_session {
	int port;		/* -1 without a contract to supervise */
	int opened;		/* switch closed by this driver */
	unsigned int rdo;
	struct nt_offer offer;
};

enum nt_link {
	NT_LINK_NONE,		/* no adapter on either port */
	NT_LINK_WAIT,		/* negotiating or not usable */
	NT_LINK_READY,		/* contract present, switch open */
	NT_LINK_ON,		/* contract present, switch already closed */
	NT_LINK_FAULT,		/* short, moisture or switch conflict */
};

static inline unsigned int nt_le32(const unsigned char *b)
{
	return b[0] | b[1] << 8 | b[2] << 16 | (unsigned int)b[3] << 24;
}

static inline int nt_zero4(const unsigned char *b)
{
	return !(b[0] | b[1] | b[2] | b[3]);
}

/* P C D COL. EmuEC during regular Windows charging: 00 01 00 01. */
static inline int nt_cp_on(const struct nt_port *p)
{
	return !p->cp[0] && p->cp[1] == 1 && !p->cp[2] && p->cp[3] == 1;
}

static inline int nt_port_bad(const struct nt_port *p)
{
	return (p->state[3] & 0x60) || (p->lp[0] & 0xa8) != 0xa0;
}

static inline int nt_port_sink(const struct nt_port *p)
{
	return p->state[0] == 0x15 && p->state[3] == 0x19;
}

static inline int nt_vendor_limit(int mv, int ma)
{
	int uw, cap;

	if (mv <= 5000) {
		uw = 15000000; cap = 3000;
	} else if (mv <= 9000) {
		uw = 25000000; cap = 2770;
	} else if (mv <= 12000) {
		uw = 36000000; cap = 3000;
	} else {
		uw = 35000000; cap = 2300;
	}
	return nt_min(nt_min(ma, cap), uw / mv);
}

/* Fixed offers from 5 to 15 V. pos 0 when the message is not usable. */
static inline struct nt_offer nt_offer_at(const unsigned char *caps, int pos)
{
	struct nt_offer o = { 0, 0, 0 };
	unsigned int pdo;
	int mv, ma;

	if ((caps[0] & 31) != 1 || (caps[1] & 0x80) || pos < 1 ||
	    pos > ((caps[1] >> 4) & 7))
		return o;
	pdo = nt_le32(caps + 4 * pos);
	mv = ((pdo >> 10) & 1023) * 50;
	ma = (pdo & 1023) * 10;
	if (pdo >> 30 || !ma || mv < 5000 || mv > 15000)
		return o;
	o.pos = pos;
	o.mv = mv;
	o.ma = nt_vendor_limit(mv, ma);
	return o;
}

static inline struct nt_offer nt_best_offer(const unsigned char *caps)
{
	struct nt_offer best = { 0, 0, 0 }, o;
	int i;

	for (i = 1; i <= 7; i++) {
		o = nt_offer_at(caps, i);
		if (o.pos && o.mv * o.ma >= best.mv * best.ma)
			best = o;
	}
	return best;
}

/* What the controller actually requested, never more than the offer. */
static inline struct nt_offer nt_contract(const struct nt_port *p)
{
	struct nt_offer o = nt_offer_at(p->caps, (p->rdo >> 28) & 7);
	int ma = ((p->rdo >> 10) & 1023) * 10;

	if (o.pos)
		o.ma = nt_min(o.ma, ma);
	if (o.ma < 500)
		o.pos = 0;
	return o;
}

/*
 * Choose the port to charge from. An input that is already closed wins, so a
 * second adapter never interrupts it and stays unused. Otherwise port A comes
 * first. Both inputs must never be closed together.
 */
static inline enum nt_link nt_classify(const struct nt_port p[2], int port_b, int *port)
{
	int i, usable, closed = 0, ready = -1, wait = -1;

	*port = -1;
	for (i = 0; i < 2; i++) {
		if (nt_port_bad(&p[i]))
			return NT_LINK_FAULT;
		/* nt545usbc powers a device here, or has just stopped. */
		if (!p[i].cp[1] && (p[i].state[3] & 3) != 1)
			continue;
		if (!nt_zero4(p[i].cp) && !(nt_port_sink(&p[i]) && nt_cp_on(&p[i])))
			return NT_LINK_FAULT;
		if ((p[i].state[3] & 3) != 1)
			continue;
		usable = (i == 0 || port_b) && nt_port_sink(&p[i]) && nt_contract(&p[i]).pos;
		if (nt_cp_on(&p[i])) {
			if (closed++)
				return NT_LINK_FAULT;
			*port = usable ? i : -1;
		} else if (usable && ready < 0) {
			ready = i;
		}
		if (wait < 0)
			wait = i;
	}
	if (closed)
		return *port >= 0 ? NT_LINK_ON : NT_LINK_WAIT;
	*port = ready >= 0 ? ready : wait;
	return ready >= 0 ? NT_LINK_READY : wait >= 0 ? NT_LINK_WAIT : NT_LINK_NONE;
}

static inline int nt_read_ports(const struct nt_hw *hw, struct nt_port p[2])
{
	int i, ret;

	for (i = 0; i < 2; i++) {
		ret = hw->port(hw->ctx, i, &p[i]);
		if (ret)
			return ret;
	}
	return 0;
}

/* An idle port may miss a query while it toggles, so retry reads only. */
static inline int nt_link_is(const struct nt_hw *hw, int port, enum nt_link want,
			     unsigned int rdo, struct nt_port p[2])
{
	int i, at;

	for (i = 0; i < 3; i++) {
		if (!nt_read_ports(hw, p))
			return nt_classify(p, port, &at) == want && at == port &&
			       (!rdo || p[port].rdo == rdo);
		hw->wait(hw->ctx, 50);
	}
	return 0;
}

/* 0 once the switch reported open twice. Current is cleared first. */
static inline int nt_cutoff(const struct nt_hw *hw, struct nt_session *s)
{
	struct nt_port p;
	int i, k, zero = 0, ret = -1;

	for (i = 0; i < 3 && !zero; i++)
		zero = !hw->set(hw->ctx, NT_REG_CURRENT, 0);
	for (i = 0; i < 4 && ret; i++) {
		hw->sw(hw->ctx, s->port, 0);
		hw->wait(hw->ctx, 20);
		for (k = 0; k < 2; k++)
			if (hw->port(hw->ctx, s->port, &p) || !nt_zero4(p.cp))
				break;
		if (k == 2)
			ret = 0;
	}
	/* Restore the low limit after the charger saw the input disappear. */
	hw->wait(hw->ctx, 150);
	hw->set(hw->ctx, NT_REG_HOST, NT_HOST_LOW);
	if (!ret)
		s->opened = 0;
	return zero ? ret : -1;
}

static inline int nt_vbus_ok(const struct nt_offer *o, int mv)
{
	/* The charger regulates 5 V input down to 4.48 V under load. */
	int low = o->mv <= 5000 ? 4400 : o->mv * 88 / 100;

	return mv >= low && mv <= o->mv * 108 / 100;
}

/* Status with adapter and without faults, twice in a row, and VBUS in range. */
static inline const char *nt_supply_check(const struct nt_hw *hw, const struct nt_offer *o)
{
	int i, st, good = 0;

	for (i = 0; i < 15 && good < 2; i++) {
		hw->wait(hw->ctx, 200);
		st = hw->get(hw->ctx, NT_REG_STATUS);
		good = st >= 0 && (st & NT_STAT_AC) && !(st & NT_STAT_BAD) ? good + 1 : 0;
	}
	if (good < 2)
		return "charger does not report the adapter";
	return nt_vbus_ok(o, hw->vbus(hw->ctx)) ? (const char *)0 : "input voltage out of range";
}

/*
 * Bring up one attachment. The caller has seen a stable link and a healthy
 * pack. Returns NULL with the input enabled, limited and no charge current,
 * or the reason with the switch open again. *stuck is set if opening the
 * switch could not be confirmed.
 */
static inline const char *nt_start(const struct nt_hw *hw, struct nt_session *s, int port,
				   int *stuck)
{
	const char *why;
	struct nt_port p[2];
	struct nt_offer best;
	enum nt_link link;
	int at, i, n, was_on;

	*stuck = 0;
	*s = (struct nt_session){ .port = port };
	if (nt_read_ports(hw, p))
		return "port read";
	link = nt_classify(p, port, &at);
	if ((link != NT_LINK_READY && link != NT_LINK_ON) || at != port)
		return "attachment changed";
	if (hw->get(hw->ctx, NT_REG_OPTION0) != NT_OPTION0 ||
	    hw->get(hw->ctx, NT_REG_CURRENT) != 0)
		return "charger not idle";
	was_on = link == NT_LINK_ON;
	s->offer = nt_contract(&p[port]);
	s->rdo = p[port].rdo;

	if (!was_on) {
		if (hw->get(hw->ctx, NT_REG_STATUS) & NT_STAT_AC)
			return "input present with open switch";
		if (hw->set(hw->ctx, NT_REG_HOST, NT_HOST_LOW))
			return "input limit";
		best = nt_best_offer(p[port].caps);
		if (best.pos != s->offer.pos && best.mv * best.ma > s->offer.mv * s->offer.ma) {
			if (hw->select(hw->ctx, port, best.pos))
				return "offer request";
			hw->wait(hw->ctx, 1000);
			for (i = n = 0; i < 10 && n < 3; i++) {
				hw->wait(hw->ctx, 150);
				n = nt_link_is(hw, port, NT_LINK_READY, 0, p) &&
				    nt_contract(&p[port]).pos == best.pos ? n + 1 : 0;
			}
			if (n < 3)
				return "offer not confirmed";
			s->offer = nt_contract(&p[port]);
			s->rdo = p[port].rdo;
		}
		if (!nt_link_is(hw, port, NT_LINK_READY, s->rdo, p))
			return "attachment changed before switching";
		s->opened = 1;
		if (hw->sw(hw->ctx, port, 1)) {
			why = "switch command";
			goto off;
		}
		hw->wait(hw->ctx, 25);
	}
	why = "switch not confirmed";
	if (!nt_link_is(hw, port, NT_LINK_ON, s->rdo, p))
		goto off;
	why = nt_supply_check(hw, &s->offer);
	if (why)
		goto off;
	why = "input limit";
	if (hw->set(hw->ctx, NT_REG_HOST, s->offer.ma / 50 << 8))
		goto off;
	/* Now the system load moves to the adapter. */
	why = nt_supply_check(hw, &s->offer);
	if (why)
		goto off;
	why = "attachment changed after switching";
	if (nt_link_is(hw, port, NT_LINK_ON, s->rdo, p))
		return (const char *)0;
off:
	/* An input enabled by the firmware is left as it was found. */
	if (s->opened && nt_cutoff(hw, s))
		*stuck = 1;
	return why;
}

/*
 * A supply that worked for a while and then went away was unplugged, even if
 * the gap was too short to be seen as detached. Shorter runs keep counting, so
 * an adapter that collapses under load is not retried forever.
 */
static inline int nt_was_unplugged(enum nt_link link, long long ran_s)
{
	return ran_s >= 10 && link != NT_LINK_ON && link != NT_LINK_FAULT;
}

/* Hand a verified supply to the maintenance policy. */
static inline void nt_begin(struct nt_policy *p, const struct nt_session *s, int volt,
			    int max_ma, long long now)
{
	int ma = s->offer.mv * s->offer.ma >= 20000000 ? NT_CUR_MAX : NT_SOFT_MA;

	*p = (struct nt_policy){ .state = NT_IDLE, .reason = "adapter attached" };
	p->fw_ma = nt_min(ma, max_ma) & 0x1fc0;
	p->start_ma = p->fw_ma;
	p->fw_mv = nt_min(volt, NT_VOLT_MAX);
	p->mv = volt;
	p->host = s->offer.ma / 50 << 8;
	p->health = 100;
	p->soft_until = now + NT_SOFT_S;
}

#endif
