/* SPDX-License-Identifier: GPL-2.0-only */
/* The caller serializes all access. A hash collision never replaces a live slot. */
struct r3g_slot {
	unsigned long cookie;
	u32 epoch;
	int live;
};

static int r3g_record(struct r3g_slot *slot, unsigned long cookie,
		      u32 saved, u32 epoch, int port)
{
	if (!epoch || saved != epoch || (epoch & 1) || port < 1 || port > 3)
		return 0;
	if (slot->live)
		return 0;
	*slot = (struct r3g_slot){ .cookie = cookie, .epoch = saved, .live = 1 };
	return 1;
}

static int r3g_forget(struct r3g_slot *slot, unsigned long cookie)
{
	if (!slot->live || slot->cookie != cookie)
		return 0;
	*slot = (struct r3g_slot){0};
	return 1;
}
