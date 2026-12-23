// SPDX-License-Identifier: GPL-2.0-only
/* Passive MT7621 V1 diagnostic. No device registration, PPE writes or verdict
 * changes. The native driver owns the table, so never dereference an index.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/etherdevice.h>
#include <linux/netfilter_ipv4.h>
#include <linux/if_vlan.h>
#include <net/ip.h>
#include <net/arp.h>
#include <net/route.h>
#include <net/neighbour.h>
#include <net/netfilter/nf_conntrack.h>
#include "nf_hnat_mtk.h"
#include "port.h"
#include "rx_policy.h"

extern atomic_t r3g_rx_users;
extern atomic_t r3g_rx_epoch;
static atomic_t seen = ATOMIC_INIT(0);
static atomic_t eligible = ATOMIC_INIT(0);

static unsigned int observe(void *priv, struct sk_buff *skb,
			    const struct nf_hook_state *state)
{
	const struct r3g_rx_snapshot *rx = skb_ext_find(skb, SKB_EXT_R3G_RX);
	struct net_device_path_stack stack = {};
	struct hnat_desc desc = {};
	const struct net_device *conduit;
	enum ip_conntrack_info info;
	struct nf_conn *ct;
	struct neighbour *n;
	struct dst_entry *dst;
	struct rtable *rt;
	__be32 nexthop;
	struct iphdr iph, *ip;
	u8 dest[ETH_ALEN] __aligned(2);
	int port;

	if (!rx)
		return NF_ACCEPT;
	atomic_inc(&seen);
	if (!state->out || state->out->addr_len != ETH_ALEN || !skb->skb_iif || skb_is_gso(skb) ||
	    skb_vlan_tag_present(skb) || skb->encapsulation || skb->mark ||
	    skb->protocol != htons(ETH_P_IP) || (rx->epoch & 1) ||
	    rx->epoch != atomic_read(&r3g_rx_epoch))
		return NF_ACCEPT;

	/* SDK sport has four bits. The native SPECIAL_TAG bit is not sport. */
	desc.entry = rx->rxd4 & MTK_RXD4_FOE_ENTRY;
	desc.crsn = FIELD_GET(MTK_RXD4_PPE_CPU_REASON, rx->rxd4);
	desc.sport = RX_DMA_GET_SPORT(rx->rxd4);
	if (desc.crsn != HIT_UNBIND_RATE_REACH || desc.entry == MTK_RXD4_FOE_ENTRY ||
	    desc.sport != 1)
		return NF_ACCEPT;
	ip = skb_header_pointer(skb, skb_network_offset(skb), sizeof(iph), &iph);
	if (!ip || ip->version != 4 || ip->ihl != 5 || ip_is_fragment(ip) ||
	    (ip->protocol != IPPROTO_TCP && ip->protocol != IPPROTO_UDP))
		return NF_ACCEPT;
	ct = nf_ct_get(skb, &info);
	if (!ct || (info != IP_CT_ESTABLISHED && info != IP_CT_ESTABLISHED_REPLY) ||
	    !nf_ct_is_confirmed(ct) || nf_ct_is_dying(ct) ||
	    !(READ_ONCE(ct->status) & IPS_ASSURED) ||
	    (READ_ONCE(ct->status) & (IPS_OFFLOAD | IPS_HW_OFFLOAD)))
		return NF_ACCEPT;
	dst = skb_dst(skb);
	if (!dst || dst_xfrm(dst) || dst->dev != state->out)
		return NF_ACCEPT;
	rt = skb_rtable(skb);
	if (rt->rt_gw_family == AF_INET6 || rt->rt_type != RTN_UNICAST)
		return NF_ACCEPT;
	nexthop = rt_nexthop(rt, ip->daddr);
	/* Read an existing ARP entry only. Never initiate resolution. */
	n = neigh_lookup(&arp_tbl, &nexthop, state->out);
	if (!n)
		return NF_ACCEPT;
	if (!(READ_ONCE(n->nud_state) & NUD_VALID)) {
		neigh_release(n);
		return NF_ACCEPT;
	}
	neigh_ha_snapshot((char *)dest, n, state->out);
	neigh_release(n);
	if (!is_valid_ether_addr(dest))
		return NF_ACCEPT;

	rcu_read_lock();
	conduit = dev_get_by_index_rcu(state->net, rx->conduit);
	if (conduit && !dev_fill_forward_path(state->out, dest, &stack)) {
		port = r3g_wired_port(&stack, conduit);
		if (r3g_candidate(rx->epoch, atomic_read(&r3g_rx_epoch),
				  rx->ingress, port))
			atomic_inc(&eligible);
	}
	rcu_read_unlock();
	return NF_ACCEPT;
}

static const struct nf_hook_ops watch = {
	.hook = observe,
	.pf = NFPROTO_IPV4,
	.hooknum = NF_INET_POST_ROUTING,
	.priority = NF_IP_PRI_LAST,
};

static int __init watch_init(void)
{
	int err;

	if (!of_machine_is_compatible("xiaomi,mi-router-3g"))
		return -ENODEV;
	err = nf_register_net_hook(&init_net, &watch);
	if (!err)
		atomic_inc(&r3g_rx_users);
	return err;
}

static void __exit watch_exit(void)
{
	atomic_dec(&r3g_rx_users);
	nf_unregister_net_hook(&init_net, &watch);
	synchronize_net();
	pr_info("R3G RX snapshots=%d candidates=%d (no binds)\n",
		atomic_read(&seen), atomic_read(&eligible));
}
module_init(watch_init);
module_exit(watch_exit);
MODULE_LICENSE("GPL");
