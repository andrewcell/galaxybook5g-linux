// SPDX-License-Identifier: GPL-2.0-only
/*
 * NT545XLA charge maintenance for the BQ25710.
 *
 * The firmware negotiates USB-PD, closes the input path and starts charging
 * when the adapter is attached at boot. Nothing serviced the charger watchdog
 * under Linux, so charging ended after 175 s. This driver takes over from the
 * firmware the way the Windows EC driver does.
 *
 * With the USB-C controller buses present (nt545pd), it also handles an
 * adapter attached later, see nt545_attach.h.
 *
 * ChargeOption0 is never written. The hardware watchdog stays enabled, so
 * charging ends on its own if this driver or the kernel stops running.
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm.h>
#include <linux/power_supply.h>
#include <linux/timekeeping.h>
#include <linux/workqueue.h>
#include "nt545_attach.h"

#define BQ_STATUS	NT_REG_STATUS
#define BQ_OPTION0	NT_REG_OPTION0
#define BQ_CURRENT	NT_REG_CURRENT
#define BQ_VOLTAGE	NT_REG_VOLTAGE
#define BQ_IIN_HOST	NT_REG_HOST
#define BQ_ADC_VBUS	0x23
#define BQ_ADC_OPTION	0x35
#define BQ_ADC_IDLE	0x2000
#define BQ_ADC_START	0x6053	/* one conversion of VBUS, IIN, VSYS, VBAT */
#define BQ_MANUFACTURER	0xfe
#define BQ_DEVICE	0xff
#define PACK_ADDR	0x0b
#define PD_ADDR		0x33
#define POLL_MS		1000
#define VBUS_CHECK_S	15
#define RETRY_S		10

static bool enable;
module_param(enable, bool, 0400);
MODULE_PARM_DESC(enable, "Write to the charger. The default only logs decisions.");
static bool port_b;
module_param(port_b, bool, 0400);
MODULE_PARM_DESC(port_b, "Accept an adapter on the second port, untested");
static int max_ma = NT_SOFT_MA;	/* the only ceiling tested so far */
module_param(max_ma, int, 0400);
MODULE_PARM_DESC(max_ma, "Charge current ceiling in mA, 128 to 3776, default 512");

struct nt_chg {
	struct i2c_client *client;
	struct power_supply *psy;
	struct workqueue_struct *wq;
	struct delayed_work poll;
	struct mutex lock;	/* everything below and charger writes */
	struct i2c_client *pd[2];
	struct nt_session session;
	struct nt_port ports[2];
	bool hot;		/* started by nt_start(), not by the firmware */
	bool stuck;		/* input switch did not confirm open */
	int misses, stable, gone, attempts;
	int last_port;
	unsigned int last_rdo;
	enum nt_link last_link;
	long long retry_at, vbus_at, started;
	const char *logged_reason;
	int port_err;
	struct nt_policy policy;
	struct nt_sample sample;
	enum nt_state logged;
	int logged_ma, logged_mv;
	bool online;
};

static const char * const state_names[] = {
	[NT_IDLE] = "idle",
	[NT_CHARGING] = "charging",
	[NT_FULL] = "full",
	[NT_PAUSED_HOT] = "paused-hot",
	[NT_PAUSED_COLD] = "paused-cold",
	[NT_PAUSED_PACK] = "paused-pack",
	[NT_STOPPED] = "stopped",
};

static int pack_read(struct nt_chg *c, u8 reg)
{
	union i2c_smbus_data d;
	int ret;

	/* Transfer only, nt545bat keeps the client at this address. */
	ret = i2c_smbus_xfer(c->client->adapter, PACK_ADDR, 0, I2C_SMBUS_READ,
			     reg, I2C_SMBUS_WORD_DATA, &d);
	return ret < 0 ? ret : d.word;
}

static int take_sample(struct nt_chg *c, struct nt_sample *s)
{
	const struct { u8 reg; int *dst; } bq[] = {
		{ BQ_STATUS, &s->status }, { BQ_OPTION0, &s->option0 },
		{ BQ_CURRENT, &s->current_reg }, { BQ_VOLTAGE, &s->voltage_reg },
		{ BQ_IIN_HOST, &s->host },
	}, pack[] = {
		{ 0x16, &s->flags }, { 0x08, &s->temp }, { 0x09, &s->mv },
		{ 0x0a, &s->ma }, { 0x0d, &s->soc }, { 0x14, &s->want_ma },
		{ 0x15, &s->want_mv }, { 0x10, &s->fcc }, { 0x18, &s->design },
	};
	int i, v;

	for (i = 0; i < ARRAY_SIZE(bq); i++) {
		v = i2c_smbus_read_word_data(c->client, bq[i].reg);
		if (!nt_word_valid(bq[i].reg, v))
			return v < 0 ? v : -EIO;
		*bq[i].dst = v;
	}
	for (i = 0; i < ARRAY_SIZE(pack); i++) {
		v = pack_read(c, pack[i].reg);
		if (!nt_word_valid(pack[i].reg, v))
			return v < 0 ? v : -EIO;
		*pack[i].dst = v;
	}
	s->ma = (s16)s->ma;
	return 0;
}

static int write_check(struct nt_chg *c, u8 reg, int val)
{
	int ret = i2c_smbus_write_word_data(c->client, reg, val);

	if (ret)
		return ret;
	ret = i2c_smbus_read_word_data(c->client, reg);
	if (ret < 0)
		return ret;
	return ret == val ? 0 : -EIO;
}

/* Failure is safe: without further writes the watchdog clears the current. */
static int stop_charge(struct nt_chg *c)
{
	int i, ret = -EIO;

	if (!enable)
		return 0;
	for (i = 0; i < 3 && ret; i++)
		ret = write_check(c, BQ_CURRENT, 0);
	if (ret)
		dev_err(&c->client->dev, "zero current not confirmed (%d), unplug the adapter\n", ret);
	return ret;
}

static int pd_read(struct i2c_client *cl, u16 reg, u8 *dst, int len)
{
	u8 addr[] = { reg >> 8, reg & 0xff };
	struct i2c_msg m[] = {
		{ .addr = cl->addr, .len = 2, .buf = addr },
		{ .addr = cl->addr, .flags = I2C_M_RD, .len = len, .buf = dst },
	};
	int ret = i2c_transfer(cl->adapter, m, 2);

	return ret == 2 ? 0 : ret < 0 ? ret : -EIO;
}

/* Vendor mailbox: register 0x0010, then the command bytes. */
static int pd_send(struct i2c_client *cl, const u8 *cmd, int len)
{
	int ret = i2c_master_send(cl, cmd, len);

	return ret == len ? 0 : ret < 0 ? ret : -EIO;
}

static void pd_wake(struct i2c_client *cl)
{
	u8 tmp;
	int i;

	/* The controller sleeps and may refuse the first transfers. */
	for (i = 0; i < 5; i++)
		pd_read(cl, 8, &tmp, 1);
	msleep(10);
}

static int pd_snapshot(struct i2c_client *cl, struct nt_port *p)
{
	static const u8 query[] = { 0, 0x10, 3, 0x92 };	/* switch status only */
	u8 state[4], lp[4], caps[32], rdo[8], again[8];
	int ret;

	memset(p, 0, sizeof(*p));
	pd_wake(cl);
	ret = pd_send(cl, query, sizeof(query));
	if (ret)
		return ret;
	msleep(10);
	ret = pd_read(cl, 0x14, p->cp, 4) ?: pd_read(cl, 0x20, p->state, 4) ?:
	      pd_read(cl, 0x60, p->lp, 4);
	if (ret)
		return ret;
	if (nt_port_sink(p)) {
		ret = pd_read(cl, 0x260, p->caps, 32) ?: pd_read(cl, 0x240, rdo, 8) ?:
		      pd_read(cl, 0x260, caps, 32) ?: pd_read(cl, 0x240, again, 8);
		if (ret)
			return ret;
		if (memcmp(p->caps, caps, 32) || memcmp(rdo, again, 8))
			return -EAGAIN;
		p->rdo = nt_le32(rdo + 4);
	}
	ret = pd_read(cl, 0x20, state, 4) ?: pd_read(cl, 0x60, lp, 4);
	if (ret)
		return ret;
	/* An idle port toggles its role state, the attach flags must hold. */
	if (state[3] != p->state[3] || (state[0] == 0x15) != (p->state[0] == 0x15) ||
	    ((lp[0] ^ p->lp[0]) & 0xfd))
		return -EAGAIN;
	return 0;
}

static int hw_port(void *ctx, int i, struct nt_port *p)
{
	struct nt_chg *c = ctx;
	int k, ret = -EIO;

	for (k = 0; k < 3 && ret; k++)
		ret = pd_snapshot(c->pd[i], p);
	return ret;
}

static int hw_select(void *ctx, int i, int pos)
{
	struct nt_chg *c = ctx;
	const u8 which[] = { 0, 0x10, 3, 3, pos };
	static const u8 go[] = { 0, 0x10, 3, 2, 0x13 };

	if (!enable || pos < 2 || pos > 7)
		return -EPERM;
	pd_wake(c->pd[i]);
	return pd_send(c->pd[i], which, sizeof(which)) ?: pd_send(c->pd[i], go, sizeof(go));
}

static int hw_switch(void *ctx, int i, int on)
{
	struct nt_chg *c = ctx;
	const u8 cmd[] = { 0, 0x10, 3, 0x91, 0, !!on, 0, on ? 2 : 0 };

	if (!enable)
		return -EPERM;
	pd_wake(c->pd[i]);
	return pd_send(c->pd[i], cmd, sizeof(cmd));
}

static int hw_get(void *ctx, int reg)
{
	struct nt_chg *c = ctx;

	return i2c_smbus_read_word_data(c->client, reg);
}

static int hw_set(void *ctx, int reg, int val)
{
	return enable ? write_check(ctx, reg, val) : -EPERM;
}

static int hw_vbus(void *ctx)
{
	struct nt_chg *c = ctx;
	int i, v, mv = -EIO;

	if (!enable)
		return -EPERM;
	if (i2c_smbus_read_word_data(c->client, BQ_ADC_OPTION) != BQ_ADC_IDLE)
		return -EBUSY;
	if (!i2c_smbus_write_word_data(c->client, BQ_ADC_OPTION, BQ_ADC_START)) {
		for (i = 0; i < 30; i++) {
			msleep(10);
			v = i2c_smbus_read_word_data(c->client, BQ_ADC_OPTION);
			if (v == (BQ_ADC_START & ~0x4000))
				break;
		}
		v = i < 30 ? i2c_smbus_read_word_data(c->client, BQ_ADC_VBUS) : -ETIMEDOUT;
		if (v >= 0)
			mv = v >> 8 ? 3200 + (v >> 8) * 64 : 0;
	}
	if (write_check(c, BQ_ADC_OPTION, BQ_ADC_IDLE))
		return -EIO;
	return mv;
}

static void hw_wait(void *ctx, int ms)
{
	msleep(ms);
}

static struct nt_hw nt_ops(struct nt_chg *c)
{
	return (struct nt_hw){
		.ctx = c, .port = hw_port, .select = hw_select, .sw = hw_switch,
		.get = hw_get, .set = hw_set, .vbus = hw_vbus, .wait = hw_wait,
	};
}

static int apply(struct nt_chg *c)
{
	struct nt_policy *p = &c->policy;
	int ret = 0;

	if (!enable)
		return 0;
	/* A lower voltage has to be in place before the current. */
	if (c->sample.voltage_reg != p->mv)
		ret = write_check(c, BQ_VOLTAGE, p->mv);
	if (!ret)
		ret = write_check(c, BQ_CURRENT, p->ma);
	return ret;
}

static void report(struct nt_chg *c)
{
	struct nt_policy *p = &c->policy;
	struct nt_sample *s = &c->sample;

	if (c->logged == p->state && c->logged_ma == p->ma && c->logged_mv == p->mv &&
	    c->logged_reason == p->reason)
		return;
	c->logged_reason = p->reason;
	c->logged = p->state;
	c->logged_ma = p->ma;
	c->logged_mv = p->mv;
	dev_info(&c->client->dev,
		 "%s%s: %s, set %d mA %d mV, pack %d%% %d mV %d mA %d dK health %d%% status %#x\n",
		 enable ? "" : "observe: ", state_names[p->state], p->reason,
		 p->ma, p->mv, s->soc, s->mv, s->ma, s->temp, p->health, s->status);
	power_supply_changed(c->psy);
}

/* The policy is stopped. Open a switch that this driver closed. */
static void end_session(struct nt_chg *c)
{
	struct nt_hw hw = nt_ops(c);

	if (c->session.opened && nt_cutoff(&hw, &c->session)) {
		c->stuck = true;
		dev_err(&c->client->dev, "input switch did not confirm open, unplug the adapter\n");
	}
	c->session = (struct nt_session){ .port = -1 };
	c->hot = false;
	c->misses = c->stable = c->gone = 0;
}

/* Reason to end an active charge, from the port side. */
static const char *link_lost(struct nt_chg *c, int err, enum nt_link link, int port, long long now)
{
	struct nt_session *s = &c->session;
	int mv;

	if (s->port < 0) {
		/* Firmware charge: supervise the contract once it is readable. */
		if (!err && link == NT_LINK_ON) {
			s->port = port;
			s->rdo = c->ports[port].rdo;
			s->offer = nt_contract(&c->ports[port]);
		}
		return NULL;
	}
	if (err)
		return ++c->misses >= 3 ? "port not readable" : NULL;
	c->misses = 0;
	if (link != NT_LINK_ON || port != s->port || c->ports[port].rdo != s->rdo)
		return "adapter link changed";
	if (c->hot && now >= c->vbus_at) {
		c->vbus_at = now + VBUS_CHECK_S;
		mv = hw_vbus(c);
		if (!nt_vbus_ok(&s->offer, mv)) {
			dev_warn(&c->client->dev, "input measured %d mV, expected %d mV\n",
				 mv, s->offer.mv);
			return "input voltage out of range";
		}
	}
	return NULL;
}

/* No charge is active. Wait for a stable attachment and start it. */
static void try_attach(struct nt_chg *c, enum nt_link link, int port, long long now)
{
	struct device *dev = &c->client->dev;
	struct nt_policy *p = &c->policy;
	struct nt_hw hw = nt_ops(c);
	struct nt_offer best;
	const char *why;
	int stuck, volt = c->sample.voltage_reg;

	if (link == NT_LINK_NONE) {
		c->stable = 0;
		if (++c->gone >= 2) {
			c->attempts = 0;
			c->retry_at = 0;
		}
		return;
	}
	c->gone = 0;
	if (link != NT_LINK_READY && link != NT_LINK_ON) {
		c->stable = 0;
		return;
	}
	if (link != c->last_link || port != c->last_port || c->ports[port].rdo != c->last_rdo)
		c->stable = 0;
	c->last_link = link;
	c->last_port = port;
	c->last_rdo = c->ports[port].rdo;
	if (++c->stable < 3 || c->attempts >= NT_MAX_ATTEMPTS || now < c->retry_at)
		return;

	why = nt_pack_fault(&c->sample);
	if (!why && (volt > NT_VOLT_MAX || volt < NT_VOLT_MIN || (volt & 7)))
		why = "unexpected charge voltage setting";
	if (why) {
		p->reason = why;
		return;
	}
	best = nt_best_offer(c->ports[port].caps);
	if (!enable) {
		dev_info(dev, "observe: port %c, request %#x, would use offer %d, %d mV %d mA\n",
			 'A' + port, c->last_rdo, best.pos, best.mv, best.ma);
		c->attempts = NT_MAX_ATTEMPTS;
		return;
	}
	c->attempts++;
	why = nt_start(&hw, &c->session, port, &stuck);
	if (why) {
		dev_warn(dev, "attach attempt %d: %s\n", c->attempts, why);
		p->reason = why;
		c->stuck |= stuck;
		if (stuck)
			dev_err(dev, "input switch did not confirm open, unplug the adapter\n");
		c->session = (struct nt_session){ .port = -1 };
		c->stable = 0;
		c->retry_at = ktime_get_boottime_seconds() + RETRY_S;
		return;
	}
	now = ktime_get_boottime_seconds();
	nt_begin(p, &c->session, volt, clamp(max_ma, NT_CUR_MIN, NT_CUR_MAX), now);
	c->hot = true;
	c->started = now;
	c->misses = 0;
	c->vbus_at = now + VBUS_CHECK_S;
	dev_info(dev, "port %c attached, %d mV, input limit %d mA, charge ceiling %d mA\n",
		 'A' + port, c->session.offer.mv, c->session.offer.ma, p->fw_ma);
}

static void step(struct nt_chg *c)
{
	struct nt_policy *p = &c->policy;
	long long now = ktime_get_boottime_seconds();
	enum nt_link link = NT_LINK_WAIT;
	const char *why = NULL;
	enum nt_action act;
	struct nt_hw hw = nt_ops(c);
	struct nt_sample s;
	int ret, port = -1, port_err = -ENODEV;
	bool online;

	if (c->pd[0]) {
		port_err = nt_read_ports(&hw, c->ports);
		if (!port_err)
			link = nt_classify(c->ports, port_b, &port);
		/* Both switches read open and no adapter is left. */
		if (!port_err && link == NT_LINK_NONE)
			c->stuck = false;
	}
	c->port_err = port_err;
	ret = take_sample(c, &s);
	if (!ret) {
		c->sample = s;
		online = s.status & NT_STAT_AC;
		if (online != c->online) {
			c->online = online;
			power_supply_changed(c->psy);
		}
	}
	if (p->state == NT_STOPPED && !ret && !port_err && !c->stuck && !s.current_reg) {
		try_attach(c, link, port, now);
		report(c);
		return;
	}
	act = ret ? nt_error(p) : nt_step(p, &s, now);
	if (p->state != NT_STOPPED && c->pd[0]) {
		why = link_lost(c, port_err, link, port, now);
		if (why)
			act = nt_final(p, why);
	}
	if (act == NT_WRITE && apply(c)) {
		nt_final(p, "charger write failed");
		act = NT_STOP;
	}
	if (act == NT_STOP)
		stop_charge(c);
	if (p->state == NT_STOPPED) {
		if (c->hot && !port_err && nt_was_unplugged(link, now - c->started))
			c->attempts = 0;
		end_session(c);
	}
	report(c);
	/* Observation: keep following the registers, not the unwritten request. */
	if (!enable && !ret && p->state == NT_CHARGING) {
		p->ma = s.current_reg;
		p->mv = s.voltage_reg;
	}
}

static void nt_poll(struct work_struct *work)
{
	struct nt_chg *c = container_of(to_delayed_work(work), struct nt_chg, poll);

	mutex_lock(&c->lock);
	step(c);
	mutex_unlock(&c->lock);
	queue_delayed_work(c->wq, &c->poll,
			   msecs_to_jiffies(c->policy.state == NT_STOPPED ? 2 * POLL_MS : POLL_MS));
}

static const enum power_supply_property props[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static int nt_get(struct power_supply *psy, enum power_supply_property prop,
		  union power_supply_propval *v)
{
	struct nt_chg *c = power_supply_get_drvdata(psy);

	/* Cached by the poll. Reading the status register clears latched faults. */
	switch (prop) {
	case POWER_SUPPLY_PROP_ONLINE:
		v->intval = c->online;
		return 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		v->intval = c->sample.current_reg * 1000;
		return 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		v->intval = c->sample.voltage_reg * 1000;
		return 0;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		v->intval = (c->sample.host >> 8) * 50000;
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct power_supply_desc desc = {
	.name = "nt545-charger", .type = POWER_SUPPLY_TYPE_MAINS,
	.properties = props, .num_properties = ARRAY_SIZE(props), .get_property = nt_get,
};

static ssize_t charge_state_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct nt_chg *c = dev_get_drvdata(dev);
	int ret;

	mutex_lock(&c->lock);
	ret = sysfs_emit(buf, "%s%s: %s\n", enable ? "" : "observe ",
			 state_names[c->policy.state], c->policy.reason);
	mutex_unlock(&c->lock);
	return ret;
}
static DEVICE_ATTR_RO(charge_state);

/* Last port snapshot, for diagnosis. Causes no transfer. */
static ssize_t ports_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static const char * const link[] = {
		[NT_LINK_NONE] = "none", [NT_LINK_WAIT] = "wait", [NT_LINK_READY] = "ready",
		[NT_LINK_ON] = "on", [NT_LINK_FAULT] = "fault",
	};
	struct nt_chg *c = dev_get_drvdata(dev);
	int i, port, len;

	mutex_lock(&c->lock);
	len = sysfs_emit(buf, "link %s error %d attempts %d%s\n",
			 c->port_err ? "unknown" : link[nt_classify(c->ports, port_b, &port)],
			 c->port_err, c->attempts, c->stuck ? " STUCK" : "");
	for (i = 0; i < 2; i++)
		len += sysfs_emit_at(buf, len, "%c state %4phN lp %4phN switch %4phN request %#x\n",
				     'A' + i, c->ports[i].state, c->ports[i].lp, c->ports[i].cp,
				     c->ports[i].rdo);
	mutex_unlock(&c->lock);
	return len;
}
static DEVICE_ATTR_RO(ports);
static struct attribute *nt_attrs[] = { &dev_attr_charge_state.attr, &dev_attr_ports.attr, NULL };
ATTRIBUTE_GROUPS(nt);

static void nt_free_wq(void *wq)
{
	destroy_workqueue(wq);
}

static void nt_free_pd(void *client)
{
	i2c_unregister_device(client);
}

/* Claims both controllers, which also locks out the older test modules. */
static int nt_find_ports(struct nt_chg *c)
{
	static const char * const path[] = {
		"/soc@0/geniqup@ac0000/i2c@a84000", "/soc@0/geniqup@cc0000/i2c@c84000",
	};
	struct i2c_client *found[2];
	struct i2c_adapter *a;
	struct device_node *np;
	int i, ret;

	for (i = 0; i < 2; i++) {
		np = of_find_node_by_path(path[i]);
		a = np && of_device_is_available(np) ? of_get_i2c_adapter_by_node(np) : NULL;
		of_node_put(np);
		if (!a)
			return -ENODEV;
		found[i] = i2c_new_dummy_device(a, PD_ADDR);
		i2c_put_adapter(a);
		if (IS_ERR(found[i]))
			return PTR_ERR(found[i]);
		ret = devm_add_action_or_reset(&c->client->dev, nt_free_pd, found[i]);
		if (ret)
			return ret;
	}
	c->pd[0] = found[0];
	c->pd[1] = found[1];
	return 0;
}

static int nt_probe(struct i2c_client *cl)
{
	struct power_supply_config cfg = {};
	const char *refused;
	struct nt_chg *c;
	int ret;

	if (!of_machine_is_compatible("samsung,nt545xla") || cl->addr != 0x09)
		return -ENODEV;
	if (i2c_smbus_read_word_data(cl, BQ_MANUFACTURER) != 0x40 ||
	    i2c_smbus_read_word_data(cl, BQ_DEVICE) != 0x89)
		return -ENODEV;
	c = devm_kzalloc(&cl->dev, sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->client = cl;
	c->session.port = -1;
	c->port_err = -ENODEV;
	mutex_init(&c->lock);
	c->wq = alloc_ordered_workqueue("nt545chg", WQ_FREEZABLE);
	if (!c->wq)
		return -ENOMEM;
	ret = devm_add_action_or_reset(&cl->dev, nt_free_wq, c->wq);
	if (ret)
		return ret;
	i2c_set_clientdata(cl, c);
	ret = take_sample(c, &c->sample);
	if (ret)
		return ret;
	c->online = c->sample.status & NT_STAT_AC;
	refused = nt_adopt(&c->policy, &c->sample);
	if (!refused)
		nt_limit(&c->policy, clamp(max_ma, NT_CUR_MIN, NT_CUR_MAX));
	c->logged = c->policy.state;
	ret = nt_find_ports(c);
	if (ret)
		dev_warn(&cl->dev, "USB-C controllers unavailable (%d), no attachment after boot\n", ret);
	cfg.drv_data = c;
	c->psy = devm_power_supply_register(&cl->dev, &desc, &cfg);
	if (IS_ERR(c->psy))
		return PTR_ERR(c->psy);
	dev_info(&cl->dev, "%s: %s, firmware %d mA %d mV, IIN_HOST %#x, status %#x\n",
		 enable ? "active" : "observe", refused ?: "adopted firmware charge",
		 c->sample.current_reg, c->sample.voltage_reg, c->sample.host, c->sample.status);
	INIT_DELAYED_WORK(&c->poll, nt_poll);
	queue_delayed_work(c->wq, &c->poll, 0);
	return 0;
}

/* Leave no unsupervised charge behind. */
static void nt_quiesce(struct nt_chg *c, bool final)
{
	cancel_delayed_work_sync(&c->poll);
	mutex_lock(&c->lock);
	if (c->policy.state != NT_STOPPED)
		stop_charge(c);
	if (final)
		end_session(c);
	mutex_unlock(&c->lock);
}

static void nt_remove(struct i2c_client *cl)
{
	nt_quiesce(i2c_get_clientdata(cl), true);
}

static int nt_suspend(struct device *dev)
{
	struct nt_chg *c = dev_get_drvdata(dev);

	/* The PD controller opens the switch by itself on removal. */
	nt_quiesce(c, false);
	/* Resume restarts through the regular checks. */
	if (enable && c->policy.state == NT_CHARGING) {
		c->policy.state = NT_IDLE;
		c->policy.ma = 0;
	}
	return 0;
}

static int nt_resume(struct device *dev)
{
	struct nt_chg *c = dev_get_drvdata(dev);

	queue_delayed_work(c->wq, &c->poll, 0);
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(nt_pm, nt_suspend, nt_resume);

static const struct i2c_device_id ids[] = { { "nt545chg" }, {} };
MODULE_DEVICE_TABLE(i2c, ids);
static struct i2c_driver nt_driver = {
	.driver = {
		.name = "nt545chg",
		.dev_groups = nt_groups,
		.pm = pm_sleep_ptr(&nt_pm),
	},
	.probe = nt_probe, .remove = nt_remove, .shutdown = nt_remove, .id_table = ids,
};
module_i2c_driver(nt_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA battery charging");
