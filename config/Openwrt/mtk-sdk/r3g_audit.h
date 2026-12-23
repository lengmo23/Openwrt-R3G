/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef R3G_AUDIT_H
#define R3G_AUDIT_H
#include <linux/notifier.h>
extern struct atomic_notifier_head r3g_flow_events;
extern struct blocking_notifier_head r3g_fe_reset_chain;
extern atomic_t r3g_rx_epoch;
enum r3g_event { R3G_ADD, R3G_REVOKE, R3G_MAP, R3G_CLEAR, R3G_LOST };
struct r3g_flow_event {
	unsigned long cookie;
	u32 epoch;
	u64 serial;
	u16 index;
	int port;
	const struct mtk_foe_entry *foe;
};
#endif
