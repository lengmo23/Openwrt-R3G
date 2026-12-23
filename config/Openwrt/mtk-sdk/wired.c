// SPDX-License-Identifier: GPL-2.0-only
/* Consume a live dev_fill_forward_path stack under RCU. No pointers escape.
 * A zero result always means software forwarding.
 */
static int r3g_wired_port(const struct net_device_path_stack *stack,
                          const struct net_device *conduit)
{
    const struct net_device_path *path = stack->path;
    int bridge = stack->num_paths == 3;

    if (!conduit || (!bridge && stack->num_paths != 2))
        return 0;
    if (bridge) {
        if (path->type != DEV_PATH_BRIDGE || !path->dev ||
            path->dev == conduit || path->dev == path[1].dev ||
            path->bridge.vlan_mode != DEV_PATH_BR_VLAN_KEEP ||
            path->bridge.vlan_id || path->bridge.vlan_proto)
            return 0;
        path++;
    }
    if (path[0].type != DEV_PATH_DSA || !path[0].dev ||
        path[1].type != DEV_PATH_ETHERNET || path[1].dev != conduit ||
        path[0].dev == conduit)
        return 0;
    if (path[0].dsa.port == 1)
        return bridge ? 0 : 1;
    return path[0].dsa.port == 2 || path[0].dsa.port == 3 ?
           path[0].dsa.port : 0;
}

/* Caller serializes transitions and RX checks. Save epoch at RX and recheck
 * before bind. Never borrow skb headroom or infer a DSA port from RXD4.
 */
struct r3g_gate {
    u32 epoch;
    int active;
};

struct r3g_rx {
    u32 epoch;
    u16 entry;
    u8 reason, sport;
};

static void r3g_quiesce(struct r3g_gate *gate)
{
    gate->active = 0;
    if (gate->epoch != ~0U)
        gate->epoch++;
}

static void r3g_resume(struct r3g_gate *gate, int native_owner, int warm_ok)
{
    gate->active = gate->epoch && gate->epoch != ~0U &&
                   !native_owner && warm_ok;
}

static int r3g_valid(const struct r3g_gate *gate, const struct r3g_rx *rx)
{
    return gate->active && rx->epoch == gate->epoch;
}

static int r3g_decode(const struct r3g_gate *gate, u32 word, u32 entries,
                      struct r3g_rx *rx)
{
    *rx = (struct r3g_rx){0};
    if (!gate->active || entries > MTK_RXD4_FOE_ENTRY + 1 ||
        (word & MTK_RXD4_FOE_ENTRY) == MTK_RXD4_FOE_ENTRY ||
        (word & MTK_RXD4_FOE_ENTRY) >= entries)
        return 0;
    rx->epoch = gate->epoch;
    rx->entry = word & MTK_RXD4_FOE_ENTRY;
    rx->reason = (word & MTK_RXD4_PPE_CPU_REASON) >> 14;
    rx->sport = RX_DMA_GET_SPORT(word);
    return 1;
}
