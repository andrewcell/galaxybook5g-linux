// SPDX-License-Identifier: GPL-2.0-only
/* cc -Wall -Wextra -fsanitize=address,undefined test_attach.c -o test_attach && ./test_attach */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nt545_attach.h"

/* Recorded from the adapter used for the 12 V sessions. */
static const unsigned char adapter[32] = {
	0xa1, 0x61, 0, 0, 0x2c, 0x91, 0x01, 0x08, 0x2c, 0xd1, 0x02, 0, 0x2c, 0xc1, 0x03, 0,
	0x2c, 0xb1, 0x04, 0, 0xf4, 0x41, 0x06, 0, 0x5a, 0x21, 0xdc, 0xc0,
};
static const unsigned char only5v[32] = { 0x61, 0x11, 0, 0, 0x2c, 0x91, 0x01, 0x08 };
#define RDO_5V3A	0x1304b12cu
#define RDO_12V3A	0x3304b12cu

enum fault {
	F_NONE, F_SELECT_IGNORED, F_SELECT_ERR, F_SWITCH_ERR, F_SWITCH_DEAD, F_NO_AC, F_ACOV,
	F_LOW_VBUS, F_HIGH_VBUS, F_SAG, F_ADC, F_HOST_ERR, F_LIMIT_ERR, F_UNPLUG, F_OTHER_ADAPTER,
	F_MOISTURE, F_OFF_IGNORED, F_COUNT
};

static int P;	/* port with the adapter */

struct board {
	struct nt_port port[2];
	int reg[256], ms, fault, calls, fail_at, closed, bad_close, was_closed;
};

static void unplug(struct board *b)
{
	memset(&b->port[P], 0, sizeof(b->port[P]));
	memcpy(b->port[P].state, "\x00\x11\xff\x08", 4);
	b->port[P].lp[0] = 0xa3;
	b->closed = 0;
	b->reg[NT_REG_STATUS] = 0;
	b->reg[NT_REG_HOST] = 0x4100;
}

static void plug(struct board *b, const unsigned char *caps, unsigned int rdo)
{
	struct nt_port *p = &b->port[P];

	memcpy(p->state, "\x15\x24\xff\x19", 4);
	p->lp[0] = 0xa1;
	memcpy(p->caps, caps, 32);
	p->rdo = rdo;
}

static struct board new_board(void)
{
	struct board b = { .fail_at = -1 };

	b.reg[NT_REG_OPTION0] = 0xe70e;
	b.reg[NT_REG_VOLTAGE] = 8696;
	unplug(&b);
	b.port[!P] = b.port[P];
	plug(&b, adapter, RDO_5V3A);
	return b;
}

/* Fails the n-th hardware call to cover every error path. */
static int broken(struct board *b)
{
	return b->calls++ == b->fail_at;
}

static int sim_port(void *ctx, int i, struct nt_port *p)
{
	struct board *b = ctx;

	if (broken(b))
		return -5;
	*p = b->port[i];
	return 0;
}

static int sim_select(void *ctx, int i, int pos)
{
	struct board *b = ctx;

	assert(!b->closed && !b->reg[NT_REG_CURRENT]);
	if (broken(b) || b->fault == F_SELECT_ERR)
		return -5;
	if (b->fault != F_SELECT_IGNORED)
		b->port[i].rdo = (b->port[i].rdo & 0x8fffffff) | (unsigned int)pos << 28;
	return 0;
}

static int sim_switch(void *ctx, int i, int on)
{
	struct board *b = ctx;

	if (broken(b) || (on && b->fault == F_SWITCH_ERR))
		return -5;
	if (on) {
		/* Never close onto a high limit, a running charge or an unsafe port. */
		b->bad_close |= b->reg[NT_REG_HOST] != NT_HOST_LOW || b->reg[NT_REG_CURRENT] ||
				nt_port_bad(&b->port[P]) || nt_port_bad(&b->port[!P]);
		if (b->fault == F_SWITCH_DEAD)
			return 0;
		b->closed = b->was_closed = 1;
		memcpy(b->port[i].cp, "\0\1\0\1", 4);
		b->reg[NT_REG_STATUS] = b->fault == F_NO_AC ? 0 : b->fault == F_ACOV ? 0x8080 : 0x8000;
		if (b->fault == F_UNPLUG)
			unplug(b);
		if (b->fault == F_OTHER_ADAPTER)
			b->port[!P] = b->port[P];
		if (b->fault == F_MOISTURE)
			b->port[P].lp[0] = 0x81;
	} else if (b->fault != F_OFF_IGNORED) {
		b->closed = 0;
		memset(b->port[i].cp, 0, 4);
		b->reg[NT_REG_STATUS] = 0;
		b->reg[NT_REG_HOST] = 0x4100;
	}
	return 0;
}

static int sim_get(void *ctx, int reg)
{
	struct board *b = ctx;

	return broken(b) ? -5 : b->reg[reg];
}

static int sim_set(void *ctx, int reg, int val)
{
	struct board *b = ctx;

	if (broken(b) || (reg == NT_REG_HOST && ((b->fault == F_HOST_ERR && val == NT_HOST_LOW) ||
	    (b->fault == F_LIMIT_ERR && val != NT_HOST_LOW))))
		return -5;
	assert(reg == NT_REG_HOST || (reg == NT_REG_CURRENT && !val));
	b->reg[reg] = val;
	return 0;
}

static int sim_vbus(void *ctx)
{
	struct board *b = ctx;
	int mv = nt_contract(&b->port[P]).mv;

	if (broken(b) || b->fault == F_ADC)
		return -5;
	if (!b->closed)
		return 0;
	if (b->fault == F_LOW_VBUS)
		return 5056;
	if (b->fault == F_HIGH_VBUS)
		return 14976;
	if (b->fault == F_SAG && b->reg[NT_REG_HOST] > NT_HOST_LOW)
		return mv * 8 / 10;
	return mv - 224;
}

static void sim_wait(void *ctx, int ms)
{
	((struct board *)ctx)->ms += ms;
}

static const char *attach(struct board *b, struct nt_session *s, int *stuck)
{
	struct nt_hw hw = { b, sim_port, sim_select, sim_switch, sim_get, sim_set, sim_vbus, sim_wait };
	const char *why = nt_start(&hw, s, P, stuck);

	assert(!b->bad_close && b->ms < 30000 && !b->reg[NT_REG_CURRENT]);
	return why;
}

static void offers(void)
{
	struct nt_offer o = nt_best_offer(adapter);
	unsigned char caps[32];
	struct nt_port p = { .rdo = RDO_5V3A };

	assert(o.pos == 3 && o.mv == 12000 && o.ma == 3000);
	o = nt_offer_at(adapter, 4);
	assert(o.mv == 15000 && o.ma == 2300);
	assert(!nt_offer_at(adapter, 5).pos && !nt_offer_at(adapter, 6).pos);	/* 20 V, PPS */
	assert(!nt_offer_at(adapter, 0).pos && !nt_offer_at(adapter, 7).pos);
	o = nt_best_offer(only5v);
	assert(o.pos == 1 && o.ma == 3000);
	memcpy(caps, adapter, 32);
	caps[1] ^= 0x0e;			/* message id only */
	assert(nt_best_offer(caps).pos == 3);
	caps[0] = 0xa2;				/* not source capabilities */
	assert(!nt_best_offer(caps).pos);
	/* the limit follows the request, not only the offer */
	memcpy(p.caps, adapter, 32);
	p.rdo = 0x130320c8;
	assert(nt_contract(&p).ma == 2000);
	p.rdo = 0;
	assert(!nt_contract(&p).pos);
}

static void classify(void)
{
	struct board b = new_board();
	int port;

	assert(nt_classify(b.port, 0, &port) == NT_LINK_READY && port == 0);
	memcpy(b.port[0].cp, "\0\1\0\1", 4);
	assert(nt_classify(b.port, 0, &port) == NT_LINK_ON);
	b.port[1].cp[1] = 1;
	assert(nt_classify(b.port, 0, &port) == NT_LINK_FAULT);
	b = new_board();
	b.port[0].cp[0] = 1;			/* provider */
	assert(nt_classify(b.port, 0, &port) == NT_LINK_FAULT);
	b = new_board();
	b.port[1].state[3] |= 0x40;
	assert(nt_classify(b.port, 0, &port) == NT_LINK_FAULT);
	b = new_board();
	b.port[0].state[0] = 0x14;		/* still negotiating */
	b.port[0].state[3] = 0x19;
	assert(nt_classify(b.port, 0, &port) == NT_LINK_WAIT);
	b = new_board();			/* two adapters: A first */
	b.port[1] = b.port[0];
	assert(nt_classify(b.port, 1, &port) == NT_LINK_READY && port == 0);
	memcpy(b.port[1].cp, "\0\1\0\1", 4);	/* B charges already and stays */
	assert(nt_classify(b.port, 1, &port) == NT_LINK_ON && port == 1);
	assert(nt_classify(b.port, 0, &port) == NT_LINK_WAIT);
	memcpy(b.port[0].cp, "\0\1\0\1", 4);	/* both inputs closed */
	assert(nt_classify(b.port, 1, &port) == NT_LINK_FAULT);
	assert(nt_classify(b.port, 0, &port) == NT_LINK_FAULT);
	memset(b.port[1].cp, 0, 4);		/* A charges, B is only plugged in */
	assert(nt_classify(b.port, 1, &port) == NT_LINK_ON && port == 0);
	assert(nt_classify(b.port, 0, &port) == NT_LINK_ON && port == 0);
	b.port[0].state[0] = 0x14;		/* A lost its contract with the input closed */
	assert(nt_classify(b.port, 1, &port) == NT_LINK_FAULT);
	memset(b.port[0].cp, 0, 4);
	assert(nt_classify(b.port, 1, &port) == NT_LINK_READY && port == 1);
	unplug(&b);				/* only port B left */
	assert(nt_classify(b.port, 0, &port) == NT_LINK_WAIT);
	assert(nt_classify(b.port, 1, &port) == NT_LINK_READY && port == 1);
	b = new_board();
	unplug(&b);
	assert(nt_classify(b.port, 0, &port) == NT_LINK_NONE);
	b = new_board();			/* adapter on A, a powered device on B */
	memcpy(b.port[1].cp, "\1\0\0\0", 4);
	b.port[1].state[0] = 3;
	b.port[1].state[3] = 0x0f;
	assert(nt_classify(b.port, 0, &port) == NT_LINK_READY && port == 0);
	b.port[1].state[3] = 8;			/* just unplugged */
	memcpy(b.port[1].cp, "\0\0\1\0", 4);
	assert(nt_classify(b.port, 0, &port) == NT_LINK_READY && port == 0);
	memcpy(b.port[1].cp, "\0\1\0\1", 4);	/* consumer closed without adapter */
	assert(nt_classify(b.port, 0, &port) == NT_LINK_FAULT);
	b = new_board();			/* only a powered device on A */
	unplug(&b);
	memcpy(b.port[0].cp, "\1\0\0\0", 4);
	b.port[0].state[3] = 0x0f;
	assert(nt_classify(b.port, 0, &port) == NT_LINK_NONE);
}

static void success(void)
{
	struct board b = new_board();
	struct nt_session s;
	struct nt_policy p;
	struct nt_sample m = {
		.option0 = 0xe70e, .status = 0x8000, .voltage_reg = 8696, .flags = 0x80,
		.temp = 2990, .mv = 7600, .soc = 40, .want_ma = 6916, .want_mv = 8860,
		.fcc = 5148, .design = 5320,
	};
	int stuck;

	assert(!attach(&b, &s, &stuck) && !stuck);
	assert(b.closed && s.opened && s.rdo == RDO_12V3A && b.reg[NT_REG_HOST] == 0x3c00);
	/* 512 mA first, then the ceiling, never above the voltage setting */
	nt_begin(&p, &s, 8696, 3776, 1000);
	m.host = b.reg[NT_REG_HOST];
	assert(nt_step(&p, &m, 1000) == NT_WRITE && p.ma == 512 && p.mv == 8696);
	m.current_reg = 512; m.ma = 500; m.status = 0x8400;
	assert(nt_step(&p, &m, 1014) == NT_NONE);
	assert(nt_step(&p, &m, 1015) == NT_WRITE && p.ma == 3776 && p.mv == 8696);
	m.current_reg = 3776;
	assert(nt_step(&p, &m, 1046) == NT_WRITE);
	m.status = 0;
	assert(nt_step(&p, &m, 1048) == NT_STOP && p.state == NT_STOPPED);
	/* staged trial ceiling */
	nt_begin(&p, &s, 8696, 512, 0);
	assert(p.fw_ma == 512);
	/* full pack: supply only */
	nt_begin(&p, &s, 8696, 3776, 0);
	m.status = 0x8000; m.current_reg = 0; m.ma = 0; m.flags = 0xa0; m.soc = 100;
	assert(nt_step(&p, &m, 0) == NT_NONE && p.state == NT_FULL);

	/* 5 V only adapter keeps its request and gets 512 mA */
	b = new_board();
	plug(&b, only5v, RDO_5V3A);
	assert(!attach(&b, &s, &stuck) && s.offer.mv == 5000 && s.offer.ma == 3000);
	nt_begin(&p, &s, 8696, 3776, 0);
	assert(p.fw_ma == 512);

	/* input left on by the firmware: no new request, no switching */
	b = new_board();
	plug(&b, adapter, RDO_12V3A);
	memcpy(b.port[P].cp, "\0\1\0\1", 4);
	b.closed = 1; b.reg[NT_REG_STATUS] = 0x8000; b.reg[NT_REG_HOST] = 0x3c00;
	assert(!attach(&b, &s, &stuck) && !s.opened && !b.was_closed);
}

static void faults(void)
{
	struct nt_session s;
	struct board b;
	const char *why;
	int f, stuck, n, total;

	for (f = F_SELECT_IGNORED; f < F_COUNT; f++) {
		b = new_board();
		b.fault = f;
		if (f == F_OFF_IGNORED)
			b.reg[NT_REG_VOLTAGE] = 8696;
		why = attach(&b, &s, &stuck);
		if (f == F_OFF_IGNORED) {
			/* works while on, but a cutoff must be reported as failed */
			struct nt_hw hw = { &b, sim_port, sim_select, sim_switch, sim_get, sim_set,
					    sim_vbus, sim_wait };
			assert(!why && nt_cutoff(&hw, &s) && s.opened);
			continue;
		}
		assert(why && !b.closed && !stuck && !s.opened);
		assert(b.reg[NT_REG_HOST] == NT_HOST_LOW || b.fault == F_HOST_ERR ||
		       b.reg[NT_REG_HOST] == 0x4100);
	}
	/* one failed transfer at every position */
	b = new_board();
	assert(!attach(&b, &s, &stuck));
	total = b.calls;
	assert(total > 20);
	for (n = 0; n < total; n++) {
		b = new_board();
		b.fail_at = n;
		why = attach(&b, &s, &stuck);
		assert(!stuck && (why ? !b.closed : b.closed && b.reg[NT_REG_HOST] == 0x3c00));
	}
}

static void replug(void)
{
	assert(nt_was_unplugged(NT_LINK_NONE, 11) && nt_was_unplugged(NT_LINK_READY, 600));
	assert(!nt_was_unplugged(NT_LINK_NONE, 3));	/* collapses right after start */
	assert(!nt_was_unplugged(NT_LINK_ON, 600) && !nt_was_unplugged(NT_LINK_FAULT, 600));
}

int main(void)
{
	replug();
	offers();
	classify();
	for (P = 0; P < 2; P++) {
		success();
		faults();
	}
	puts("attach ok");
	return 0;
}
