// SPDX-License-Identifier: GPL-2.0-only
/* Host tests of the exact code in r3g_v1.h. gen.h holds the pinned SDK entry
 * layout and register masks, native.h the 6.12 native V1 entry encoder. The
 * PPE below is a model with injectable faults. It says nothing about real
 * MT7621 timing.
 */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
#define BIT(n) (1U << (n))
#define GENMASK(h, l) (((~0U) << (l)) & (~0U >> (31 - (h))))
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, v) (*(volatile __typeof__(x) *)&(x) = (v))
#define wmb() __sync_synchronize()
#define __packed __attribute__((packed))
#define __aligned(n) __attribute__((aligned(n)))
#define ETH_ALEN 6
#include "gen.h"

/* Just enough kernel for the unmodified native encoder. */
typedef u32 __be32;
typedef u16 __be16;
#define ETH_P_IP 0x0800
#define ETH_P_IPV6 0x86dd
#define ETH_P_PPP_SES 0x8864
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define fallthrough __attribute__((fallthrough))
#define FIELD_PREP(m, v) (((u32)(v) << __builtin_ctz(m)) & (m))
#define FIELD_GET(m, v) (((v) & (m)) >> __builtin_ctz(m))
#define WARN_ON_ONCE(x) assert(!(x))
#define be32_to_cpu __builtin_bswap32
#define be16_to_cpu __builtin_bswap16
#define ether_addr_copy(d, s) memcpy(d, s, 6)
#define is_multicast_ether_addr(a) ((a)[0] & 1)
struct mtk_soc_data { int offload_version; };
struct mtk_eth { const struct mtk_soc_data *soc; };
#define mtk_is_netsys_v2_or_greater(eth) ((void)(eth), 0)
static u32 get_unaligned_be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static u16 get_unaligned_be16(const u8 *p) { return p[0] << 8 | p[1]; }
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "native.h"
#pragma GCC diagnostic pop

#define N 1024
#define R3G_GDM1 GDMA1_FWD_CFG
#define R3G_PPE 0xe00
static struct foe_entry dram[N], cache[N];
static u8 cached[N];
static u32 regs[0x2000 / 4], pulses, waits;
static int busy_from, stuck, busy_after_pulse, no_pulse, writeback = -1;

static int test_bit(u32 n, const unsigned long *m)
{
	return m[n / (8 * sizeof(*m))] >> (n % (8 * sizeof(*m))) & 1;
}
static void set(u32 n, unsigned long *m)
{
	m[n / (8 * sizeof(*m))] |= 1UL << (n % (8 * sizeof(*m)));
}
static u32 r3g_rd(u32 r)
{
	u32 v = regs[r / 4];

	if (r == R3G_PPE + PPE_GLO_CFG && (stuck || busy_from > 0)) {
		busy_from--;
		v |= 1U << 31;
	}
	return v;
}
static void r3g_wr(u32 r, u32 v)
{
	if (r == R3G_PPE + PPE_CAH_CTRL && (v & CAH_X_MODE)) {
		/* Input must be off and the scanner stopped whenever we rely on it. */
		assert((regs[R3G_GDM1 / 4] & 0xffff) != BITS_GDM_ALL_FRC_P_PPE);
		pulses++;
		busy_from = busy_after_pulse;
		if (writeback >= 0)
			dram[writeback] = cache[writeback];
		if (!no_pulse)
			memset(cached, 0, sizeof(cached));
	}
	regs[r / 4] = v;
}
static void r3g_wait(void) { waits++; }
#include "r3g_v1.h"

/* Would a packet for this slot be forwarded in hardware right now? */
static int forwards(u32 i)
{
	const struct foe_entry *e = cached[i] ? &cache[i] : &dram[i];

	return (regs[R3G_GDM1 / 4] & 0xffff) == BITS_GDM_ALL_FRC_P_PPE &&
	       e->bfib1.state == BIND;
}

static const struct r3g_flow flow = {
	.sip = 0xc0a80123, .dip = 0x08080404, .new_sip = 0x64400102, .new_dip = 0x08080404,
	.sport = 51234, .dport = 443, .new_sport = 40001, .new_dport = 443,
	.smac = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 },
	.dmac = { 0x06, 0xaa, 0xbb, 0xcc, 0xdd, 0xee }, .port = 1, .udp = 0, .dscp = 0 };

static struct r3g_ppe fresh(void)
{
	struct r3g_ppe p = { .table = dram, .count = N };

	memset(dram, 0, sizeof(dram));
	memset(cached, 0, sizeof(cached));
	memset(regs, 0, sizeof(regs));
	regs[R3G_GDM1 / 4] = 0x01700000 | BITS_GDM_ALL_FRC_P_PPE;
	regs[(R3G_PPE + PPE_TB_CFG) / 4] = 2U << 16 | 3U << 4 | 3;
	regs[(R3G_PPE + PPE_CAH_CTRL) / 4] = CAH_EN;
	busy_from = stuck = busy_after_pulse = no_pulse = 0;
	writeback = -1;
	pulses = waits = 0;
	for (u32 i = 0; i < 8; i++) {
		r3g_fill(&dram[i], &flow, 77);
		cache[i] = dram[i];
		cached[i] = 1;
		assert(forwards(i));
	}
	return p;
}

/* What mtk_flow_offload_replace() builds on MT7621 (offload_version 1). */
static void native_entry(struct mtk_foe_entry *e, const struct r3g_flow *f)
{
	static const struct mtk_soc_data soc = { .offload_version = 1 };
	struct mtk_eth eth = { .soc = &soc };
	u8 s[6], d[6];

	memcpy(s, f->smac, 6);
	memcpy(d, f->dmac, 6);
	assert(!mtk_foe_entry_prepare(&eth, e, MTK_PPE_PKT_TYPE_IPV4_HNAPT,
				      f->udp ? IPPROTO_UDP : IPPROTO_TCP, NR_GMAC1_PORT, s, d));
	assert(!mtk_foe_entry_set_ipv4_tuple(&eth, e, 0, be32_to_cpu(f->sip), be16_to_cpu(f->sport),
					     be32_to_cpu(f->dip), be16_to_cpu(f->dport)));
	assert(!mtk_foe_entry_set_ipv4_tuple(&eth, e, 1, be32_to_cpu(f->new_sip), be16_to_cpu(f->new_sport),
					     be32_to_cpu(f->new_dip), be16_to_cpu(f->new_dport)));
	/* Same order as mtk_flow_offload_replace(). */
	if (f->sid)
		assert(!mtk_foe_entry_set_pppoe(&eth, e, f->sid));
	assert(!mtk_foe_entry_set_dsa(&eth, e, f->port));
}

static void encoding(void)
{
	for (int udp = 0; udp < 2; udp++)
		for (int port = 0; port <= 3; port++) {	/* 0: PPPoE on wan */
			struct r3g_flow f = flow;
			struct foe_entry e;
			struct mtk_foe_entry ref;
			u32 a[20], b[20], ib2 = 4;

			f.port = port ? port : 1;
			f.sid = port ? 0 : 0x1234;
			f.udp = udp;
			r3g_fill(&e, &f, 0x12345);
			native_entry(&ref, &f);
			memcpy(a, &e, sizeof(a));
			memcpy(b, &ref, sizeof(b));
			assert(e.bfib1.time_stamp == (0x12345 & 0x7fff));
			a[0] &= ~0x7fffU;
			/* The only intended difference: port account group 0x3f as in
			 * the vendor driver, 0x1f in the native one. */
			assert((a[ib2] ^ b[ib2]) == (0x3fU ^ 0x1fU) << 18);
			a[ib2] = b[ib2];
			for (int i = 0; i < 20; i++)
				if (a[i] != b[i]) {
					printf("word %d vendor %08x native %08x\n", i, a[i], b[i]);
					assert(0);
				}
		}
}

/* To the CPU: as the native entry for PSE port 0, plus the SDK's VLAN mark. */
static void wifi_encoding(void)
{
	static const struct mtk_soc_data soc = { .offload_version = 1 };
	struct mtk_eth eth = { .soc = &soc };
	struct r3g_flow f = flow;
	struct mtk_foe_entry ref;
	struct foe_entry e;
	u32 a[20], b[20];

	f.port = R3G_WIFI;
	r3g_fill(&e, &f, 0);
	assert(e.ipv4_hnapt.iblk2.dp == NR_PDMA_PORT && e.bfib1.vlan_layer == 1 &&
	       e.bfib1.vpm == 1 && e.ipv4_hnapt.vlan1 == 2);
	e.bfib1.vlan_layer = 0;
	e.bfib1.vpm = 0;
	e.ipv4_hnapt.vlan1 = 0;
	assert(!mtk_foe_entry_prepare(&eth, &ref, MTK_PPE_PKT_TYPE_IPV4_HNAPT, IPPROTO_TCP,
				      NR_PDMA_PORT, (u8 *)f.smac, (u8 *)f.dmac));
	assert(!mtk_foe_entry_set_ipv4_tuple(&eth, &ref, 0, be32_to_cpu(f.sip), be16_to_cpu(f.sport),
					     be32_to_cpu(f.dip), be16_to_cpu(f.dport)));
	assert(!mtk_foe_entry_set_ipv4_tuple(&eth, &ref, 1, be32_to_cpu(f.new_sip), be16_to_cpu(f.new_sport),
					     be32_to_cpu(f.new_dip), be16_to_cpu(f.new_dport)));
	memcpy(a, &e, sizeof(a));
	memcpy(b, &ref, sizeof(b));
	assert((a[4] ^ b[4]) == (0x3fU ^ 0x1fU) << 18);
	a[4] = b[4];
	assert(!memcmp(a, b, sizeof(a)));
}

/* Only the exact translated frame of a live binding may reach the AP. */
static void wifi_frames(void)
{
	static const u8 frame[] = {
		0x06, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x02, 0x11, 0x22, 0x33, 0x44, 0x55, 0x08, 0x00,
		0x45, 0, 0, 40, 0, 1, 0x40, 0, 63, 6, 0, 0, 0x64, 0x40, 1, 2, 8, 8, 4, 4,
		0x9c, 0x41, 0x01, 0xbb, 0, 0, 0, 0 };
	/* dmac, type, ihl, fragment offset, MF, protocol, addresses, ports */
	static const u8 checked[] = { 0, 5, 12, 13, 14, 20, 21, 23, 26, 29, 30, 33, 34, 35, 36, 37 };
	u8 p[sizeof(frame) + 4];
	struct r3g_flow f = flow;

	assert(r3g_wifi_match(frame, sizeof(frame), &f) == 14);
	for (u32 len = 0; len < sizeof(frame); len++) {
		/* Exact size allocation semantics: nothing past len may be needed. */
		memset(p, 0xff, sizeof(p));
		memcpy(p, frame, len);
		assert(!r3g_wifi_match(p, len, &f));
	}
	for (u32 i = 0; i < sizeof(checked); i++) {
		memcpy(p, frame, sizeof(frame));
		p[checked[i]] ^= 1;
		assert(!r3g_wifi_match(p, sizeof(frame), &f));
	}
	memcpy(p, frame, sizeof(frame));
	p[20] ^= 0x20;	/* more fragments */
	assert(!r3g_wifi_match(p, sizeof(frame), &f));

	memcpy(p, frame, 12);
	memcpy(p + 12, "\x81\x00\x00\x02", 4);
	memcpy(p + 16, frame + 12, sizeof(frame) - 12);
	assert(r3g_wifi_match(p, sizeof(p), &f) == 18);
	assert(!r3g_wifi_match(p, sizeof(p) - 1, &f));

	f.udp = 1;
	assert(!r3g_wifi_match(frame, sizeof(frame), &f));
	/* Not translated yet: the original destination is not accepted. */
	f = flow;
	f.new_dip ^= 1;
	assert(!r3g_wifi_match(frame, sizeof(frame), &f));
}

/* Slots read from debugfs on an R3G, image from c0f6192, 2026-12-24. Addresses
 * of the bench LAN and WAN only. The PPE may use either of two ways.
 */
static void hashing(void)
{
	static const struct { u32 slot, sip, dip; u16 sport, dport; } seen[] = {
		{ 5400, 0xc0a80570, 0x0acaec61, 57664, 443 },
		{ 5648, 0x0acaec61, 0xc0a86496, 443, 57664 },
		{ 6516, 0xc0a80570, 0x0ac51ce4, 56555, 54965 },
		{ 7578, 0x0ac51ce4, 0xc0a86496, 54965, 56555 },
		{ 7719, 0xc0a80570, 0x65430830, 56542, 22830 },
		{ 1850, 0x65430830, 0xc0a86496, 22830, 56542 } };

	for (u32 i = 0; i < sizeof(seen) / sizeof(seen[0]); i++) {
		u32 h = r3g_hash(seen[i].sip, seen[i].dip, seen[i].sport, seen[i].dport, 8192);

		assert(!(h & 1) && (h | 1) == (seen[i].slot | 1));
	}
}

static void place(void)
{
	struct r3g_ppe p = fresh();
	struct r3g_flow f = flow;
	struct foe_entry e;

	/* Overwrites a learned entry while input is off, cached copy included. */
	f.port = 2;
	r3g_fill(&e, &f, 5);
	dram[9].info_blk1 = cache[9].info_blk1 = 1U << 28;
	cached[9] = 1;
	busy_from = 3;
	assert(!r3g_place(&p, 9, &e) && pulses == 1 && waits >= 3 && forwards(9) && forwards(0));
	assert(!memcmp(&dram[9], &e, sizeof(e)));

	/* Engine never idles: nothing is written, forwarding state is kept. */
	p = fresh();
	stuck = 1;
	assert(r3g_place(&p, 9, &e) && !pulses && !forwards(9));
	stuck = 0;
	assert(forwards(0) && !p.quarantined);

	/* A hold stays in force. */
	p = fresh();
	p.hold = R3G_HOLD_RESET;
	assert(!r3g_place(&p, 9, &e) && !forwards(9));
}

static void repeats(void)
{
	u32 next = 0xfffffff0, ack = 5;

	assert(!r3g_repeat(&next, &ack, 0xfffffff0, 5, 100) && next == 84);	/* wraps */
	assert(r3g_repeat(&next, &ack, 0xfffffff0, 5, 100));	/* retransmission */
	assert(r3g_repeat(&next, &ack, 20, 9, 10) && next == 84 && ack == 5);
	assert(!r3g_repeat(&next, &ack, 84, 5, 1000) && next == 1084);
	assert(r3g_repeat(&next, &ack, 1084, 5, 0));		/* duplicate ACK */
	assert(!r3g_repeat(&next, &ack, 1084, 6, 0) && ack == 6 && next == 1084);
	assert(!r3g_repeat(&next, &ack, 1084, 6, 1) && next == 1085);
}

/* A CPU checked slot that survives is reported in the table, not fatal. */
static void soft_erase(void)
{
	unsigned long v[N / 8 / sizeof(long)] = {0}, s[N / 8 / sizeof(long)] = {0};
	struct r3g_ppe p = fresh();

	p.soft = s;
	set(3, v);
	set(5, v);
	set(3, s);
	writeback = 3;
	/* Nothing wired forwards while it survives, whoever asks for input. */
	assert(!r3g_erase(&p, v) && !p.quarantined && p.hold == R3G_HOLD_SOFT);
	r3g_feed(&p, 1);
	assert(dram[3].bfib1.state == BIND && !forwards(3) && !forwards(5) && !forwards(0));
	writeback = -1;
	assert(!r3g_erase(&p, v) && dram[3].bfib1.state == INVALID && !forwards(0));
	p.hold &= ~R3G_HOLD_SOFT;	/* the caller found no survivor left */
	r3g_feed(&p, 1);
	assert(forwards(0) && !forwards(3) && !forwards(5));

	/* The same event on a wired victim still ends hardware forwarding. */
	p = fresh();
	p.soft = s;
	writeback = 5;
	assert(r3g_erase(&p, v) && p.quarantined && !forwards(5) && !forwards(0));
}

static void tuples(void)
{
	struct foe_entry e;
	struct r3g_flow f;

	r3g_fill(&e, &flow, 1);
	e.bfib1.state = UNBIND;
	assert(r3g_same_tuple(&e, &flow, UNBIND) && !r3g_same_tuple(&e, &flow, BIND));
#define DIFF(member) do { f = flow; f.member ^= 1; assert(!r3g_same_tuple(&e, &f, UNBIND)); } while (0)
	DIFF(sip); DIFF(dip); DIFF(sport); DIFF(dport); DIFF(udp);
	e.bfib1.sta = 1;
	assert(!r3g_same_tuple(&e, &flow, UNBIND));
	e.bfib1.sta = 0;
	e.bfib1.pkt_type = IPV6_5T_ROUTE;
	assert(!r3g_same_tuple(&e, &flow, UNBIND));
}

static void erase(void)
{
	unsigned long v[N / 8 / sizeof(long)] = {0};
	struct r3g_ppe p = fresh();
	u32 tb = regs[(R3G_PPE + PPE_TB_CFG) / 4], gdm = regs[R3G_GDM1 / 4];

	set(3, v);
	set(5, v);
	busy_from = 4;
	assert(!r3g_erase(&p, v) && !p.quarantined && pulses == 1 && waits >= 3);
	for (u32 i = 0; i < 8; i++)
		assert(forwards(i) == (i != 3 && i != 5));
	assert(regs[(R3G_PPE + PPE_TB_CFG) / 4] == tb && regs[R3G_GDM1 / 4] == gdm);
	assert(regs[(R3G_PPE + PPE_CAH_CTRL) / 4] == CAH_EN);

	/* Engine never idles: nothing may forward again, including later calls. */
	p = fresh();
	stuck = 1;
	assert(r3g_erase(&p, v) && p.quarantined);
	for (u32 i = 0; i < 8; i++)
		assert(!forwards(i));
	stuck = 0;
	r3g_feed(&p, 1);
	assert(r3g_erase(&p, v) && !forwards(0));

	/* One timeout is final even if the engine idles right after it, both
	 * before anything was erased and after the pulse.
	 */
	p = fresh();
	busy_from = 1000;
	assert(r3g_erase(&p, v) && p.quarantined && !pulses && !forwards(0) && !forwards(3));
	assert(dram[3].bfib1.state == BIND);
	p = fresh();
	busy_after_pulse = 1000;
	assert(r3g_erase(&p, v) && p.quarantined && pulses == 1 && !forwards(0) && !forwards(3));

	/* A late write-back resurrects a victim in DRAM: detected. */
	p = fresh();
	writeback = 3;
	assert(r3g_erase(&p, v) && p.quarantined && !forwards(3) && !forwards(0));

	/* Known limit: a pulse that does nothing is invisible to software. */
	p = fresh();
	no_pulse = 1;
	assert(!r3g_erase(&p, v) && forwards(3));
	puts("NOTE: a silently ineffective V1 cache pulse is NOT detectable; bench test required");
}

static void feed(void)
{
	struct r3g_ppe p = fresh();
	unsigned long none[N / 8 / sizeof(long)] = {0};

	for (u32 bit = 1; bit < 8; bit++) {
		p.hold = bit;
		r3g_feed(&p, 0);
		r3g_feed(&p, 1);
		assert(!forwards(0));
		assert(!r3g_erase(&p, none) && !forwards(0));
	}
	p.hold = 0;
	r3g_feed(&p, 1);
	assert(forwards(0));
	/* mtk_stop() parks the GMAC on DROP: neither direction may touch it. */
	regs[R3G_GDM1 / 4] |= BITS_GDM_ALL_FRC_P_DISCARD;
	r3g_feed(&p, 0);
	assert((regs[R3G_GDM1 / 4] & 0xffff) == BITS_GDM_ALL_FRC_P_DISCARD);
	r3g_feed(&p, 1);
	assert((regs[R3G_GDM1 / 4] & 0xffff) == BITS_GDM_ALL_FRC_P_DISCARD);
}

int main(void)
{
	unsigned int usable = 0;

	_Static_assert(sizeof(struct foe_entry) == 80, "V1 entry size");
	for (u32 i = 0; i < 16384; i++)
		usable += v1_usable(i, 16384);
	assert(usable == 16384 - 128 * 8 - 1);
	assert(!v1_usable(115 + 128, 8192) && !v1_usable(8192, 8192));
	/* Only WAN <-> LAN, and only within one even epoch. */
	assert(r3g_candidate(2, 2, 1, 2) && r3g_candidate(2, 2, 3, 1));
	assert(!r3g_candidate(2, 4, 1, 2) && !r3g_candidate(3, 3, 1, 2) && !r3g_candidate(2, 2, 2, 3));
	assert(r3g_candidate(2, 2, 1, R3G_WIFI) && !r3g_candidate(2, 4, 1, R3G_WIFI) &&
	       !r3g_candidate(2, 2, 2, R3G_WIFI) && !r3g_candidate(2, 2, R3G_WIFI, 2) &&
	       r3g_candidate(2, 2, R3G_WIFI, 1) && !r3g_candidate(2, 4, R3G_WIFI, 1));
	encoding();
	wifi_encoding();
	wifi_frames();
	hashing();
	place();
	soft_erase();
	repeats();
	tuples();
	erase();
	feed();
	puts("V1 encoding, tuple match, erase barrier and feed gating passed");
	return 0;
}
