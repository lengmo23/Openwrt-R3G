/* SPDX-License-Identifier: GPL-2.0-only */
/* Serialized by owner. No raw skb pointers. One ticket per directional
 * flow, issued only by the flowtable backend, never from POST_ROUTING.
 * A driver must compare the live UNBIND tuple under its writer lock.
 */
#include "rx_policy.h"
struct v1_ticket {
	unsigned long cookie;
	u32 epoch, conduit, entry;
	unsigned char in, out, proto;
	int live;
};

struct v1_owner {
	u32 epoch, conduit, count;
	int ready, poisoned;
};

/* Superset of native and SDK V1.1 reserved slots. */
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

static int v1_begin(struct v1_owner *o, int native, int idle, int empty,
		    u32 conduit, u32 count, u32 gdm)
{
	if (native || !idle || !empty || !conduit || count < 1024 || count > 16384 || (count & (count - 1)) ||
	    (gdm & 0xffff) || o->ready || o->poisoned || o->epoch >= ~0U - 2)
		return 0;
	o->epoch += 2;
	o->count = count;
	o->conduit = conduit;
	o->ready = 1;
	return 1;
}

/* flags must be zero: reject encapsulation, fragments, helpers, marks,
 * unsupported actions, and any path that wasn't fully parsed. */
static int v1_accept(const struct v1_owner *o, const struct v1_ticket *t,
		     u32 rx_epoch, u32 rx_conduit, u32 hash, int ingress,
		     u32 flags, int tuple_matches, int ct_established)
{
	return o->ready && !o->poisoned && t->live && t->epoch == o->epoch &&
		r3g_candidate(rx_epoch, o->epoch, ingress, t->out) &&
		ingress == t->in && rx_conduit == o->conduit &&
		t->conduit == rx_conduit && v1_usable(hash, o->count) &&
		hash == t->entry && (t->proto == 6 || t->proto == 17) &&
		!flags && tuple_matches && ct_established;
}

/* Invalidate before starting hardware deletion. A failed drain blocks
 * reuse, including after warm reset. */
static int v1_revoke(struct v1_owner *o, struct v1_ticket *t, unsigned long cookie,
		     u32 epoch, int (*erase_sync)(u32))
{
	if (!o->ready || !t->live || t->cookie != cookie ||
	    epoch != o->epoch || t->epoch != epoch)
		return 0;
	t->live = 0;
	if (v1_usable(t->entry, o->count) && erase_sync(t->entry))
		return 1;
	o->ready = 0;
	o->poisoned = 1;
	return 0;
}
