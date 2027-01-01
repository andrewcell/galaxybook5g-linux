/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Charge maintenance policy for the NT545XLA (BQ25710 at 0x09, SBS pack at 0x0b).
 * No I/O here, so the same code runs in the module and in test_policy.c.
 *
 * The thresholds follow the behaviour of Samsung's Windows driver (EmuEC.sys):
 * registers rewritten every 30 s, limits derived from pack health, temperature
 * steps, recharge at 96 percent and a limit of 18 h.
 * Where the vendor keeps charging at reduced voltage (above 40.9 C or below
 * 5 C with low cells) this policy pauses instead.
 *
 * The policy maintains a charge started by the firmware, or one that
 * nt545_attach.h prepared after a later attachment. It never exceeds the
 * current and voltage given at the start and ends when the adapter goes away.
 */
#ifndef NT545_POLICY_H
#define NT545_POLICY_H

#define NT_OPTION0		0xe70e	/* watchdog field 11b, 175 s */
#define NT_VOLT_MAX		8760
#define NT_CUR_MAX		3776
#define NT_CUR_MIN		128
#define NT_COOL_CUR		1277
#define NT_PACK_MV_MAX		8800	/* vendor aborts at 9000 */
#define NT_PACK_MV_MIN		6200	/* vendor precharge boundary */
#define NT_VOLT_MIN		8000	/* lowest firmware setting accepted */
#define NT_REFRESH_S		30
#define NT_TIME_LIMIT_S		64800
#define NT_RECHARGE_SOC		96
#define NT_MAX_EXPIRED		3
#define NT_MAX_ERRORS		3

/* ChargerStatus(): bits 14 and 12:9 report regulation or charge phase only */
#define NT_STAT_AC		0x8000
#define NT_STAT_BAD		0x21ff	/* reserved 13, OTG 8, faults 7:0 */

/* Smart Battery BatteryStatus() */
#define NT_SBS_OVERCHARGED	0x8000
#define NT_SBS_TERMINATE	0x4000
#define NT_SBS_OVERTEMP		0x1000
#define NT_SBS_INIT		0x0080
#define NT_SBS_FULL		0x0020
#define NT_SBS_ERROR		0x000f

enum nt_state {
	NT_IDLE,	/* not evaluated yet */
	NT_CHARGING,
	NT_FULL,
	NT_PAUSED_HOT,
	NT_PAUSED_COLD,
	NT_PAUSED_PACK,	/* pack asks for no current */
	NT_STOPPED,	/* final for this attachment */
};

enum nt_action {
	NT_NONE,	/* leave the registers alone */
	NT_WRITE,	/* write policy->ma and policy->mv */
	NT_STOP,	/* write zero current */
};

struct nt_sample {
	/* BQ25710 */
	int option0, status, current_reg, voltage_reg, host;
	/* pack */
	int flags, temp, mv, ma, soc, want_ma, want_mv, fcc, design;
};

struct nt_policy {
	enum nt_state state;
	const char *reason;
	int fw_ma, fw_mv, host;		/* settings at the start, upper bounds */
	int start_ma;			/* highest current ever set */
	int health;			/* lowest FCC/design ratio seen */
	int ma, mv;			/* last requested values */
	int expired, errors;
	long long charge_since, last_write;
	long long soft_until;		/* 512 mA until then */
	int hot, cold, cool, full;
};

static inline int nt_min(int a, int b)
{
	return a < b ? a : b;
}

/*
 * The gauge answers 0xffff when a transfer goes wrong, seen while unplugging.
 * EmuEC treats that as a failed read. Only the current may really be -1 mA.
 */
static inline int nt_word_valid(int reg, int word)
{
	return word >= 0 && (word != 0xffff || reg == 0x0a);
}

/* Pack conditions that forbid any charge, NULL if healthy. */
static inline const char *nt_pack_fault(const struct nt_sample *s)
{
	if (s->flags & (NT_SBS_OVERCHARGED | NT_SBS_OVERTEMP))
		return "pack alarm";
	if (!(s->flags & NT_SBS_INIT) || (s->flags & NT_SBS_ERROR))
		return "invalid pack status";
	if (s->mv > NT_PACK_MV_MAX || s->mv < NT_PACK_MV_MIN)
		return "pack voltage";
	if (s->temp < 2331 || s->temp > 3231)
		return "pack temperature reading";
	if (s->soc < 0 || s->soc > 100 || s->design < 4000 || s->design > 6000)
		return "invalid pack data";
	if (s->fcc * 100 / s->design < 50)
		return "pack capacity too low";
	return (const char *)0;
}

static inline enum nt_action nt_final(struct nt_policy *p, const char *why)
{
	p->state = NT_STOPPED;
	p->reason = why;
	p->ma = 0;
	return NT_STOP;
}

/* Adopt a charge started by the firmware. Returns NULL or a refusal reason. */
static inline const char *nt_adopt(struct nt_policy *p, const struct nt_sample *s)
{
	*p = (struct nt_policy){ .state = NT_STOPPED, .reason = "not adopted" };
	if (s->option0 != NT_OPTION0)
		return p->reason = "unexpected ChargeOption0";
	if (!(s->status & NT_STAT_AC))
		return p->reason = "no adapter at start";
	if (s->status & NT_STAT_BAD)
		return p->reason = "charger fault at start";
	if (s->current_reg < NT_CUR_MIN)
		return p->reason = "firmware charge not active";
	if (s->current_reg > NT_CUR_MAX || (s->current_reg & 63))
		return p->reason = "unexpected firmware current";
	/* The firmware may pick less than the table value, 8696 was seen. */
	if (s->voltage_reg > NT_VOLT_MAX || s->voltage_reg < NT_VOLT_MIN ||
	    (s->voltage_reg & 7))
		return p->reason = "unexpected firmware voltage";
	if (s->host <= 0)
		return p->reason = "no input limit";
	if (s->design < 4000 || s->design > 6000)
		return p->reason = "unknown pack capacity";
	p->state = NT_IDLE;
	p->reason = "adopted";
	p->fw_ma = s->current_reg;
	p->start_ma = s->current_reg;
	p->fw_mv = s->voltage_reg;
	p->host = s->host;
	p->health = 100;
	p->ma = s->current_reg;
	p->mv = s->voltage_reg;
	return (const char *)0;
}

/* Lower an adopted firmware charge to the configured ceiling at the next step. */
static inline void nt_limit(struct nt_policy *p, int max_ma)
{
	p->fw_ma = nt_min(p->fw_ma, max_ma) & 0x1fc0;
}

/* An aged pack gets less voltage and current. */
static inline void nt_target(const struct nt_policy *p, const struct nt_sample *s,
			     int *ma, int *mv)
{
	int i, v = NT_VOLT_MAX;

	if (p->health >= 88) {
		i = s->design * 18 / 25;
	} else {
		i = p->health * s->design / 100 * 18 / 25;
		v -= p->health > 75 ? (100 - p->health) * 8 : 200;
	}
	v = nt_min(v, p->fw_mv);
	if (p->cool)
		i = nt_min(i, NT_COOL_CUR);
	i = nt_min(nt_min(i, p->fw_ma), s->want_ma);
	*ma = i & 0x1fc0;
	*mv = nt_min(v, s->want_mv) & ~7;
}

static inline enum nt_action nt_pause(struct nt_policy *p, enum nt_state st,
				      const char *why, const struct nt_sample *s)
{
	p->state = st;
	p->reason = why;
	p->ma = 0;
	return s->current_reg ? NT_STOP : NT_NONE;
}

static inline enum nt_action nt_step(struct nt_policy *p, const struct nt_sample *s,
				     long long now)
{
	const char *fault;
	int ma, mv;

	p->errors = 0;
	if (p->state == NT_STOPPED)
		/* Repeat a failed stop. Never touch a charge that was not adopted. */
		return p->fw_ma && s->current_reg && (s->status & NT_STAT_AC) ?
			NT_STOP : NT_NONE;

	/* Conditions that end maintenance until the firmware starts again. */
	if (!(s->status & NT_STAT_AC))
		return nt_final(p, "adapter removed");
	if (s->status & NT_STAT_BAD)
		return nt_final(p, "charger fault");
	if (s->option0 != NT_OPTION0)
		return nt_final(p, "ChargeOption0 changed");
	if (s->host != p->host)
		return nt_final(p, "input limit changed, adapter reconnected");
	if (s->voltage_reg != p->mv)
		return nt_final(p, "charge voltage changed");
	if (s->current_reg && s->current_reg != p->ma)
		return nt_final(p, "charge current changed");
	fault = nt_pack_fault(s);
	if (fault)
		return nt_final(p, fault);
	if (s->ma > p->start_ma + 400)
		return nt_final(p, "pack current above request");

	p->health = nt_min(p->health, s->fcc * 100 / s->design);

	/* 0.1 K steps: 40.9 / 39.1 C, 5.1 / 10.0 C, 15.1 / 19.9 C */
	p->hot = p->hot ? s->temp >= 3122 : s->temp > 3140;
	p->cold = p->cold ? s->temp < 2831 : s->temp < 2782;
	p->cool = p->cool ? s->temp <= 2930 : s->temp < 2882;
	if (s->flags & (NT_SBS_FULL | NT_SBS_TERMINATE))
		p->full = 1;
	else if (s->soc <= NT_RECHARGE_SOC)
		p->full = 0;

	if (p->full) {
		p->charge_since = 0;
		return nt_pause(p, NT_FULL, "full", s);
	}
	if (p->hot)
		return nt_pause(p, NT_PAUSED_HOT, "above 40 C", s);
	if (p->cold)
		return nt_pause(p, NT_PAUSED_COLD, "below 5 C", s);

	nt_target(p, s, &ma, &mv);
	if (now < p->soft_until)
		ma = nt_min(ma, 512);
	if (ma < NT_CUR_MIN || mv < NT_PACK_MV_MIN)
		return nt_pause(p, NT_PAUSED_PACK, "pack requests no charge", s);

	if (!p->charge_since)
		p->charge_since = now;
	if (now - p->charge_since >= NT_TIME_LIMIT_S)
		return nt_final(p, "charge time limit");

	/* Zero while charging was requested: the hardware watchdog expired. */
	if (p->state == NT_CHARGING && !s->current_reg &&
	    ++p->expired > NT_MAX_EXPIRED)
		return nt_final(p, "repeated watchdog expiry");

	if (p->state == NT_CHARGING && s->current_reg == ma && p->mv == mv &&
	    now - p->last_write < NT_REFRESH_S)
		return NT_NONE;
	p->state = NT_CHARGING;
	p->reason = p->cool ? "charging, cool pack" : "charging";
	p->ma = ma;
	p->mv = mv;
	p->last_write = now;
	return NT_WRITE;
}

/* A failed bus transfer never refreshes the watchdog. */
static inline enum nt_action nt_error(struct nt_policy *p)
{
	if (p->state == NT_STOPPED)
		return NT_NONE;
	return ++p->errors >= NT_MAX_ERRORS ? nt_final(p, "bus errors") : NT_NONE;
}

#endif
