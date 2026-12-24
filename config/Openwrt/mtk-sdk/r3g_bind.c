// SPDX-License-Identifier: GPL-2.0-only
/* Plain IPv4 takeover for the vendor HNAT on R3G (MT7621, DSA).
 *
 * This is the only packet hook the vendor module registers. It binds a flow
 * after the packet passed the whole ruleset, and needs no skb headroom. Each
 * bound slot pins its conntrack, route and neighbour; when any of them, the
 * ruleset or the topology changes, the slot is erased behind r3g_erase().
 * Everything not explicitly accepted stays on the software path.
 *
 * WAN to Wi-Fi: MT7621 has no DMA path to the radios. The PPE translates and
 * returns the frame to the CPU, and r3g_wifi_rx() queues it on the AP netdev.
 * It forwards only frames that match a live binding, so a revoked Wi-Fi flow
 * stops even if the PPE still had it cached.
 *
 * Wi-Fi to WAN: once the download direction is bound, r3g_prerouting() marks a
 * packet of the reverse flow, the ruleset sees it, and postrouting places the
 * entry where the PPE will look. Later frames that match go into the PPE
 * instead of the stack. Until the PPE stamped a hit it only gets copies.
 */
#include <linux/debugfs.h>
#include <linux/if_arp.h>
#include <linux/if_bridge.h>
#include <linux/netfilter_bridge.h>
#include <linux/netfilter_ipv6.h>
#include <linux/seq_file.h>
#include <net/arp.h>
#include <net/gso.h>
#include <net/ip.h>
#include <net/ip6_fib.h>
#include <net/ipv6.h>
#include <net/netfilter/nf_conntrack.h>
#include <net/netfilter/nf_conntrack_core.h>
#include <net/netfilter/nf_conntrack_extend.h>
#include <net/netfilter/nf_conntrack_zones.h>
#include <net/route.h>
#include <net/xfrm.h>

#include "nf_hnat_mtk.h"
#include "hnat.h"
#include "../mtk_eth_soc.h"
#include "port.h"
#include "r3g_bind.h"

#define R3G_GDM1	GDMA1_FWD_CFG
#define R3G_PPE		0xe00
#define r3g_rd(reg)	readl(hnat_priv->fe_base + (reg))
#define r3g_wr(reg, v)	writel(v, hnat_priv->fe_base + (reg))
#define r3g_wait()	udelay(10)
#include "r3g_v1.h"

static_assert(sizeof(struct foe_entry) == 80);
#define R3G_MAX_BIND	1024

extern atomic_t r3g_rx_users;
extern atomic_t r3g_rx_epoch;
extern struct blocking_notifier_head r3g_ruleset_chain;
extern bool (__rcu *r3g_bound_rx)(struct sk_buff *skb, const struct mtk_rx_dma_v2 *rxd);

/* Clears itself when the hardware does not return usable frames. */
static bool wifi = true;
module_param(wifi, bool, 0600);
MODULE_PARM_DESC(wifi, "Translate WAN to Wi-Fi flows in the PPE");
static bool wifi_up;
module_param(wifi_up, bool, 0600);
MODULE_PARM_DESC(wifi_up, "Also translate their Wi-Fi to WAN direction");

struct r3g_binding {
	struct r3g_flow flow;
	struct nf_conn *ct;
	struct dst_entry *dst;
	struct neighbour *neigh;
	u32 timeout;
	struct net_device *ap;	/* Wi-Fi egress, else NULL */
	u32 stamp;
	bool up;		/* Wi-Fi ingress */
	bool hit;
	bool dead;		/* being revoked: feed the PPE no more */
	u32 seq, ack;
	u32 cookie;		/* of an IPv6 route */
	unsigned int probes;
	unsigned long probed;
	struct rcu_head rcu;
};

/* Lock order: rtnl or nft commit mutex, r3g_lock, ct->lock. */
static DEFINE_SPINLOCK(r3g_lock);
static struct r3g_ppe ppe;
static struct r3g_binding *binds[DEF_ETRY_NUM];
static DECLARE_BITMAP(bound, DEF_ETRY_NUM);
static DECLARE_BITMAP(stale, DEF_ETRY_NUM);
static DECLARE_BITMAP(soft, DEF_ETRY_NUM);	/* CPU checked, see r3g_erase() */
static DECLARE_BITMAP(zombie, DEF_ETRY_NUM);	/* released, not yet erased */
static DECLARE_BITMAP(want, DEF_ETRY_NUM);	/* upload flows to bind */
static unsigned int active, active_ap;
static struct delayed_work r3g_gc;
static struct dentry *r3g_dir;

enum { S_SEEN, S_PACKET, S_CT, S_ROUTE, S_PATH, S_SLOT, S_BOUND, S_AGED,
       S_REVOKED, S_FLUSH, S_WIFI_TX, S_WIFI_LATE, S_WIFI_BAD,
       S_UP_TX, S_UP_PROBE, S_UP_MISS, S_UP_REPEAT, S_MAX };
static const char * const stat_name[S_MAX] = {
	"rate_reached", "skip_packet", "skip_conntrack", "skip_route", "skip_path",
	"skip_slot", "bound", "aged", "revoked", "flushes", "wifi_tx", "wifi_late",
	"wifi_bad", "wifi_up_tx", "wifi_up_probe", "wifi_up_miss",
	"wifi_up_repeat" };
static atomic_t stat[S_MAX];
#define count(s) atomic_inc(&stat[s])

/* First frame the PPE returned for a Wi-Fi flow, for the bench log. */
static struct { u32 rxd2, rxd3, rxd4; u8 head[24]; } wifi_first;

static int r3g_user_port(const struct net_device *dev)
{
	const struct dsa_port *dp;

	if (!dsa_user_dev_check(dev))
		return -1;
	dp = dsa_port_from_netdev((struct net_device *)dev);
	return IS_ERR(dp) ? -1 : dp->index;
}

/* Hooked by br_netfilter, which the default kernel does not build. */
static bool r3g_from_br_nf(const struct sk_buff *skb)
{
#if IS_ENABLED(CONFIG_BRIDGE_NETFILTER)
	return nf_bridge_info_exists(skb);
#else
	return false;
#endif
}

/* The PPE limits PPPoE output to this, see hnat_hw_init(). */
#define R3G_PPP_MTU 1492

/* Port 1 if this is a PPPoE session directly on wan. Fills the L2 rewrite. */
static int r3g_pppoe(const struct net_device *dev, struct r3g_flow *f)
{
	static const u8 none[ETH_ALEN];
	struct net_device_path_stack stack = {};
	struct net_device_path *path = stack.path;

	if (dev->type != ARPHRD_PPP || dev_fill_forward_path(dev, none, &stack) ||
	    stack.num_paths != 3 || path->type != DEV_PATH_PPPOE ||
	    path->encap.proto != htons(ETH_P_PPP_SES) || !path->encap.id ||
	    !path[1].dev || !netif_running(path[1].dev) || !netif_carrier_ok(path[1].dev))
		return 0;
	f->sid = path->encap.id;
	ether_addr_copy(f->dmac, path->encap.h_dest);
	ether_addr_copy(f->smac, path[1].dev->dev_addr);
	memmove(path, path + 1, 2 * sizeof(*path));
	stack.num_paths = 2;
	return r3g_wired_port(&stack, hnat_priv->eth->netdev[0]) == 1;
}

/* The L3 ingress device must be the physical port, its plain bridge or, for
 * the WAN port, a PPPoE session on it.
 */
static bool r3g_ingress_ok(struct net_device *in, int port)
{
	struct net_device *dev;
	struct r3g_flow f;

	if (in->type == ARPHRD_PPP)
		return r3g_pppoe(in, &f) == port;
	if (!netif_is_bridge_master(in))
		return r3g_user_port(in) == port;
	if (br_vlan_enabled(in))
		return false;
	for_each_netdev_rcu(&init_net, dev)
		if (r3g_user_port(dev) == port)
			return netdev_master_upper_dev_get_rcu(dev) == in;
	return false;
}

/* cfg80211 names the type; its structs differ between backports and kernel. */
static bool r3g_is_wifi(const struct net_device *dev)
{
	return dev->dev.type && dev->dev.type->name && !strcmp(dev->dev.type->name, "wlan");
}

static int r3g_egress_port(const struct net_device *out, const u8 *dmac,
			   struct net_device **ap)
{
	struct net_device_path_stack stack = {};
	struct net_device_path_ctx ctx = { .dev = out };
	struct net_device_path path = {};

	*ap = NULL;
	if (netif_is_bridge_master(out)) {
		if (br_vlan_enabled(out))
			return 0;
		ether_addr_copy(ctx.daddr, dmac);
		if (out->netdev_ops->ndo_fill_forward_path(&ctx, &path))
			return 0;
	}
	if (r3g_is_wifi(ctx.dev)) {
		if (!READ_ONCE(wifi) || !netif_running(ctx.dev) || !netif_carrier_ok(ctx.dev))
			return 0;
		*ap = (struct net_device *)ctx.dev;
		return R3G_WIFI;
	}
	if (dev_fill_forward_path(out, dmac, &stack))
		return 0;
	return r3g_wired_port(&stack, hnat_priv->eth->netdev[0]);
}

static bool r3g_ct_ok(const struct nf_conn *ct)
{
	unsigned long status = READ_ONCE(ct->status);

	if (!(status & IPS_CONFIRMED) || !(status & IPS_ASSURED) ||
	    (status & (IPS_DYING | IPS_OFFLOAD | IPS_HW_OFFLOAD | IPS_SEQ_ADJUST |
		       IPS_NAT_CLASH | IPS_FIXED_TIMEOUT)) ||
	    nf_ct_is_expired(ct) || READ_ONCE(ct->mark))
		return false;
	return nf_ct_protonum(ct) != IPPROTO_TCP ||
	       READ_ONCE(ct->proto.tcp.state) == TCP_CONNTRACK_ESTABLISHED;
}

static bool r3g_still_valid(const struct r3g_binding *b)
{
	struct net_device *ap;
	struct r3g_flow f;
	u8 ha[ETH_ALEN] __aligned(2);

	if (b->up && !READ_ONCE(wifi_up))
		return false;

	if (!r3g_ct_ok(b->ct) || !dst_check(b->dst, b->cookie) ||
	    !netif_running(b->dst->dev) || !netif_carrier_ok(b->dst->dev))
		return false;
	if (!b->neigh)
		return r3g_pppoe(b->dst->dev, &f) == b->flow.port && f.sid == b->flow.sid &&
		       ether_addr_equal(f.dmac, b->flow.dmac) &&
		       ether_addr_equal(f.smac, b->flow.smac);
	if (b->neigh->dead || !(READ_ONCE(b->neigh->nud_state) & NUD_VALID))
		return false;
	neigh_ha_snapshot((char *)ha, b->neigh, b->dst->dev);
	return ether_addr_equal(ha, b->flow.dmac) &&
	       ether_addr_equal(b->dst->dev->dev_addr, b->flow.smac) &&
	       r3g_egress_port(b->dst->dev, ha, &ap) == b->flow.port && ap == b->ap;
}

static void r3g_release(u32 slot)
{
	struct r3g_binding *b = binds[slot];

	lockdep_assert_held(&r3g_lock);
	RCU_INIT_POINTER(binds[slot], NULL);
	__clear_bit(slot, bound);
	active--;
	active_ap -= !!b->ap;
	if (nf_ct_protonum(b->ct) == IPPROTO_TCP) {
		/* Conntrack missed the hardware's segments: relearn the window. */
		spin_lock(&b->ct->lock);
		b->ct->proto.tcp.seen[0].td_maxwin = 0;
		b->ct->proto.tcp.seen[1].td_maxwin = 0;
		spin_unlock(&b->ct->lock);
	}
	if (b->neigh)
		neigh_release(b->neigh);
	dst_release(b->dst);
	nf_ct_put(b->ct);
	kfree_rcu(b, rcu);
}

/* Erase before release. On failure the PPE input is off for good, so the
 * references can go: nothing bound can forward any more.
 */
static void r3g_drop(const unsigned long *victims)
{
	u32 slot;

	lockdep_assert_held(&r3g_lock);
	if (bitmap_empty(victims, DEF_ETRY_NUM))
		return;
	for_each_set_bit(slot, victims, DEF_ETRY_NUM)
		if (binds[slot])
			WRITE_ONCE(binds[slot]->dead, true);
	if (!ppe.quarantined && r3g_erase(&ppe, victims))
		pr_crit("r3g_hnat: cannot confirm revocation, PPE disabled until reboot\n");
	if (ppe.quarantined)
		victims = bound;
	for_each_set_bit(slot, victims, DEF_ETRY_NUM) {
		if (FIELD_GET(GENMASK(29, 28), READ_ONCE(ppe.table[slot].info_blk1)) == BIND)
			__set_bit(slot, zombie);
		else
			__clear_bit(slot, zombie);
		if (!binds[slot])
			continue;
		r3g_release(slot);
		count(S_REVOKED);
	}
	if (!(ppe.hold & R3G_HOLD_SOFT))
		return;
	if (bitmap_empty(zombie, DEF_ETRY_NUM)) {
		ppe.hold &= ~R3G_HOLD_SOFT;
		r3g_feed(&ppe, 1);
	} else {
		mod_delayed_work(system_wq, &r3g_gc, HZ / 50);
	}
}

/* A packet that was already past the old ruleset must not bind afterwards.
 * Its RX snapshot carries the previous epoch; bit 0 belongs to FE reset.
 */
static void r3g_revoke_all(void)
{
	atomic_add(2, &r3g_rx_epoch);
	spin_lock_bh(&r3g_lock);
	r3g_drop(bound);
	spin_unlock_bh(&r3g_lock);
	count(S_FLUSH);
}

static void r3g_wifi_off(const char *why)
{
	if (!READ_ONCE(wifi))
		return;
	WRITE_ONCE(wifi, false);
	pr_warn("r3g_hnat: Wi-Fi offload disabled, %s\n", why);
	mod_delayed_work(system_wq, &r3g_gc, 0);
}

/* NAPI context. Takes every frame of a Wi-Fi binding, and every frame whose
 * binding is gone: it is translated already and must not enter the stack.
 */
static bool r3g_wifi_rx(struct sk_buff *skb, const struct mtk_rx_dma_v2 *rxd)
{
	u32 slot = rxd->rxd4 & MTK_RXD4_FOE_ENTRY, off;
	const struct r3g_binding *b;

	rcu_read_lock();
	b = slot < DEF_ETRY_NUM ? rcu_dereference(binds[slot]) : NULL;
	if (b && !b->ap) {
		rcu_read_unlock();
		return false;
	}
	if (!b) {
		count(S_WIFI_LATE);
		goto drop;
	}
	if (!wifi_first.rxd4 && skb_headlen(skb) >= sizeof(wifi_first.head)) {
		memcpy(wifi_first.head, skb->data, sizeof(wifi_first.head));
		wifi_first.rxd2 = rxd->rxd2;
		wifi_first.rxd3 = rxd->rxd3;
		wifi_first.rxd4 = rxd->rxd4;
	}
	off = r3g_wifi_match(skb->data, skb_headlen(skb), &b->flow);
	if (!off) {
		/* A slot can be rebound with old frames still in the ring. Only
		 * a layout that never worked says the hardware disagrees.
		 */
		count(S_WIFI_BAD);
		if (!atomic_read(&stat[S_WIFI_TX]) && atomic_read(&stat[S_WIFI_BAD]) >= 8)
			r3g_wifi_off("unexpected frame layout");
		goto drop;
	}
	if (off == ETH_HLEN + VLAN_HLEN) {
		memmove(skb->data + VLAN_HLEN, skb->data, 2 * ETH_ALEN);
		__skb_pull(skb, VLAN_HLEN);
	}
	skb_reset_mac_header(skb);
	skb_set_network_header(skb, ETH_HLEN);
	skb->protocol = htons(b->flow.v6 ? ETH_P_IPV6 : ETH_P_IP);
	skb->ip_summed = CHECKSUM_NONE;
	skb->dev = b->ap;
	count(S_WIFI_TX);
	dev_queue_xmit(skb);
	rcu_read_unlock();
	return true;
drop:
	rcu_read_unlock();
	dev_kfree_skb_any(skb);
	return true;
}

static void r3g_gc_work(struct work_struct *work)
{
	static int silent;
	struct r3g_flow back;
	bool hit = false;
	u32 slot = 0;

	/* Validate in short sections; a slot marked stale cannot be rebound
	 * because it stays in the bound map until r3g_drop().
	 */
	while (slot < DEF_ETRY_NUM) {
		u32 end = min_t(u32, slot + 256, DEF_ETRY_NUM);

		rcu_read_lock();
		spin_lock_bh(&r3g_lock);
		for_each_set_bit_from(slot, bound, end) {
			struct r3g_binding *b = binds[slot];

			if (r3g_same_tuple(&ppe.table[slot], &b->flow, BIND) &&
			    b->stamp != FIELD_GET(GENMASK(14, 0),
						  READ_ONCE(ppe.table[slot].info_blk1)))
				WRITE_ONCE(b->hit, true);
			hit |= b->ap && b->hit;
			if (!r3g_same_tuple(&ppe.table[slot], &b->flow, BIND)) {
				/* Aged out or closed by the hardware. DRAM alone does
				 * not prove the cached copy is gone: erase it too.
				 */
				__set_bit(slot, stale);
				count(S_AGED);
			} else if (!r3g_still_valid(b)) {
				__set_bit(slot, stale);
			} else if (b->up && !b->hit && READ_ONCE(b->probes) >= 30) {
				__set_bit(slot, stale);
				count(S_UP_MISS);
				if (!atomic_read(&stat[S_UP_TX]) &&
				    atomic_read(&stat[S_UP_MISS]) >= 4) {
					WRITE_ONCE(wifi_up, false);
					pr_warn("r3g_hnat: Wi-Fi upload offload disabled, the PPE never hit\n");
				}
			} else if (nf_ct_expires(b->ct) < b->timeout) {
				WRITE_ONCE(b->ct->timeout, nfct_time_stamp + b->timeout);
			}
			/* One upload attempt per flow and second. */
			if (b->ap && READ_ONCE(wifi_up)) {
				r3g_reverse(&back, &b->flow);
				set_bit(r3g_hash(&back, ppe.count), want);
			}
		}
		spin_unlock_bh(&r3g_lock);
		rcu_read_unlock();
		slot = end;
	}
	/* The PPE stamps hits, yet no frame ever came back: do not black-hole. */
	if (hit && !atomic_read(&stat[S_WIFI_TX]) && ++silent >= 3)
		r3g_wifi_off("the PPE returns no frames");
	spin_lock_bh(&r3g_lock);
	bitmap_and(stale, stale, bound, DEF_ETRY_NUM);
	bitmap_or(stale, stale, zombie, DEF_ETRY_NUM);
	r3g_drop(stale);
	bitmap_zero(stale, DEF_ETRY_NUM);
	spin_unlock_bh(&r3g_lock);
	schedule_delayed_work(&r3g_gc, HZ);
}

static void r3g_addr(u32 *out, const struct in6_addr *in)
{
	int i;

	for (i = 0; i < 4; i++)
		out[i] = ntohl(in->s6_addr32[i]);
}

/* IPv6 is routed only: any translation, prefix or port, stays in software. */
static bool r3g_parse6(const struct sk_buff *skb, const struct nf_conn *ct,
		       enum ip_conntrack_info info, struct r3g_flow *f)
{
	enum ip_conntrack_dir dir = CTINFO2DIR(info);
	const struct nf_conntrack_tuple *in = &ct->tuplehash[dir].tuple;
	const struct nf_conntrack_tuple *out = &ct->tuplehash[!dir].tuple;
	int off = skb_network_offset(skb);
	const struct ipv6hdr *ip;
	struct ipv6hdr iph;
	const struct tcphdr *th;
	struct tcphdr tcph;
	const __be16 *ports;
	__be16 _ports[2];

	ip = skb_header_pointer(skb, off, sizeof(iph), &iph);
	if (!ip || ip->version != 6 || ip->hop_limit <= 1 || nf_ct_l3num(ct) != AF_INET6 ||
	    (READ_ONCE(ct->status) & IPS_NAT_MASK) || ip->nexthdr != nf_ct_protonum(ct) ||
	    !(ipv6_addr_type(&ip->saddr) & IPV6_ADDR_UNICAST) ||
	    !(ipv6_addr_type(&ip->daddr) & IPV6_ADDR_UNICAST) ||
	    ((ipv6_addr_type(&ip->saddr) | ipv6_addr_type(&ip->daddr)) & IPV6_ADDR_LINKLOCAL))
		return false;
	if (ip->nexthdr == IPPROTO_TCP) {
		th = skb_header_pointer(skb, off + sizeof(iph), sizeof(tcph), &tcph);
		if (!th || th->syn || th->fin || th->rst)
			return false;
	} else if (ip->nexthdr != IPPROTO_UDP) {
		return false;
	}
	ports = skb_header_pointer(skb, off + sizeof(iph), sizeof(_ports), _ports);
	if (!ports ||
	    !ipv6_addr_equal(&ip->saddr, &in->src.u3.in6) || !ipv6_addr_equal(&ip->saddr, &out->dst.u3.in6) ||
	    !ipv6_addr_equal(&ip->daddr, &in->dst.u3.in6) || !ipv6_addr_equal(&ip->daddr, &out->src.u3.in6) ||
	    ports[0] != in->src.u.all || ports[0] != out->dst.u.all ||
	    ports[1] != in->dst.u.all || ports[1] != out->src.u.all)
		return false;
	f->v6 = 1;
	r3g_addr(f->s6, &ip->saddr);
	r3g_addr(f->d6, &ip->daddr);
	f->sport = f->new_sport = ntohs(ports[0]);
	f->dport = f->new_dport = ntohs(ports[1]);
	f->udp = ip->nexthdr == IPPROTO_UDP;
	f->dscp = ipv6_get_dsfield(ip);
	return true;
}

static bool r3g_parse(const struct sk_buff *skb, const struct nf_conn *ct,
		      enum ip_conntrack_info info, struct r3g_flow *f)
{
	enum ip_conntrack_dir dir = CTINFO2DIR(info);
	const struct nf_conntrack_tuple *in = &ct->tuplehash[dir].tuple;
	const struct nf_conntrack_tuple *out = &ct->tuplehash[!dir].tuple;
	int off = skb_network_offset(skb);
	const struct iphdr *ip;
	struct iphdr iph;
	const struct tcphdr *th;
	struct tcphdr tcph;
	const __be16 *ports;
	__be16 _ports[2];

	ip = skb_header_pointer(skb, off, sizeof(iph), &iph);
	if (!ip || ip->version != 4 || ip->ihl != 5 || ip->ttl <= 1 ||
	    ip_is_fragment(ip) || ip->protocol != nf_ct_protonum(ct) ||
	    ipv4_is_multicast(ip->daddr) || ipv4_is_lbcast(ip->daddr))
		return false;
	if (ip->protocol == IPPROTO_TCP) {
		th = skb_header_pointer(skb, off + sizeof(iph), sizeof(tcph), &tcph);
		if (!th || th->syn || th->fin || th->rst)
			return false;
	} else if (ip->protocol != IPPROTO_UDP) {
		return false;
	}
	ports = skb_header_pointer(skb, off + sizeof(iph), sizeof(_ports), _ports);
	if (!ports)
		return false;
	/* The header must already be exactly what conntrack translates to. */
	if (ip->saddr != out->dst.u3.ip || ip->daddr != out->src.u3.ip ||
	    ports[0] != out->dst.u.all || ports[1] != out->src.u.all)
		return false;
	f->sip = ntohl(in->src.u3.ip);
	f->dip = ntohl(in->dst.u3.ip);
	f->sport = ntohs(in->src.u.all);
	f->dport = ntohs(in->dst.u.all);
	f->new_sip = ntohl(ip->saddr);
	f->new_dip = ntohl(ip->daddr);
	f->new_sport = ntohs(ports[0]);
	f->new_dport = ntohs(ports[1]);
	f->udp = ip->protocol == IPPROTO_UDP;
	f->dscp = ip->tos;
	return true;
}

static int r3g_commit(u32 slot, struct r3g_binding *b)
{
	struct foe_entry *foe = &ppe.table[slot], e;

	b->stamp = foe_timestamp(hnat_priv, false) & GENMASK(14, 0);
	r3g_fill(&e, &b->flow, b->stamp);
	if (b->up)
		return r3g_place(&ppe, slot, &e);
	memcpy(&foe->data, &e.data, sizeof(e.data));
	/* The engine may read the slot as soon as the state turns BIND. */
	wmb();
	WRITE_ONCE(foe->info_blk1, e.info_blk1);
	dma_wmb();
	r3g_pulse();
	return 0;
}

/* May this flow be written to the slot? The PPE learned wired ingress itself. */
static bool r3g_slot_ok(u32 slot, const struct r3g_binding *b)
{
	struct foe_entry e;

	if (!v1_usable(slot, ppe.count) || binds[slot] || test_bit(slot, zombie))
		return false;
	if (!b->up)
		return r3g_same_tuple(&ppe.table[slot], &b->flow, UNBIND);
	e.info_blk1 = READ_ONCE(ppe.table[slot].info_blk1);
	return !e.bfib1.sta && (e.bfib1.state == INVALID || e.bfib1.state == UNBIND);
}

/* The five-tuple of a plain TCP or UDP packet, and the TCP payload length. */
static bool r3g_key(struct sk_buff *skb, bool v6, struct r3g_flow *f,
		    const struct tcphdr **thp, int *len)
{
	int hl = v6 ? sizeof(struct ipv6hdr) : sizeof(struct iphdr);
	const struct iphdr *ip = ip_hdr(skb);
	const struct tcphdr *th;
	const __be16 *ports;
	int proto;

	if (v6 ? ipv6_hdr(skb)->hop_limit <= 1 :
		 ip->ihl != 5 || ip->ttl <= 1 || ip_is_fragment(ip))
		return false;
	proto = v6 ? ipv6_hdr(skb)->nexthdr : ip->protocol;
	if ((proto != IPPROTO_TCP && proto != IPPROTO_UDP) ||
	    !pskb_may_pull(skb, hl + (proto == IPPROTO_TCP ? sizeof(*th) : sizeof(struct udphdr))))
		return false;
	memset(f, 0, sizeof(*f));
	f->v6 = v6;
	f->udp = proto == IPPROTO_UDP;
	if (v6) {
		r3g_addr(f->s6, &ipv6_hdr(skb)->saddr);
		r3g_addr(f->d6, &ipv6_hdr(skb)->daddr);
	} else {
		f->sip = ntohl(ip_hdr(skb)->saddr);
		f->dip = ntohl(ip_hdr(skb)->daddr);
	}
	ports = (const __be16 *)(skb_network_header(skb) + hl);
	f->sport = ntohs(ports[0]);
	f->dport = ntohs(ports[1]);
	*thp = NULL;
	if (f->udp)
		return true;
	*thp = th = (const struct tcphdr *)ports;
	*len = (int)skb->len - hl - th->doff * 4;
	return !th->syn && !th->fin && !th->rst && th->doff >= 5 && *len >= 0;
}

static void r3g_try_bind(struct sk_buff *skb, const struct nf_hook_state *state,
			 const struct r3g_rx_snapshot *rx)
{
	const struct net_device *mac = hnat_priv->eth->netdev[0];
	u32 slot = rx->rxd4 & MTK_RXD4_FOE_ENTRY;
	struct net_device *ap;
	struct dst_entry *dst = skb_dst(skb);
	enum ip_conntrack_info info;
	struct r3g_binding *b;
	struct neighbour *n = NULL;
	struct nf_conn *ct;
	struct rtable *rt;
	__be32 nexthop;
	bool v6 = state->pf == NFPROTO_IPV6;

	if (!mac || rx->conduit != mac->ifindex || !v1_usable(slot, ppe.count) ||
	    FIELD_GET(MTK_RXD4_PPE_CPU_REASON, rx->rxd4) != HIT_UNBIND_RATE_REACH ||
	    skb->protocol != htons(v6 ? ETH_P_IPV6 : ETH_P_IP) || skb->mark || skb->encapsulation ||
	    skb_vlan_tag_present(skb) || skb_sec_path(skb) || r3g_from_br_nf(skb) ||
	    /* ip6_forward() leaves no mark. Own packets have a socket. */
	    (v6 ? !!skb->sk :
		  (IPCB(skb)->flags & (IPSKB_FORWARDED | IPSKB_DOREDIRECT)) != IPSKB_FORWARDED) ||
	    /* GRO aggregates plain segments: the first header is still exact. */
	    (skb_is_gso(skb) && (skb_shinfo(skb)->gso_type &
				 ~(SKB_GSO_TCPV4 | SKB_GSO_TCPV6 | SKB_GSO_UDP_L4 | SKB_GSO_TCP_ECN |
				   SKB_GSO_TCP_FIXEDID | SKB_GSO_DODGY)))) {
		count(S_PACKET);
		return;
	}
	ct = nf_ct_get(skb, &info);
	if (!ct || (info != IP_CT_ESTABLISHED && info != IP_CT_ESTABLISHED_REPLY) ||
	    !r3g_ct_ok(ct) || nf_ct_zone(ct)->id != NF_CT_DEFAULT_ZONE_ID ||
	    nf_ct_ext_exist(ct, NF_CT_EXT_HELPER)) {
		count(S_CT);
		return;
	}
	if (!state->in || !state->out || !dst || dst->dev != state->out ||
	    dst_xfrm(dst) || dst->lwtstate ||
	    dst_mtu(dst) < (dst->dev->type == ARPHRD_PPP ? R3G_PPP_MTU : state->in->mtu)) {
		count(S_ROUTE);
		return;
	}
	rt = v6 ? NULL : dst_rtable(dst);
	if (v6 ? dst->error || (dst_rt6_info(dst)->rt6i_flags &
				(RTF_REJECT | RTF_LOCAL | RTF_ANYCAST)) :
		 rt->rt_type != RTN_UNICAST || rt->rt_gw_family == AF_INET6) {
		count(S_ROUTE);
		return;
	}
	b = kzalloc(sizeof(*b), GFP_ATOMIC);
	if (!b)
		return;
	if (!(v6 ? r3g_parse6(skb, ct, info, &b->flow) : r3g_parse(skb, ct, info, &b->flow))) {
		count(S_PACKET);
		goto free;
	}
	if (dst->dev->type == ARPHRD_PPP) {
		b->flow.port = r3g_pppoe(dst->dev, &b->flow);
	} else {
		if (v6) {
			n = dst_neigh_lookup(dst, &ipv6_hdr(skb)->daddr);
		} else {
			nexthop = rt_nexthop(rt, ip_hdr(skb)->daddr);
			n = neigh_lookup(&arp_tbl, &nexthop, dst->dev);
		}
		if (!n) {
			count(S_ROUTE);
			goto free;
		}
		neigh_ha_snapshot((char *)b->flow.dmac, n, dst->dev);
		ether_addr_copy(b->flow.smac, dst->dev->dev_addr);
		b->flow.port = r3g_egress_port(dst->dev, b->flow.dmac, &b->ap);
	}
	b->up = rx->ingress == R3G_WIFI;
	b->probed = jiffies - HZ;
	if (!is_valid_ether_addr(b->flow.dmac) ||
	    /* Behind the bridge only its FDB still knows the radio. */
	    !(b->up ? skb_mac_header_was_set(skb) &&
		      r3g_egress_port(state->in, eth_hdr(skb)->h_source, &ap) == R3G_WIFI :
		      r3g_ingress_ok(state->in, rx->ingress)) ||
	    !r3g_candidate(rx->epoch, atomic_read(&r3g_rx_epoch), rx->ingress, b->flow.port)) {
		count(S_PATH);
		goto put_neigh;
	}
	if (!dst_hold_safe(dst))
		goto put_neigh;
	nf_conntrack_get(&ct->ct_general);
	b->ct = ct;
	b->dst = dst;
	b->neigh = n;
	if (v6)
		b->cookie = rt6_get_cookie(dst_rt6_info(dst));
	b->timeout = nf_ct_expires(ct);

	if (!spin_trylock(&r3g_lock))
		goto put_all;
	if (b->up && !r3g_slot_ok(slot, b))
		slot++;	/* the other way */
	/* Repeat what a concurrent revocation could have changed. */
	if (ppe.hold || ppe.quarantined || active >= R3G_MAX_BIND ||
	    rx->epoch != atomic_read(&r3g_rx_epoch) || !r3g_still_valid(b) ||
	    !r3g_slot_ok(slot, b) || (b->up && r3g_commit(slot, b))) {
		spin_unlock(&r3g_lock);
		count(S_SLOT);
		goto put_all;
	}
	if (!b->flow.udp) {
		spin_lock(&ct->lock);
		ct->proto.tcp.seen[0].flags |= IP_CT_TCP_FLAG_BE_LIBERAL;
		ct->proto.tcp.seen[1].flags |= IP_CT_TCP_FLAG_BE_LIBERAL;
		spin_unlock(&ct->lock);
	}
	__assign_bit(slot, soft, b->ap || b->up);
	rcu_assign_pointer(binds[slot], b);
	__set_bit(slot, bound);
	active++;
	active_ap += !!b->ap;
	if (!b->up)	/* after publishing: its frames may come back at once */
		r3g_commit(slot, b);
	spin_unlock(&r3g_lock);
	count(S_BOUND);
	return;

put_all:
	nf_ct_put(ct);
	dst_release(dst);
put_neigh:
	if (n)
		neigh_release(n);
free:
	kfree(b);
}

static unsigned int r3g_postrouting(void *priv, struct sk_buff *skb,
				    const struct nf_hook_state *state)
{
	const struct r3g_rx_snapshot *rx = skb_ext_find(skb, SKB_EXT_R3G_RX);

	if (rx) {
		count(S_SEEN);
		local_bh_disable();
		r3g_try_bind(skb, state, rx);
		local_bh_enable();
	}
	return NF_ACCEPT;
}

/* Queue a frame on the conduit for the PPE. mtk_tx_set_dma_desc_v1() knows the
 * tag. If the PPE misses, the frame comes back from no known port and is dropped.
 */
static void r3g_to_ppe(struct sk_buff *skb, const struct r3g_binding *b, struct net_device *mac)
{
	skb_push(skb, ETH_HLEN);
	skb_ext_del(skb, SKB_EXT_R3G_RX);
	nf_reset_ct(skb);
	skb_dst_drop(skb);
	skb_clear_tstamp(skb);
	if (skb->ip_summed == CHECKSUM_COMPLETE)
		skb->ip_summed = CHECKSUM_NONE;
	skb->dev = mac;
	skb->priority = 0;
	skb_set_queue_mapping(skb, b->flow.port);
	__vlan_hwaccel_put_tag(skb, htons(ETH_P_8021Q), R3G_PPE_TCI);
	dev_queue_xmit(skb);
}

/* Before every other hook. Only a live binding, which the ruleset accepted and
 * any change of it removes, takes a packet out of the stack here.
 */
static unsigned int r3g_prerouting(void *priv, struct sk_buff *skb,
				   const struct nf_hook_state *state)
{
	struct net_device *mac = hnat_priv->eth->netdev[0];
	struct r3g_rx_snapshot *rx;
	const struct tcphdr *th;
	struct r3g_binding *b;
	struct r3g_flow key;
	struct sk_buff *copy;
	int i, mtu, len = 0;
	u32 slot, epoch;
	bool again;

	if (!READ_ONCE(active_ap) || !READ_ONCE(wifi_up) || READ_ONCE(ppe.quarantined) || !mac ||
	    !(mac->features & NETIF_F_HW_VLAN_CTAG_TX) || skb_vlan_tag_present(skb) ||
	    skb->pkt_type != PACKET_HOST || !skb_mac_header_was_set(skb) ||
	    skb_mac_offset(skb) != -ETH_HLEN || skb_ext_exist(skb, SKB_EXT_R3G_RX) ||
	    r3g_from_br_nf(skb))
		return NF_ACCEPT;
	if (!r3g_key(skb, state->pf == NFPROTO_IPV6, &key, &th, &len))
		return NF_ACCEPT;
	slot = r3g_hash(&key, ppe.count);
	/* Before the lookup and the ruleset, as for the hardware snapshot. */
	epoch = atomic_read(&r3g_rx_epoch);
	smp_rmb();
	for (i = 0; i < 2; i++) {
		b = rcu_dereference(binds[slot + i]);
		if (!b || !b->up || READ_ONCE(b->dead) || !r3g_same_key(&b->flow, &key))
			continue;
		/* The PPE would return an oversized frame from no known port. */
		mtu = dst_mtu(b->dst);
		if (skb_is_gso(skb) ? !skb_gso_validate_network_len(skb, mtu) : skb->len > mtu)
			return NF_ACCEPT;
		if (th) {
			if (!b->probes) {
				b->seq = ntohl(th->seq);
				b->ack = ~ntohl(th->ack_seq);
			}
			again = r3g_repeat(&b->seq, &b->ack, ntohl(th->seq),
					   ntohl(th->ack_seq), len);
			if (again && READ_ONCE(b->hit)) {
				count(S_UP_REPEAT);
				return NF_ACCEPT;
			}
		}
		if (READ_ONCE(b->hit)) {
			count(S_UP_TX);
			r3g_to_ppe(skb, b, mac);
			return NF_STOLEN;
		}
		/* skb_copy() refuses fraglist GSO. Wait for a plain packet, which
		 * must not count as a miss.
		 */
		if (skb_shinfo(skb)->gso_type & SKB_GSO_FRAGLIST)
			return NF_ACCEPT;
		if (time_after(jiffies, READ_ONCE(b->probed) + HZ / 10)) {
			WRITE_ONCE(b->probed, jiffies);
			WRITE_ONCE(b->probes, b->probes + 1);
			copy = skb_copy(skb, GFP_ATOMIC);
			if (copy) {
				count(S_UP_PROBE);
				r3g_to_ppe(copy, b, mac);
			}
		}
		return NF_ACCEPT;
	}
	if (!(epoch & 1) && test_bit(slot, want) && test_and_clear_bit(slot, want)) {
		rx = skb_ext_add(skb, SKB_EXT_R3G_RX);
		if (rx)
			*rx = (struct r3g_rx_snapshot) {
				.rxd4 = slot | FIELD_PREP(MTK_RXD4_PPE_CPU_REASON,
							  HIT_UNBIND_RATE_REACH),
				.epoch = epoch,
				.conduit = mac->ifindex,
				.ingress = R3G_WIFI,
			};
	}
	return NF_ACCEPT;
}

static const struct nf_hook_ops r3g_hooks[] = {
	{
		.hook = r3g_postrouting,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_POST_ROUTING,
		.priority = NF_IP_PRI_LAST,
	}, {
		.hook = r3g_prerouting,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_PRE_ROUTING,
		.priority = NF_IP_PRI_FIRST,
	}, {
		.hook = r3g_postrouting,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_POST_ROUTING,
		.priority = NF_IP6_PRI_LAST,
	}, {
		.hook = r3g_prerouting,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_PRE_ROUTING,
		.priority = NF_IP6_PRI_FIRST,
	},
};

static void r3g_set_hold(u32 bit, bool on)
{
	spin_lock_bh(&r3g_lock);
	if (on)
		ppe.hold |= bit;
	else
		ppe.hold &= ~bit;
	r3g_feed(&ppe, !on);
	spin_unlock_bh(&r3g_lock);
}

static int r3g_netdev_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	struct net_device *dev = netdev_notifier_info_to_dev(ptr);
	bool conduit = dev == hnat_priv->eth->netdev[0];

	if (!net_eq(dev_net(dev), &init_net))
		return NOTIFY_DONE;
	switch (event) {
	case NETDEV_UP:
		if (conduit)
			r3g_set_hold(R3G_HOLD_LINK, false);
		break;
	case NETDEV_GOING_DOWN:
		if (conduit)
			r3g_set_hold(R3G_HOLD_LINK, true);
		fallthrough;
	case NETDEV_UNREGISTER:
	case NETDEV_CHANGEUPPER:
	case NETDEV_CHANGEADDR:
	case NETDEV_CHANGEMTU:
		r3g_revoke_all();
		break;
	case NETDEV_CHANGE:
		if (!netif_carrier_ok(dev))
			r3g_revoke_all();
		break;
	}
	return NOTIFY_DONE;
}

static int r3g_ruleset_event(struct notifier_block *nb, unsigned long event, void *net)
{
	if (net == &init_net)
		r3g_revoke_all();
	return NOTIFY_DONE;
}

static int r3g_neigh_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	if (event == NETEVENT_NEIGH_UPDATE && READ_ONCE(active))
		mod_delayed_work(system_wq, &r3g_gc, 0);
	return NOTIFY_DONE;
}

static struct notifier_block r3g_netdev_nb = { .notifier_call = r3g_netdev_event };
static struct notifier_block r3g_ruleset_nb = { .notifier_call = r3g_ruleset_event };
static struct notifier_block r3g_neigh_nb = { .notifier_call = r3g_neigh_event };

static int status_show(struct seq_file *m, void *v)
{
	int i;

	seq_printf(m, "owner vendor\nactive %u\nhold %u\nquarantined %d\nepoch %u\n",
		   READ_ONCE(active), ppe.hold, ppe.quarantined, atomic_read(&r3g_rx_epoch));
	seq_printf(m, "gdm1 %08x\nglo_cfg %08x\nflow_cfg %08x\ntb_cfg %08x\ncah_ctrl %08x\n",
		   r3g_rd(R3G_GDM1), r3g_rd(R3G_PPE + PPE_GLO_CFG),
		   r3g_rd(R3G_PPE + PPE_FLOW_CFG), r3g_rd(R3G_PPE + PPE_TB_CFG),
		   r3g_rd(R3G_PPE + PPE_CAH_CTRL));
	seq_printf(m, "mtu_drop %08x\nmtu_0_1 %08x\nmtu_2_3 %08x\n",
		   r3g_rd(R3G_PPE + PPE_MTU_DRP), r3g_rd(R3G_PPE + PPE_MTU_VLYR_0),
		   r3g_rd(R3G_PPE + PPE_MTU_VLYR_1));
	for (i = 0; i < S_MAX; i++)
		seq_printf(m, "%s %d\n", stat_name[i], atomic_read(&stat[i]));
	seq_printf(m, "wifi %d\nwifi_up %d\n", READ_ONCE(wifi), READ_ONCE(wifi_up));
	if (wifi_first.rxd4)
		seq_printf(m, "wifi_first %08x %08x %08x %*phN\n", wifi_first.rxd2,
			   wifi_first.rxd3, wifi_first.rxd4,
			   (int)sizeof(wifi_first.head), wifi_first.head);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(status);

static int bindings_show(struct seq_file *m, void *v)
{
	u32 slot;

	spin_lock_bh(&r3g_lock);
	for_each_set_bit(slot, bound, DEF_ETRY_NUM) {
		const struct r3g_flow *f = &binds[slot]->flow;
		__be32 a[4] = { htonl(f->sip), htonl(f->dip), htonl(f->new_sip), htonl(f->new_dip) };

		__be32 s[4], d[4];
		int i;

		for (i = 0; i < 4; i++) {
			s[i] = htonl(f->s6[i]);
			d[i] = htonl(f->d6[i]);
		}
		seq_printf(m, "%u %s ", slot, f->udp ? "udp" : "tcp");
		if (f->v6)
			seq_printf(m, "%pI6c:%u>%pI6c:%u nat %pI6c:%u>%pI6c:%u", s, f->sport,
				   d, f->dport, s, f->sport, d, f->dport);
		else
			seq_printf(m, "%pI4:%u>%pI4:%u nat %pI4:%u>%pI4:%u", &a[0], f->sport,
				   &a[1], f->dport, &a[2], f->new_sport, &a[3], f->new_dport);
		seq_printf(m, " port %u sid %u ib1 %08x%s%s%s\n", f->port, f->sid,
			   READ_ONCE(ppe.table[slot].info_blk1),
			   binds[slot]->ap ? " " : "", binds[slot]->ap ? binds[slot]->ap->name : "",
			   !binds[slot]->up ? "" : binds[slot]->hit ? " from-wifi" : " from-wifi-probing");
	}
	spin_unlock_bh(&r3g_lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bindings);

bool r3g_is_quarantined(void)
{
	return READ_ONCE(ppe.quarantined);
}

void r3g_quarantine(void)
{
	spin_lock_bh(&r3g_lock);
	ppe.quarantined = 1;
	r3g_feed(&ppe, 0);
	spin_unlock_bh(&r3g_lock);
}

/* Called before the Ethernet driver touches the FE, and after it restarted
 * DMA. mtk_open() leaves GMAC1 on PDMA, so the feed is only restored here.
 */
void r3g_reset_begin(void)
{
	r3g_set_hold(R3G_HOLD_RESET, true);
	r3g_revoke_all();
}

void r3g_reset_end(void)
{
	r3g_set_hold(R3G_HOLD_RESET, false);
}

int r3g_bind_start(void)
{
	int err;

	/* A previous unload that could not confirm the drain is final. */
	if (ppe.quarantined)
		return -EIO;
	ppe.table = hnat_priv->foe_table_cpu[0];
	ppe.count = hnat_priv->foe_etry_num;
	ppe.soft = soft;
	ppe.hold = R3G_HOLD_INIT | R3G_HOLD_LINK;
	INIT_DELAYED_WORK(&r3g_gc, r3g_gc_work);

	/* Replays NETDEV_UP when the conduit is already running. */
	err = register_netdevice_notifier(&r3g_netdev_nb);
	if (err)
		return err;
	err = blocking_notifier_chain_register(&r3g_ruleset_chain, &r3g_ruleset_nb);
	if (err)
		goto netdev;
	err = register_netevent_notifier(&r3g_neigh_nb);
	if (err)
		goto ruleset;
	err = nf_register_net_hooks(&init_net, r3g_hooks, ARRAY_SIZE(r3g_hooks));
	if (err)
		goto neigh;
	r3g_dir = debugfs_create_dir("r3g_hnat", NULL);
	debugfs_create_file("status", 0400, r3g_dir, NULL, &status_fops);
	debugfs_create_file("bindings", 0400, r3g_dir, NULL, &bindings_fops);
	rcu_assign_pointer(r3g_bound_rx, r3g_wifi_rx);
	atomic_inc(&r3g_rx_users);
	schedule_delayed_work(&r3g_gc, HZ);
	r3g_set_hold(R3G_HOLD_INIT, false);
	return 0;

neigh:
	unregister_netevent_notifier(&r3g_neigh_nb);
ruleset:
	blocking_notifier_chain_unregister(&r3g_ruleset_chain, &r3g_ruleset_nb);
netdev:
	unregister_netdevice_notifier(&r3g_netdev_nb);
	cancel_delayed_work_sync(&r3g_gc);
	return err;
}

void r3g_bind_stop(void)
{
	r3g_set_hold(R3G_HOLD_INIT, true);
	atomic_dec(&r3g_rx_users);
	debugfs_remove_recursive(r3g_dir);
	nf_unregister_net_hooks(&init_net, r3g_hooks, ARRAY_SIZE(r3g_hooks));
	unregister_netevent_notifier(&r3g_neigh_nb);
	blocking_notifier_chain_unregister(&r3g_ruleset_chain, &r3g_ruleset_nb);
	unregister_netdevice_notifier(&r3g_netdev_nb);
	RCU_INIT_POINTER(r3g_bound_rx, NULL);
	synchronize_net();
	cancel_delayed_work_sync(&r3g_gc);
	r3g_revoke_all();
}
