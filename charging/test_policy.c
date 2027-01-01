// SPDX-License-Identifier: GPL-2.0-only
/* cc -Wall -Wextra -fsanitize=address,undefined test_policy.c -o test_policy && ./test_policy */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nt545_policy.h"

/* Register and pack values recorded on the laptop while firmware charging ran. */
static const struct nt_sample boot = {
	.option0 = 0xe70e, .status = 0x8400, .current_reg = 0x0ec0, .voltage_reg = 8760,
	.host = 0x3c00, .flags = 0x80, .temp = 3020, .mv = 7995, .ma = 3130, .soc = 36,
	.want_ma = 6916, .want_mv = 8860, .fcc = 5085, .design = 5320,
};

/* Charger model: writes land in the registers, the watchdog clears the current. */
struct sim { struct nt_policy p; struct nt_sample s; long long now, fed; int writes, stops; };

static struct sim start(void)
{
	struct sim m = { .s = boot };
	assert(!nt_adopt(&m.p, &m.s));
	return m;
}

static enum nt_action tick(struct sim *m, int watchdog)
{
	enum nt_action a;

	m->now += 2;
	if (watchdog && m->now - m->fed >= 175)
		m->s.current_reg = 0;
	a = nt_step(&m->p, &m->s, m->now);
	if (a == NT_WRITE) {
		assert(m->p.ma >= NT_CUR_MIN && m->p.ma <= m->p.fw_ma && m->p.mv <= m->p.fw_mv);
		m->s.current_reg = m->p.ma;
		m->s.voltage_reg = m->p.mv;
		m->fed = m->now;
		m->writes++;
	} else if (a == NT_STOP) {
		m->s.current_reg = 0;
		m->stops++;
	}
	return a;
}

static void run(struct sim *m, int seconds)
{
	for (int i = 0; i < seconds; i += 2)
		tick(m, 1);
}

static void maintains(void)
{
	struct sim m = start();

	run(&m, 4 * 3600);
	assert(m.p.state == NT_CHARGING && m.s.current_reg == 0x0ec0 && !m.p.expired);
	assert(m.writes >= 4 * 3600 / 32 - 1 && !m.stops);
	/* 5 V / 3 A adapter: firmware picks 512 mA, never raised */
	m = (struct sim){ .s = boot };
	m.s.current_reg = 0x200;
	m.s.ma = 516;
	assert(!nt_adopt(&m.p, &m.s));
	run(&m, 3600);
	assert(m.s.current_reg == 0x200);
	/* lower firmware voltage is an upper bound as well */
	m = (struct sim){ .s = boot };
	m.s.voltage_reg = 8696;
	assert(!nt_adopt(&m.p, &m.s));
	run(&m, 3600);
	assert(m.p.state == NT_CHARGING && m.s.voltage_reg == 8696);
	m.s.fcc = 4300;
	run(&m, 60);
	assert(m.s.voltage_reg == 8600);
}

static void ceiling(void)
{
	struct sim m = start();

	/* boot at 3776 mA with a 512 mA ceiling, the gauge lags behind */
	nt_limit(&m.p, 512);
	assert(tick(&m, 1) == NT_WRITE && m.s.current_reg == 512);
	tick(&m, 1);
	assert(m.p.state == NT_CHARGING);
	m.s.ma = 516;
	run(&m, 3600);
	assert(m.p.state == NT_CHARGING && m.s.current_reg == 512 && !m.stops);
	/* never raises a lower firmware current */
	m = (struct sim){ .s = boot };
	m.s.current_reg = 256;
	m.s.ma = 260;
	assert(!nt_adopt(&m.p, &m.s));
	nt_limit(&m.p, 512);
	run(&m, 600);
	assert(m.s.current_reg == 256);
}

static void adoption(void)
{
	struct nt_policy p;
	struct nt_sample s;
#define REFUSE(field, value) do { s = boot; s.field = (value); \
	assert(nt_adopt(&p, &s) && p.state == NT_STOPPED && nt_step(&p, &s, 2) == NT_NONE); } while (0)
	REFUSE(option0, 0xa70e);
	REFUSE(status, 0x0400);
	REFUSE(status, 0x8480);
	REFUSE(status, 0x8500);
	REFUSE(current_reg, 0);
	REFUSE(current_reg, 0x0f00);
	REFUSE(voltage_reg, 8800);
	REFUSE(voltage_reg, 7992);
	REFUSE(voltage_reg, 8700);
	REFUSE(host, 0);
	REFUSE(design, 0);
}

static void terminal(void)
{
	struct sim m;
#define FINAL(field, value) do { m = start(); run(&m, 60); m.s.field = (value); \
	assert(tick(&m, 0) == NT_STOP && m.p.state == NT_STOPPED && !m.s.current_reg); \
	m.s = boot; m.s.current_reg = 0; int w = m.writes; run(&m, 600); \
	assert(m.writes == w && !m.s.current_reg); } while (0)
	FINAL(status, 0x0000);		/* unplugged */
	FINAL(status, 0x8001);
	FINAL(status, 0x8010);
	FINAL(status, 0x8080);
	FINAL(host, 0x4100);		/* limit reset by a quick reconnect */
	FINAL(option0, 0x670e);
	FINAL(voltage_reg, 8768);
	FINAL(current_reg, 0x0e80);
	FINAL(flags, 0x8080);
	FINAL(flags, 0x1080);
	FINAL(flags, 0x0000);
	FINAL(flags, 0x0087);
	FINAL(mv, 8801);
	FINAL(mv, 6100);
	FINAL(temp, 3232);
	FINAL(temp, 0);
	FINAL(soc, 255);
	FINAL(ma, 4200);
	FINAL(fcc, 2000);
	/* regulation and phase bits are not faults */
	m = start();
	m.s.status = 0x8000 | 0x4000 | 0x1000 | 0x0800 | 0x0200;
	run(&m, 60);
	assert(m.p.state == NT_CHARGING);
}

static void full_and_recharge(void)
{
	struct sim m = start();

	run(&m, 60);
	m.s.soc = 100; m.s.flags = 0xa0;
	assert(tick(&m, 1) == NT_STOP && m.p.state == NT_FULL);
	m.s.flags = 0x80;
	for (m.s.soc = 100; m.s.soc > 96; m.s.soc--) {
		run(&m, 600);
		assert(m.p.state == NT_FULL && !m.s.current_reg);
	}
	tick(&m, 1);
	assert(m.p.state == NT_CHARGING && m.s.current_reg == 0x0ec0 && !m.p.expired);
}

static void temperature(void)
{
	struct sim m = start();
	const struct { int t; enum nt_state st; int ma; } path[] = {
		{ 3140, NT_CHARGING, 3776 }, { 3141, NT_PAUSED_HOT, 0 }, { 3122, NT_PAUSED_HOT, 0 },
		{ 3121, NT_CHARGING, 3776 }, { 2882, NT_CHARGING, 3776 }, { 2881, NT_CHARGING, 1216 },
		{ 2782, NT_CHARGING, 1216 }, { 2781, NT_PAUSED_COLD, 0 }, { 2830, NT_PAUSED_COLD, 0 },
		{ 2831, NT_CHARGING, 1216 }, { 2930, NT_CHARGING, 1216 }, { 2931, NT_CHARGING, 3776 },
	};

	run(&m, 10);
	for (unsigned i = 0; i < sizeof(path) / sizeof(*path); i++) {
		m.s.temp = path[i].t;
		run(&m, 8);
		assert(m.p.state == path[i].st && m.s.current_reg == path[i].ma);
	}
}

static void aged_pack(void)
{
	struct sim m = start();

	m.s.fcc = 4300;			/* 80 %: 8760 - 20 * 8 */
	run(&m, 10);
	assert(m.s.voltage_reg == 8600 && m.s.current_reg == (4256 * 18 / 25 & 0x1fc0));
	m.s.fcc = 5085;			/* a better reading does not raise limits */
	run(&m, 60);
	assert(m.s.voltage_reg == 8600);
	m.s.fcc = 3990;			/* 75 %: 200 mV less */
	run(&m, 10);
	assert(m.s.voltage_reg == 8560 && m.p.state == NT_CHARGING);
}

static void limits(void)
{
	struct sim m = start();

	m.s.want_ma = 0;
	run(&m, 10);
	assert(m.p.state == NT_PAUSED_PACK && !m.s.current_reg);
	m.s.want_ma = 6916;
	run(&m, 4);
	assert(m.p.state == NT_CHARGING);
	run(&m, NT_TIME_LIMIT_S);
	assert(m.p.state == NT_STOPPED && !strcmp(m.p.reason, "charge time limit"));
	/* watchdog expiry is repaired three times only */
	m = start();
	run(&m, 4);
	for (int i = 0; i < 3; i++) {
		m.s.current_reg = 0;
		assert(tick(&m, 0) == NT_WRITE);
	}
	m.s.current_reg = 0;
	tick(&m, 0);
	assert(m.p.state == NT_STOPPED);
	/* consecutive bus errors */
	m = start();
	assert(nt_error(&m.p) == NT_NONE && nt_error(&m.p) == NT_NONE);
	tick(&m, 0);
	assert(nt_error(&m.p) == NT_NONE && nt_error(&m.p) == NT_NONE && nt_error(&m.p) == NT_STOP);
	assert(nt_error(&m.p) == NT_NONE);
}

static void readings(void)
{
	assert(nt_word_valid(0x08, 2980) && !nt_word_valid(0x08, 0xffff));
	assert(!nt_word_valid(0x16, 0xffff) && !nt_word_valid(0x0a, -5));
	assert(nt_word_valid(0x0a, 0xffff));	/* -1 mA */
}

int main(void)
{
	readings();
	maintains();
	ceiling();
	adoption();
	terminal();
	full_and_recharge();
	temperature();
	aged_pack();
	limits();
	puts("policy ok");
	return 0;
}
