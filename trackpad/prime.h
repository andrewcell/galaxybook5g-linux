/* SPDX-License-Identifier: GPL-2.0 */
/* SSTP0001 needs a combined descriptor transfer before the SMBus probe. */
static int nt545_prime(struct i2c_client *cl)
{
	u8 reg[] = { 0x0e, 0 }, desc[30];
	struct i2c_msg msg[] = {
		{ .addr = cl->addr, .len = sizeof(reg), .buf = reg },
		{ .addr = cl->addr, .flags = I2C_M_RD, .len = sizeof(desc), .buf = desc },
	};
	int ret = i2c_transfer(cl->adapter, msg, ARRAY_SIZE(msg));
	if (ret != ARRAY_SIZE(msg))
		return ret < 0 ? ret : -EIO;
	if (desc[0] != sizeof(desc) || desc[1] || desc[20] != 0xe5 ||
	    desc[21] != 0x14 || desc[22] != 0x0e || desc[23] != 0x65)
		return -ENODEV;
	return 0;
}
