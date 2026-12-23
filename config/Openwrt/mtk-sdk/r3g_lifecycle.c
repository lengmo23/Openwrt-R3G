// SPDX-License-Identifier: GPL-2.0-only
/* Observe successful native installs and revocations without owning the PPE. */
#include <linux/module.h>
#include <linux/hash.h>
#include <linux/of.h>
#include <linux/netdevice.h>
#include "nf_hnat_mtk.h"
#include "hnat.h"
#include "../r3g_audit.h"
#include "lifecycle.h"

#define SLOT_BITS 9
static struct r3g_slot slots[1 << SLOT_BITS];
/* ppe_lock -> slot_lock only. No reverse lookup into driver or MMIO. */
struct binding {
	unsigned long cookie;
	u64 serial;
	u32 epoch;
};
static struct binding bindings[MTK_PPE_ENTRIES];
static unsigned int mapped, cleared, lost, stale;
extern atomic_t r3g_rx_users;
static DEFINE_SPINLOCK(slot_lock);
static unsigned int added, removed, skipped, flushed, incompatible, active;

/* Compare the V1.1 IPv4 tuple fields only. Do not copy IB1 state, IB2,
 * DMA addresses, MAC data or uninitialized padding into a live entry.
 */
static bool tuple_layout_ok(const struct mtk_foe_entry *src)
{
	const struct mtk_foe_ipv4 *ip = &src->ipv4;
	struct foe_entry shadow = {};
	struct hnat_ipv4_hnapt *p = &shadow.ipv4_hnapt;

	static_assert(sizeof(shadow) == MTK_FOE_ENTRY_V1_SIZE);
	static_assert(sizeof(ip->orig) == 12);
	static_assert(offsetof(struct foe_entry, ipv4_hnapt.sip) ==
		      offsetof(struct mtk_foe_entry, ipv4.orig));
	static_assert(offsetof(struct foe_entry, ipv4_hnapt.new_sip) ==
		      offsetof(struct mtk_foe_entry, ipv4.new));
	if (FIELD_GET(MTK_FOE_IB1_PACKET_TYPE, src->ib1) != IPV4_HNAPT)
		return false;
	p->sip = ip->orig.src_ip;
	p->dip = ip->orig.dest_ip;
	p->sport = ip->orig.src_port;
	p->dport = ip->orig.dest_port;
	p->new_sip = ip->new.src_ip;
	p->new_dip = ip->new.dest_ip;
	p->new_sport = ip->new.src_port;
	p->new_dport = ip->new.dest_port;
	return !memcmp(p, &ip->orig, sizeof(ip->orig)) &&
	       !memcmp((u8 *)p + offsetof(struct hnat_ipv4_hnapt, new_sip),
		       &ip->new, sizeof(ip->new));
}

static int flow_event(struct notifier_block *nb, unsigned long type, void *ptr)
{
	const struct r3g_flow_event *ev = ptr;
	struct r3g_slot *slot = &slots[hash_long(ev->cookie, SLOT_BITS)];

	spin_lock_bh(&slot_lock);
	if (type == R3G_MAP || type == R3G_CLEAR || type == R3G_LOST) {
		struct binding *b;

		if (ev->index >= ARRAY_SIZE(bindings) || !ev->serial ||
		    ev->epoch != atomic_read(&r3g_rx_epoch) || (ev->epoch & 1)) {
			stale++;
			goto done;
		}
		b = &bindings[ev->index];
		if (type == R3G_MAP) {
			if (b->serial)
				lost++;
			*b = (struct binding){ ev->cookie, ev->serial, ev->epoch };
			mapped++;
		} else if (b->cookie == ev->cookie && b->serial == ev->serial &&
			   b->epoch == ev->epoch) {
			*b = (struct binding){};
			if (type == R3G_CLEAR)
				cleared++;
			else
				lost++;
		} else {
			stale++;
		}
	} else if (type == R3G_REVOKE) {
		if (r3g_forget(slot, ev->cookie)) {
			removed++;
			active--;
		}
	} else if (type == R3G_ADD) {
		if (!ev->foe || !tuple_layout_ok(ev->foe))
			incompatible++;
		else if (r3g_record(slot, ev->cookie, ev->epoch,
				    atomic_read(&r3g_rx_epoch), ev->port)) {
			added++;
			active++;
		} else {
			skipped++;
		}
	}
done:
	spin_unlock_bh(&slot_lock);
	return NOTIFY_DONE;
}

static void invalidate_slots(bool link_change)
{
	spin_lock_bh(&slot_lock);
	/* Preserve the odd reset-in-progress bit across link notifications. */
	if (link_change)
		atomic_add(2, &r3g_rx_epoch);
	memset(slots, 0, sizeof(slots));
	memset(bindings, 0, sizeof(bindings));
	flushed += active;
	active = 0;
	spin_unlock_bh(&slot_lock);
}

static int reset_event(struct notifier_block *nb, unsigned long ready, void *ptr)
{
	if (!ready)
		invalidate_slots(false);
	return NOTIFY_DONE;
}

static int link_event(struct notifier_block *nb, unsigned long type, void *ptr)
{
	switch (type) {
	case NETDEV_GOING_DOWN:
	case NETDEV_UNREGISTER:
	case NETDEV_CHANGEUPPER:
	case NETDEV_CHANGEADDR:
	case NETDEV_CHANGE:
		invalidate_slots(true);
	}
	return NOTIFY_DONE;
}

static struct notifier_block flows = { .notifier_call = flow_event };
static struct notifier_block reset = { .notifier_call = reset_event, .priority = 1 };
static struct notifier_block links = { .notifier_call = link_event };

static int __init lifecycle_init(void)
{
	int err;

	if (!of_machine_is_compatible("xiaomi,mi-router-3g"))
		return -ENODEV;
	err = register_netdevice_notifier(&links);
	if (err)
		return err;
	err = blocking_notifier_chain_register(&r3g_fe_reset_chain, &reset);
	if (err)
		goto unlink;
	err = atomic_notifier_chain_register(&r3g_flow_events, &flows);
	if (!err) {
		atomic_inc(&r3g_rx_users);
		return 0;
	}
	blocking_notifier_chain_unregister(&r3g_fe_reset_chain, &reset);
unlink:
	unregister_netdevice_notifier(&links);
	return err;
}

static void __exit lifecycle_exit(void)
{
	atomic_dec(&r3g_rx_users);
	atomic_notifier_chain_unregister(&r3g_flow_events, &flows);
	blocking_notifier_chain_unregister(&r3g_fe_reset_chain, &reset);
	unregister_netdevice_notifier(&links);
	synchronize_net();
	invalidate_slots(false);
	pr_info("R3G map=%u clear=%u lost=%u stale=%u\n", mapped, cleared, lost, stale);
	pr_info("R3G lifecycle add=%u revoke=%u flush=%u skip=%u mismatch=%u\n",
		added, removed, flushed, skipped, incompatible);
}
module_init(lifecycle_init);
module_exit(lifecycle_exit);
MODULE_LICENSE("GPL");
