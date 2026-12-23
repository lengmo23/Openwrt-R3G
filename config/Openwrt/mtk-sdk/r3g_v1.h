/* SPDX-License-Identifier: GPL-2.0-only */
/* MT7621 V1.1 IPv4 entry encoding and the erase barrier.
 * v1_test.c compiles this same file against a simulated PPE, so nothing here
 * may depend on the kernel beyond the r3g_rd/r3g_wr/r3g_wait accessors.
 */
#include "rx_policy.h"

struct r3g_flow {
	u32 sip, dip, new_sip, new_dip;		/* host order, as the PPE stores them */
	u16 sport, dport, new_sport, new_dport;
	u8 smac[6], dmac[6];
	u8 port, udp, dscp;
	u16 sid;	/* PPPoE session of the egress, or 0 */
};

enum r3g_hold { R3G_HOLD_INIT = 1, R3G_HOLD_LINK = 2, R3G_HOLD_RESET = 4,
		R3G_HOLD_SOFT = 8 /* a soft slot survived, wired input stays off */ };

struct r3g_ppe {
	struct foe_entry *table;
	u32 count;
	u32 hold;	/* any bit set: GMAC1 must not feed the PPE */
	int quarantined;	/* one way until a board reset */
	const unsigned long *soft;	/* the CPU checks every frame of these slots */
};

/* Superset of the slots both the native driver and the SDK reserve. */
static int v1_usable(u32 i, u32 count)
{
	if (i >= count || i == 0x3fff)
		return 0;
	switch (i & 127) {
	case 12: case 25: case 38: case 51:
	case 76: case 89: case 102: case 115:
		return 0;
	default:
		return 1;
	}
}

/* First of the two ways the PPE searches for an IPv4 five-tuple (hash mode 1).
 * Same as native mtk_ppe_hash_entry(), and v1_test.c has slots read on an R3G.
 */
static u32 r3g_hash(u32 sip, u32 dip, u16 sport, u16 dport, u32 count)
{
	u32 ports = (u32)sport << 16 | dport;
	u32 h = (ports & dip) | (~ports & sip);

	h = h >> 24 | h << 8;
	h ^= ports ^ dip ^ sip;
	h ^= h >> 16;
	return h << 1 & (count - 1);
}

static void r3g_fill(struct foe_entry *e, const struct r3g_flow *f, u32 stamp)
{
	struct hnat_ipv4_hnapt *h = &e->ipv4_hnapt;

	memset(e, 0, sizeof(*e));
	h->sip = f->sip;
	h->dip = f->dip;
	h->sport = f->sport;
	h->dport = f->dport;
	h->new_sip = f->new_sip;
	h->new_dip = f->new_dip;
	h->new_sport = f->new_sport;
	h->new_dport = f->new_dport;
	h->iblk2.port_mg = 0x3f;
	h->iblk2.port_ag = 0x3f;
	h->iblk2.dscp = f->dscp;
	if (f->port == R3G_WIFI) {
		/* To the CPU, which hands the translated frame to the AP. Tagged
		 * as in the SDK for one GMAC without WDMA; RX DMA untags it.
		 */
		h->iblk2.dp = NR_PDMA_PORT;
		h->sp_tag = 0x0800;
		h->vlan1 = 2;
		e->bfib1.vpm = 1;
	} else {
		h->iblk2.dp = NR_GMAC1_PORT;
		h->sp_tag = 1U << f->port;	/* MTK special tag, egress port bitmap */
	}
	h->dmac_hi = (u32)f->dmac[0] << 24 | f->dmac[1] << 16 | f->dmac[2] << 8 | f->dmac[3];
	h->dmac_lo = f->dmac[4] << 8 | f->dmac[5];
	h->smac_hi = (u32)f->smac[0] << 24 | f->smac[1] << 16 | f->smac[2] << 8 | f->smac[3];
	h->smac_lo = f->smac[4] << 8 | f->smac[5];
	h->pppoe_id = f->sid;
	e->bfib1.psn = !!f->sid;
	e->bfib1.time_stamp = stamp & 0x7fff;
	e->bfib1.vlan_layer = 1;
	e->bfib1.cah = 1;
	e->bfib1.ttl = 1;
	e->bfib1.pkt_type = IPV4_HNAPT;
	e->bfib1.udp = f->udp;
	e->bfib1.state = BIND;
}

static u32 r3g_be(const u8 *p, int n)
{
	u32 v = 0;

	while (n--)
		v = v << 8 | *p++;
	return v;
}

/* Is this frame from the PPE exactly what the binding translates to? Returns
 * the IPv4 header offset, 18 if a VLAN tag is still in line, or 0.
 */
static u32 r3g_wifi_match(const u8 *p, u32 len, const struct r3g_flow *f)
{
	u32 off = len >= 14 && r3g_be(p + 12, 2) == 0x0800 ? 14 : 18;
	const u8 *ip = p + off;

	if (len < off + 28 || r3g_be(ip - 2, 2) != 0x0800 || memcmp(p, f->dmac, 6) ||
	    ip[0] != 0x45 || (r3g_be(ip + 6, 2) & 0x3fff) || ip[9] != (f->udp ? 17 : 6) ||
	    r3g_be(ip + 12, 4) != f->new_sip || r3g_be(ip + 16, 4) != f->new_dip ||
	    r3g_be(ip + 20, 2) != f->new_sport || r3g_be(ip + 22, 2) != f->new_dport)
		return 0;
	return off;
}

/* The hardware parsed the original tuple. Never trust the index alone. */
static int r3g_same_tuple(const struct foe_entry *foe, const struct r3g_flow *f, u32 state)
{
	struct foe_entry e;

	e.info_blk1 = READ_ONCE(foe->info_blk1);
	return e.bfib1.state == state && e.bfib1.pkt_type == IPV4_HNAPT &&
	       !e.bfib1.sta && e.bfib1.udp == f->udp &&
	       foe->ipv4_hnapt.sip == f->sip && foe->ipv4_hnapt.dip == f->dip &&
	       foe->ipv4_hnapt.sport == f->sport && foe->ipv4_hnapt.dport == f->dport;
}

/* Only ever swap PDMA and PPE. The Ethernet driver parks the GMAC on DROP
 * while it is stopped, and that must survive.
 */
static void r3g_feed(const struct r3g_ppe *p, int on)
{
	u32 v = r3g_rd(R3G_GDM1);

	on = on && !p->hold && !p->quarantined;
	if ((v & GDM_ALL_FRC_MASK) == (on ? BITS_GDM_ALL_FRC_P_CPU_PDMA : BITS_GDM_ALL_FRC_P_PPE))
		r3g_wr(R3G_GDM1, (v & ~GDM_ALL_FRC_MASK) |
			(on ? BITS_GDM_ALL_FRC_P_PPE : BITS_GDM_ALL_FRC_P_CPU_PDMA));
}

/* Cache invalidate as in the LEDE MT7621 driver and mtk_ppe_cache_clear().
 * There is no completion status on V1, so r3g_erase() only relies on it with
 * the input stopped and the engine idle. The later SDK sequence reads 0x190
 * and locks a cache line; neither MT7621 driver does that.
 */
static void r3g_pulse(void)
{
	u32 v = r3g_rd(R3G_PPE + PPE_CAH_CTRL);

	r3g_wr(R3G_PPE + PPE_CAH_CTRL, v | CAH_X_MODE);
	r3g_wr(R3G_PPE + PPE_CAH_CTRL, v & ~CAH_X_MODE);
}

static int r3g_idle(void)
{
	int i;

	for (i = 0; i < 1000; i++) {
		if (!(r3g_rd(R3G_PPE + PPE_GLO_CFG) & (1U << 31)))
			return 0;
		r3g_wait();
	}
	return -ETIMEDOUT;
}

/* Has this TCP segment been sent before? Then the software path takes it, so a
 * PPE that loses frames slows a connection down but cannot stall it.
 */
static bool r3g_repeat(u32 *next, u32 *acked, u32 seq, u32 ack, u32 len)
{
	bool again = len ? (int)(seq - *next) < 0 : ack == *acked;

	if (!again) {
		*next = seq + len;
		*acked = ack;
	}
	return again;
}

/* Write an entry the hardware did not learn itself. Input is off and the engine
 * idle meanwhile, so it cannot be learning another flow into the same slot.
 */
static int r3g_place(struct r3g_ppe *p, u32 slot, const struct foe_entry *e)
{
	struct foe_entry *foe = &p->table[slot];
	int err;

	r3g_feed(p, 0);
	err = r3g_idle();
	if (!err) {
		memcpy((u32 *)foe + 1, (const u32 *)e + 1, sizeof(*e) - sizeof(u32));
		wmb();
		WRITE_ONCE(foe->info_blk1, e->info_blk1);
		wmb();
		r3g_pulse();
	}
	r3g_feed(p, 1);
	return err;
}

/* Returns 0 once no victim can forward. Any doubt leaves GMAC1 on PDMA for
 * good: all traffic then takes the software path and its firewall.
 * Frames the CPU queued earlier can still refresh a soft slot meanwhile. The CPU
 * sends no more, and wired input stays off until the caller erased it again.
 */
static int r3g_erase(struct r3g_ppe *p, const unsigned long *victims)
{
	struct foe_entry e;
	u32 i, tb;

	if (p->quarantined)
		return -ETIMEDOUT;
	r3g_feed(p, 0);
	tb = r3g_rd(R3G_PPE + PPE_TB_CFG);
	r3g_wr(R3G_PPE + PPE_TB_CFG, tb & ~SCAN_MODE);
	if (r3g_idle())
		goto quarantine;
	for (i = 0; i < p->count; i++) {
		if (!test_bit(i, victims))
			continue;
		e.info_blk1 = READ_ONCE(p->table[i].info_blk1);
		e.bfib1.state = INVALID;
		WRITE_ONCE(p->table[i].info_blk1, e.info_blk1);
	}
	wmb();
	r3g_pulse();
	if (r3g_idle())
		goto quarantine;
	for (i = 0; i < p->count; i++) {
		if (!test_bit(i, victims))
			continue;
		e.info_blk1 = READ_ONCE(p->table[i].info_blk1);
		if (e.bfib1.state != BIND)
			continue;
		if (!p->soft || !test_bit(i, p->soft))
			goto quarantine;
		p->hold |= R3G_HOLD_SOFT;
	}
	r3g_wr(R3G_PPE + PPE_TB_CFG, tb);
	r3g_feed(p, 1);
	return 0;
quarantine:
	p->quarantined = 1;
	return -ETIMEDOUT;
}
