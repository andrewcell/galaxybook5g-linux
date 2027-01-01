// SPDX-License-Identifier: GPL-2.0-only
/*
 * NT545XLA: USB devices and DisplayPort monitors on the two USB-C ports.
 *
 * Each port has a Samsung S2MM005 type PD controller. It negotiates on its
 * own, but the host has to close the 5 V path and to set the plug orientation
 * in the Parade PS5169 redriver and in the SoC's PHY. The order, the register
 * values and the conditions follow Samsung's Windows driver.
 *
 * For a monitor the PD controller runs the DisplayPort alternate mode messages
 * and leaves the choice of the pins to the host. This driver always uses two
 * lanes, so that USB 3 keeps working, switches the AUX lines and tells the
 * display driver when a monitor appears.
 *
 * nt545chg talks to the same PD controllers. Everything that is more than one
 * transfer is done here with the bus locked and ends with a switch query, so
 * that its own query and read stay valid.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/usb/typec_mux.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <drm/drm_bridge.h>
#include <drm/drm_connector.h>
#include <drm/drm_device.h>
#include <drm/drm_file.h>
#include "usbc.h"

#define PD_ADDR		0x33
#define POLL_BUSY_MS	150
#define POLL_IDLE_MS	300
#define MAX_FAILS	3

/* Plug orientation as the redriver counts it: flip 1 is the normal one. */
#define RD_SAFE		0x80
#define RD_USB(flip)	((flip) ? 0xc0 : 0xd0)
#define RD_DP_USB(flip)	((flip) ? 0xe0 : 0xf0)

/* VDM interrupt bits and the matching message buffers */
#define VDM_ID		BIT(1)
#define VDM_MODES	BIT(3)
#define VDM_ATTENTION	BIT(6)
#define VDM_DP_STATUS	BIT(16)
#define MSG_MODES	0x560
#define MSG_ATTENTION	0x5c0
#define MSG_DP_STATUS	0x600
#define DP_SVID		0xff01
#define ALT_ON		(BIT(28) | BIT(29))
#define PD_ON		BIT(30)
#define DP_ON		BIT(29)	/* the device is in DisplayPort mode */
#define MAX_STARTS	4
#define QUIET_POLLS	12	/* about 2 s */

static bool displayport = true;
module_param(displayport, bool, 0400);
MODULE_PARM_DESC(displayport, "Support monitors");

struct usbc_info {
	const char *node, *pd_bus, *rd_bus, *dp;
	u8 rd_addr, tune52, tune5e;
};

static const struct usbc_info infos[2] = {
	{ "port-a", "/soc@0/geniqup@ac0000/i2c@a84000",
	  "/soc@0/geniqup@cc0000/i2c@c90000",
	  "/soc@0/display-subsystem@ae00000/displayport-controller@ae90000", 0x28, 0x10, 0x02 },
	{ "port-b", "/soc@0/geniqup@cc0000/i2c@c84000",
	  "/soc@0/geniqup@ac0000/i2c@a8c000",
	  "/soc@0/display-subsystem@ae00000/displayport-controller@ae98000", 0x30, 0x30, 0x05 },
};

struct usbc_port {
	const struct usbc_info *info;
	struct device *dev;
	struct i2c_adapter *pd, *rd;
	struct gpio_desc *vbus, *flip, *aux, *aux_select;
	struct typec_switch *sw;
	char name;
	bool on, chip, normal;
	bool data;		/* lanes set up for the attached device */
	bool alt;		/* alternate mode messages enabled */
	bool attached;
	u8 pins, pin;		/* offered and chosen pin assignments */
	u32 vdo;		/* last DisplayPort status */
	u32 seen, word;		/* messages since the device came, controller state */
	int starts;		/* how often alternate mode was started for it */
	int quiet;		/* polls without a message */
	struct device_node *dp;
	struct work_struct hpd_work;
	bool hpd, hpd_irq;	/* what the monitor reports */
	bool hpd_told;		/* what the display driver knows */
	bool no_answer;		/* the monitor did not answer on AUX */
	int good, fails;
	u8 cp[4];	/* provider, consumer, discharge, collision */
	u8 state[4], lp[4];
};

struct usbc {
	struct usbc_port port[2];
	struct delayed_work poll;
	struct mutex lock;	/* the ports against sysfs, suspend and removal */
};

static int xfer(struct i2c_adapter *adap, u8 addr, const u8 *out, int n, u8 *in, int len)
{
	struct i2c_msg m[] = {
		{ .addr = addr, .len = n, .buf = (u8 *)out },
		{ .addr = addr, .flags = I2C_M_RD, .len = len, .buf = in },
	};
	int want = in ? 2 : 1, ret = __i2c_transfer(adap, m, want);

	return ret == want ? 0 : ret < 0 ? ret : -EIO;
}

static int pd_read(struct usbc_port *p, u16 reg, u8 *dst, int len)
{
	const u8 addr[] = { reg >> 8, reg };

	return xfer(p->pd, PD_ADDR, addr, sizeof(addr), dst, len);
}

static int pd_query(struct usbc_port *p)
{
	static const u8 query[] = { 0, 0x10, 3, 0x92 };
	int ret = xfer(p->pd, PD_ADDR, query, sizeof(query), NULL, 0);

	if (ret)
		return ret;
	usleep_range(10000, 12000);
	return pd_read(p, 0x14, p->cp, 4);
}

static void pd_wake(struct usbc_port *p)
{
	u8 tmp;
	int i;

	/* The controller sleeps and may refuse the first transfers. */
	for (i = 0; i < 5; i++)
		pd_read(p, 8, &tmp, 1);
	usleep_range(10000, 12000);
}

static int pd_update(struct usbc_port *p)
{
	int i, ret = -EIO;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	for (i = 0; i < 3 && ret; i++) {
		if (!p->on || i)
			pd_wake(p);
		ret = pd_query(p) ?: pd_read(p, 0x20, p->state, 4) ?:
		      pd_read(p, 0x60, p->lp, 4);
	}
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	return ret;
}

/* The PD controller's own 5 V switch. The consumer path stays open. */
static int pd_provide(struct usbc_port *p, bool on)
{
	const u8 cmd[] = { 0, 0x10, 3, 0x91, on, 0, 0, on };
	int i, ret = -EIO;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	for (i = 0; i < 3 && ret; i++) {
		pd_wake(p);
		ret = xfer(p->pd, PD_ADDR, cmd, sizeof(cmd), NULL, 0);
		usleep_range(10000, 12000);
		ret = ret ?: pd_query(p);
		if (!ret && (p->cp[0] != on || p->cp[1]))
			ret = -EAGAIN;
	}
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	return ret;
}

/* A command without an answer, for example 3 0x30 pin to choose the pins. */
static int pd_command(struct usbc_port *p, u8 a, u8 b, int c)
{
	const u8 cmd[] = { 0, 0x10, a, b, c };
	int ret;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	pd_wake(p);
	ret = xfer(p->pd, PD_ADDR, cmd, c < 0 ? 4 : 5, NULL, 0);
	usleep_range(10000, 12000);
	ret = ret ?: pd_query(p);
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	return ret;
}

/* The VDM messages since the last call. Clears the interrupt. */
static int pd_events(struct usbc_port *p, u32 *vdm)
{
	static const u8 clear[] = { 0, 0x10, 1 };
	u8 b[0x30];
	int ret;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	pd_wake(p);
	ret = pd_read(p, 0x30, b, sizeof(b));
	*vdm = ret ? 0 : get_unaligned_le32(b + 0x14);
	p->seen |= *vdm;
	if (!ret)
		p->word = get_unaligned_le32(b + 0x1c);
	if (*vdm) {
		ret = xfer(p->pd, PD_ADDR, clear, sizeof(clear), NULL, 0);
		usleep_range(10000, 12000);
		ret = ret ?: pd_query(p);
	}
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	return ret;
}

/* Header, VDM header with the SVID on top, then the first data object. */
static int pd_message(struct usbc_port *p, u16 reg, u16 *svid, u32 *vdo)
{
	u8 b[0x20];
	int ret;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	pd_wake(p);
	ret = pd_read(p, reg, b, sizeof(b));
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	if (ret)
		return ret;
	*svid = get_unaligned_le16(b + 6);
	*vdo = get_unaligned_le32(b + 8);
	return 0;
}

static int rd_write(struct usbc_port *p, u8 reg, u8 val)
{
	const u8 b[] = { reg, val };
	int ret;

	i2c_lock_bus(p->rd, I2C_LOCK_SEGMENT);
	ret = xfer(p->rd, p->info->rd_addr, b, sizeof(b), NULL, 0);
	i2c_unlock_bus(p->rd, I2C_LOCK_SEGMENT);
	return ret;
}

static int rd_read(struct usbc_port *p, u8 reg)
{
	u8 val;
	int ret;

	i2c_lock_bus(p->rd, I2C_LOCK_SEGMENT);
	ret = xfer(p->rd, p->info->rd_addr, &reg, 1, &val, 1);
	i2c_unlock_bus(p->rd, I2C_LOCK_SEGMENT);
	return ret ?: val;
}

/* Lane routing. AUX is connected only for a monitor. */
static int rd_mode(struct usbc_port *p, u8 mode)
{
	bool dp = mode == RD_DP_USB(0) || mode == RD_DP_USB(1);
	int ret = 0;

	if (!dp)
		gpiod_set_value_cansleep(p->aux, 0);
	if (p->chip)
		ret = rd_write(p, 0x40, mode) ?: rd_write(p, 0xa0, dp ? 0 : 2) ?:
		      rd_write(p, 0xa1, dp ? 4 : 0);
	if (dp) {
		gpiod_set_value_cansleep(p->aux_select, !p->normal);
		gpiod_set_value_cansleep(p->aux, 1);
	}
	return ret;
}

static int rd_init(struct usbc_port *p)
{
	static const u8 tune[][2] = {
		{ 0x40, 0x80 }, { 0xa0, 0x02 }, { 0x8d, 0x01 }, { 0x90, 0x01 }, { 0x50, 0x20 },
		{ 0x51, 0x40 }, { 0x54, 0x00 }, { 0x5c, 0x04 }, { 0x5d, 0x44 }, { 0x55, 0x00 },
		{ 0x56, 0x00 }, { 0x57, 0x00 }, { 0x58, 0x00 }, { 0x59, 0x00 }, { 0x5a, 0x00 },
		{ 0x5b, 0x00 }, { 0x5f, 0x00 }, { 0x60, 0x00 }, { 0x61, 0x03 }, { 0x65, 0x40 },
		{ 0x66, 0x00 }, { 0x67, 0x03 },
	};
	int i, ret;

	if (rd_read(p, 0xad) != 0x69 || rd_read(p, 0xac) != 0x87)
		return -ENODEV;
	ret = rd_write(p, 0x9d, 0x80);
	usleep_range(10000, 12000);
	ret = ret ?: rd_write(p, 0x9d, 0);
	for (i = 0; i < ARRAY_SIZE(tune) && !ret; i++)
		ret = rd_write(p, tune[i][0], tune[i][1]);
	return ret ?: rd_write(p, 0x52, p->info->tune52) ?:
	       rd_write(p, 0x5e, p->info->tune5e) ?: rd_write(p, 0xa1, 0);
}

/* No CC or SBU short, no moisture. */
static bool healthy(const struct usbc_port *p)
{
	return !(p->state[3] & 0x60) && (p->lp[0] & 0xa8) == 0xa0;
}

/* Attached as source. */
static bool usable(const struct usbc_port *p)
{
	return (p->state[3] & 3) == 3 && healthy(p);
}

static int match_card(struct device *dev, const void *data)
{
	return !strncmp(dev_name(dev), "card", 4) && dev->driver_data;
}

/* The connector of the display controller that is wired to this port. */
static struct drm_connector *find_connector(struct usbc_port *p)
{
	struct device_node *np =
		of_find_node_by_path("/soc@0/display-subsystem@ae00000/display-controller@ae01000");
	struct platform_device *pdev = of_find_device_by_node(np);
	struct drm_connector *conn, *found = NULL;
	struct drm_connector_list_iter iter;
	struct device *card = pdev ? device_find_child(&pdev->dev, NULL, match_card) : NULL;
	struct drm_minor *minor = card ? dev_get_drvdata(card) : NULL;
	struct drm_encoder *encoder;

	of_node_put(np);
	if (!minor)
		goto out;
	drm_connector_list_iter_begin(minor->dev, &iter);
	drm_for_each_connector_iter(conn, &iter) {
		if (conn->connector_type != DRM_MODE_CONNECTOR_DisplayPort ||
		    !conn->funcs->oob_hotplug_event)
			continue;
		drm_connector_for_each_possible_encoder(conn, encoder) {
			struct drm_bridge *b = drm_bridge_chain_get_first_bridge(encoder);

			if (b && b->hdmi_audio_dev && b->hdmi_audio_dev->of_node == p->dp)
				found = conn;
			drm_bridge_put(b);
		}
		if (found) {
			drm_connector_get(found);
			break;
		}
	}
	drm_connector_list_iter_end(&iter);
out:
	put_device(card);
	if (pdev)
		put_device(&pdev->dev);
	return found;
}

/* Runs on its own, because the display driver reads the monitor's data here. */
static void hpd_work(struct work_struct *work)
{
	struct usbc_port *p = container_of(work, struct usbc_port, hpd_work);
	bool hpd = READ_ONCE(p->hpd), irq = xchg(&p->hpd_irq, false);
	struct drm_connector *conn;
	int i;

	if (hpd == p->hpd_told && !(hpd && irq))
		return;
	conn = find_connector(p);
	if (!conn)
		return;		/* port_poll() tries again */
	/* A dock may find its monitor later. Leave a running picture alone. */
	if (p->hpd_told && (!hpd || !READ_ONCE(conn->encoder)))
		conn->funcs->oob_hotplug_event(conn, connector_status_disconnected);
	if (hpd && (!p->hpd_told || !READ_ONCE(conn->encoder)))
		conn->funcs->oob_hotplug_event(conn, connector_status_connected);
	/* Some adapters need a moment before they answer. */
	for (i = 0; i < 3 && hpd && READ_ONCE(conn->status) != connector_status_connected; i++) {
		msleep(500);
		if (!READ_ONCE(p->hpd))
			break;
		conn->funcs->oob_hotplug_event(conn, connector_status_disconnected);
		conn->funcs->oob_hotplug_event(conn, connector_status_connected);
	}
	if (hpd && conn->status != connector_status_connected)
		WRITE_ONCE(p->no_answer, true);
	if (hpd != p->hpd_told)
		dev_info(p->dev, "port %c: monitor %s\n", p->name, !hpd ? "gone" :
			 conn->status == connector_status_connected ? "connected" : "does not answer");
	WRITE_ONCE(p->hpd_told, hpd);
	drm_connector_put(conn);
}

static void dp_reset(struct usbc_port *p)
{
	p->pins = 0;
	p->pin = 0;
	p->vdo = 0;
	WRITE_ONCE(p->hpd, false);
}

/* Orientation and USB lanes. Needs no 5 V: a dock may power itself. */
static int data_on(struct usbc_port *p)
{
	int flip = gpiod_get_value_cansleep(p->flip);

	if (flip < 0)
		return flip;
	p->normal = flip;
	if (typec_switch_set(p->sw, flip ? TYPEC_ORIENTATION_NORMAL : TYPEC_ORIENTATION_REVERSE))
		dev_warn(p->dev, "port %c: PHY orientation not set\n", p->name);
	if (rd_mode(p, RD_USB(flip)))
		dev_warn(p->dev, "port %c: redriver does not answer\n", p->name);
	p->data = true;
	return 0;
}

static void data_off(struct usbc_port *p)
{
	dp_reset(p);
	if (rd_mode(p, RD_SAFE))
		dev_warn(p->dev, "port %c: redriver does not answer\n", p->name);
	p->data = false;
}

static void dp_pins(struct usbc_port *p)
{
	bool receptacle, second;
	u16 svid;
	u32 vdo;

	if (pd_message(p, MSG_MODES, &svid, &vdo) || svid != DP_SVID)
		return;
	receptacle = vdo & BIT(6);
	second = (vdo & 3) == 2 ? !receptacle : receptacle;
	p->pins = second ? vdo >> 16 : vdo >> 8;
}

static void dp_status(struct usbc_port *p, u16 reg)
{
	/* D and F leave room for USB 3. Two lanes also work with C and E. */
	static const u8 order[] = { 0x08, 0x04, 0x20, 0x10 };
	u16 svid;
	u32 vdo;
	int i;

	if (pd_message(p, reg, &svid, &vdo) || svid != DP_SVID)
		return;
	p->vdo = vdo;
	if (!p->pins)
		dp_pins(p);
	if (!p->pin && (vdo & 3)) {
		for (i = 0; i < ARRAY_SIZE(order) && !p->pin; i++)
			p->pin = p->pins & order[i];
		if (!p->pin) {
			dev_warn(p->dev, "port %c: no usable DisplayPort pins in %#x\n",
				 p->name, p->pins);
			return;
		}
		if (pd_command(p, 3, 0x30, p->pin) || rd_mode(p, RD_DP_USB(p->normal))) {
			dev_warn(p->dev, "port %c: DisplayPort set-up failed\n", p->name);
			p->pin = 0;
			return;
		}
		dev_info(p->dev, "port %c: DisplayPort, pins %#x of %#x\n",
			 p->name, p->pin, p->pins);
	}
	if (!p->pin)
		return;
	if (vdo & BIT(8))
		WRITE_ONCE(p->hpd_irq, true);
	WRITE_ONCE(p->hpd, vdo & BIT(7));
}

static void dp_poll(struct usbc_port *p, u32 vdm)
{
	if (vdm & VDM_ID) {
		dp_reset(p);
		rd_mode(p, RD_USB(p->normal));
	}
	if (vdm & VDM_MODES) {
		dp_pins(p);
		pd_command(p, 3, 0x32, -1);
	}
	if (vdm & VDM_DP_STATUS)
		dp_status(p, MSG_DP_STATUS);
	if (vdm & VDM_ATTENTION)
		dp_status(p, MSG_ATTENTION);
	/*
	 * A device that was there before this driver has sent its messages
	 * already. Take them from the buffers, or ask for them again.
	 */
	p->quiet = vdm || p->pin ? 0 : p->quiet + 1;
	if (p->quiet != QUIET_POLLS)
		return;
	p->quiet = 0;
	if (p->word & DP_ON) {
		dp_pins(p);
		dp_status(p, MSG_ATTENTION);
		if (!p->pin)
			dp_status(p, MSG_DP_STATUS);
	}
	if (!p->pin && !p->seen)
		p->alt = false;
}

/*
 * Enable the messages. The second command also negotiates the contract again
 * and interrupts the supply, so a device gets it only if it was off.
 */
static int dp_start(struct usbc_port *p, bool host)
{
	return pd_command(p, 3, 0x31, -1) ?:
	       !host || !(p->word & PD_ON) ? pd_command(p, 3, 0x42, -1) : 0;
}

/* Also opens the consumer path, so never call this for a port that charges. */
static void port_off(struct usbc_port *p, const char *why)
{
	int ret;

	gpiod_set_value_cansleep(p->vbus, 0);
	ret = pd_provide(p, false);
	if (ret)
		dev_err(p->dev, "port %c: switch did not confirm open (%d)\n", p->name, ret);
	if (p->on)
		dev_info(p->dev, "port %c: 5 V off, %s\n", p->name, why);
	p->on = false;
	p->good = 0;
}

static void port_on(struct usbc_port *p)
{
	const char *why = "switch not confirmed";

	if (pd_provide(p, true))
		goto fail;
	why = "port changed";
	if (pd_update(p) || !usable(p) || p->cp[0] != 1 || p->cp[1] ||
	    gpiod_get_value_cansleep(p->flip) != p->normal)
		goto fail;
	gpiod_set_value_cansleep(p->vbus, 1);
	p->on = true;
	p->fails = 0;
	dev_info(p->dev, "port %c: 5 V on, plug %s\n", p->name,
		 p->normal ? "normal" : "reversed");
	return;
fail:
	p->fails++;
	dev_warn(p->dev, "port %c: no 5 V, %s (%d)\n", p->name, why, p->fails);
	port_off(p, why);
}

/* 5 V for the attached device. */
static void power_poll(struct usbc_port *p)
{
	if (p->on) {
		if (!usable(p) || p->cp[0] != 1 || p->cp[1])
			port_off(p, p->state[3] & 1 ? "role or fault" : "unplugged");
		return;
	}
	if (!(p->state[3] & 1))
		p->fails = 0;
	/* Left closed by something else, for example a killed test. */
	if (usable(p) && p->cp[0] == 1 && !p->cp[1] && p->fails < MAX_FAILS) {
		p->fails++;
		port_off(p, "stale switch");
		return;
	}
	if (!usable(p) || p->cp[0] || p->cp[1] || p->cp[2] || p->fails >= MAX_FAILS) {
		p->good = 0;
		return;
	}
	if (++p->good >= 2 && p->data)
		port_on(p);
}

static void port_poll(struct usbc_port *p)
{
	bool host, attached;
	u32 vdm = 0;

	if (pd_update(p)) {
		if (p->on)
			port_off(p, "controller does not answer");
		if (p->data)
			data_off(p);
		p->good = 0;
		goto hpd;
	}
	/* Attached and in the host role, whoever supplies the power. */
	host = (p->state[3] & 5) == 5 && healthy(p);
	if (host && !p->data)
		data_on(p);
	power_poll(p);
	if (!host && p->data)
		data_off(p);
	if (!displayport || !p->dp)
		return;
	attached = p->state[3] & 1;
	if (p->attached != attached) {
		p->starts = 0;
		p->seen = 0;
		p->quiet = 0;
		if (!attached)
			p->alt = false;
	}
	p->attached = attached;
	/* A port with an adapter is left alone, its contract belongs to nt545chg. */
	if (attached && !host)
		goto hpd;
	if (host || !p->alt) {
		if (pd_events(p, &vdm))
			goto hpd;
		/* Off after a reset of the controller. */
		if (!(p->word & ALT_ON) || !(p->word & PD_ON))
			p->alt = false;
	}
	if (!p->alt && host && !p->seen && (p->word & ALT_ON) && !p->starts) {
		/* First give a device the time to report by itself. */
		p->starts++;
		p->alt = true;
	} else if (!p->alt && p->starts < MAX_STARTS) {
		p->starts++;
		p->alt = !dp_start(p, host);
	}
	if (xchg(&p->no_answer, false) && p->starts < MAX_STARTS) {
		/* It may have lost its state together with its supply. */
		dp_reset(p);
		p->seen = 0;
		p->alt = false;
	}
	if (p->data)
		dp_poll(p, vdm);
hpd:
	if (p->dp && (p->hpd != READ_ONCE(p->hpd_told) || READ_ONCE(p->hpd_irq)))
		queue_work(system_long_wq, &p->hpd_work);
}

static void usbc_poll(struct work_struct *work)
{
	struct usbc *u = container_of(to_delayed_work(work), struct usbc, poll);
	bool busy = false;
	int i;

	mutex_lock(&u->lock);
	for (i = 0; i < 2; i++) {
		port_poll(&u->port[i]);
		busy |= u->port[i].on || u->port[i].data || u->port[i].good;
	}
	mutex_unlock(&u->lock);
	queue_delayed_work(system_freezable_wq, &u->poll,
			   msecs_to_jiffies(busy ? POLL_BUSY_MS : POLL_IDLE_MS));
}

static ssize_t ports_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct usbc *u = dev_get_drvdata(dev);
	int i, len = 0;

	mutex_lock(&u->lock);
	for (i = 0; i < 2; i++) {
		struct usbc_port *p = &u->port[i];
		struct drm_connector *conn = p->dp ? find_connector(p) : NULL;

		len += sysfs_emit_at(buf, len, "%c 5V %s plug %s redriver %s phy-switch %s state %4phN lp %4phN switch %4phN fails %d dp %s pins %#x/%#x status %#x messages %#x word %#x starts %d monitor %s %s\n",
				     p->name, p->on ? "on" : "off",
				     !p->on ? "-" : p->normal ? "normal" : "reversed",
				     p->chip ? "yes" : "no", p->sw ? "yes" : "no",
				     p->state, p->lp, p->cp, p->fails,
				     !p->dp ? "off" : p->pin ? "on" : p->alt ? "ready" : "no",
				     p->pin, p->pins, p->vdo, p->seen, p->word, p->starts,
				     p->hpd_told ? "yes" : "no",
				     conn ? conn->name : "-");
		if (conn)
			drm_connector_put(conn);
	}
	mutex_unlock(&u->lock);
	return len;
}
static DEVICE_ATTR_RO(ports);

static struct attribute *usbc_attrs[] = { &dev_attr_ports.attr, NULL };
ATTRIBUTE_GROUPS(usbc);

static void put_adapter(void *adap)
{
	i2c_put_adapter(adap);
}

static void put_node(void *np)
{
	of_node_put(np);
}

static void put_switch(void *sw)
{
	typec_switch_put(sw);
}

static struct i2c_adapter *get_adapter(struct device *dev, const char *path)
{
	struct device_node *np = of_find_node_by_path(path);
	struct i2c_adapter *adap = np ? of_get_i2c_adapter_by_node(np) : NULL;
	int ret;

	of_node_put(np);
	if (!adap)
		return ERR_PTR(-EPROBE_DEFER);
	ret = devm_add_action_or_reset(dev, put_adapter, adap);
	return ret ? ERR_PTR(ret) : adap;
}

static int port_init(struct device *dev, struct usbc_port *p, int i)
{
	struct fwnode_handle *fw = device_get_named_child_node(dev, infos[i].node);
	int ret;

	if (!fw)
		return -ENODEV;
	p->dev = dev;
	p->info = &infos[i];
	p->name = 'A' + i;
	p->pd = get_adapter(dev, p->info->pd_bus);
	p->rd = get_adapter(dev, p->info->rd_bus);
	ret = PTR_ERR_OR_ZERO(p->pd) ?: PTR_ERR_OR_ZERO(p->rd);
	if (ret)
		goto out;
	p->sw = fwnode_typec_switch_get(fw);
	ret = PTR_ERR_OR_ZERO(p->sw);
	if (ret) {
		p->sw = NULL;
		goto out;
	}
	if (p->sw)
		ret = devm_add_action_or_reset(dev, put_switch, p->sw);
	if (ret)
		goto out;
	p->flip = devm_fwnode_gpiod_get(dev, fw, "flip", GPIOD_IN, "nt545-usbc-flip");
	p->vbus = devm_fwnode_gpiod_get(dev, fw, "vbus", GPIOD_ASIS, "nt545-usbc-5v");
	p->aux = devm_fwnode_gpiod_get(dev, fw, "aux", GPIOD_OUT_LOW, "nt545-usbc-aux");
	p->aux_select = devm_fwnode_gpiod_get(dev, fw, "aux-select", GPIOD_OUT_LOW,
					      "nt545-usbc-aux-select");
	ret = PTR_ERR_OR_ZERO(p->flip) ?: PTR_ERR_OR_ZERO(p->vbus) ?:
	      PTR_ERR_OR_ZERO(p->aux) ?: PTR_ERR_OR_ZERO(p->aux_select);
	if (ret)
		goto out;
	INIT_WORK(&p->hpd_work, hpd_work);
	p->dp = of_find_node_by_path(p->info->dp);
	if (p->dp) {
		ret = devm_add_action_or_reset(dev, put_node, p->dp);
		if (ret)
			goto out;
		if (!of_device_is_available(p->dp))
			p->dp = NULL;
	}
	/* Keep the supply of a device that the firmware has switched on. */
	p->on = !pd_update(p) && usable(p) && p->cp[0] == 1 && !p->cp[1] &&
		gpiod_get_value_cansleep(p->vbus) == 1;
	ret = gpiod_direction_output(p->vbus, p->on);
	if (ret)
		goto out;
	if (p->on)
		dev_info(dev, "port %c: 5 V is on already\n", p->name);
	ret = rd_init(p);
	p->chip = !ret;
	if (ret)
		dev_warn(dev, "port %c: no PS5169 (%d), USB 2 only\n", p->name, ret);
	if (!p->sw)
		dev_warn(dev, "port %c: PHY without orientation switch, USB 3 in one plug direction only\n",
			 p->name);
	ret = 0;
out:
	fwnode_handle_put(fw);
	return ret;
}

static void usbc_quiesce(struct usbc *u, bool tell)
{
	int i;

	cancel_delayed_work_sync(&u->poll);
	mutex_lock(&u->lock);
	for (i = 0; i < 2; i++) {
		struct usbc_port *p = &u->port[i];

		cancel_work_sync(&p->hpd_work);
		WRITE_ONCE(p->hpd, false);
		if (tell && p->dp)
			hpd_work(&p->hpd_work);
		if (p->on)
			port_off(p, "driver stopped");
		if (p->data)
			data_off(p);
		p->alt = false;
	}
	mutex_unlock(&u->lock);
}

static int usbc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct usbc *u = devm_kzalloc(dev, sizeof(*u), GFP_KERNEL);
	int i, ret;

	if (!u)
		return -ENOMEM;
	mutex_init(&u->lock);
	for (i = 0; i < 2; i++) {
		ret = port_init(dev, &u->port[i], i);
		if (ret)
			return dev_err_probe(dev, ret, "port %c\n", 'A' + i);
	}
	platform_set_drvdata(pdev, u);
	INIT_DELAYED_WORK(&u->poll, usbc_poll);
	queue_delayed_work(system_freezable_wq, &u->poll, 0);
	return 0;
}

static void usbc_remove(struct platform_device *pdev)
{
	usbc_quiesce(platform_get_drvdata(pdev), true);
}

/* The display driver has shut down already. */
static void usbc_shutdown(struct platform_device *pdev)
{
	usbc_quiesce(platform_get_drvdata(pdev), false);
}

static int usbc_suspend(struct device *dev)
{
	usbc_quiesce(dev_get_drvdata(dev), false);
	return 0;
}

static int usbc_resume(struct device *dev)
{
	struct usbc *u = dev_get_drvdata(dev);

	queue_delayed_work(system_freezable_wq, &u->poll, 0);
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(usbc_pm, usbc_suspend, usbc_resume);

static const struct of_device_id usbc_of[] = { { .compatible = "samsung,nt545-usb-c" }, {} };

static struct platform_driver usbc_driver = {
	.driver = {
		.name = "nt545usbc",
		.of_match_table = usbc_of,
		.pm = pm_sleep_ptr(&usbc_pm),
		.dev_groups = usbc_groups,
	},
	.probe = usbc_probe,
	.remove = usbc_remove,
	.shutdown = usbc_shutdown,
};

static const struct { const char *path; phandle handle; } expected[] = {
	{ "/soc@0/pinctrl@3100000", 0x34 },
	{ "/soc@0/phy@88e8000", 0x5e },
	{ "/soc@0/phy@88ee000", 0x61 },
};

/* The overlay stays until reboot, also when the module is unloaded. */
static int __init usbc_init(void)
{
	struct device_node *np;
	int i, overlay, ret;
	bool ok;

	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(expected); i++) {
		np = of_find_node_by_path(expected[i].path);
		ok = np && np->phandle == expected[i].handle;
		of_node_put(np);
		if (!ok) {
			pr_err("nt545usbc: unexpected device tree at %s\n", expected[i].path);
			return -ENODEV;
		}
	}
	np = of_find_node_by_path("/nt545-usb-c");
	of_node_put(np);
	if (!np) {
		ret = of_overlay_fdt_apply(usbc_dtbo, usbc_dtbo_len, &overlay, NULL);
		if (ret)
			return ret;
	}
	return platform_driver_register(&usbc_driver);
}
module_init(usbc_init);

static void __exit usbc_exit(void)
{
	platform_driver_unregister(&usbc_driver);
}
module_exit(usbc_exit);

MODULE_LICENSE("GPL");
MODULE_SOFTDEP("pre: nt545pd");
MODULE_DESCRIPTION("NT545XLA USB-C 5 V output, plug orientation and DisplayPort");
