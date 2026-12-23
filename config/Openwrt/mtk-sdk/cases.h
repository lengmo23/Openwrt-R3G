/* SPDX-License-Identifier: GPL-2.0-only */
static int r3g_cases(const struct net_device *br, const struct net_device *user,
                     const struct net_device *mac)
{
    struct net_device_path_stack s = {.num_paths = 3, .path = {
        {.type = DEV_PATH_BRIDGE, .dev = br},
        {.type = DEV_PATH_DSA, .dev = user, .dsa.port = 2},
        {.type = DEV_PATH_ETHERNET, .dev = mac}}};
    struct r3g_gate gate = {0};
    struct r3g_rx rx;
    u32 word = RX_DMA_SPECIAL_TAG | (1U << 19) | (15U << 14) | 123;

    if (r3g_wired_port(&s, mac) != 2) return 10;
    s.path[1].dsa.port = 1;
    if (r3g_wired_port(&s, mac)) return 11;
    s.path[1].dsa.port = 3;
    s.path[0].bridge.vlan_mode = DEV_PATH_BR_VLAN_TAG;
    if (r3g_wired_port(&s, mac)) return 12;
    r3g_quiesce(&gate);
    r3g_resume(&gate, 1, 1);
    if (r3g_decode(&gate, word, 8192, &rx)) return 13;
    r3g_resume(&gate, 0, 1);
    if (!r3g_decode(&gate, word, 8192, &rx) ||
        rx.sport != 1 || rx.reason != 15 || rx.entry != 123 ||
        !r3g_valid(&gate, &rx)) return 14;
    r3g_quiesce(&gate);
    r3g_resume(&gate, 0, 0);
    if (gate.active) return 15;
    r3g_resume(&gate, 0, 1);
    if (r3g_valid(&gate, &rx)) return 16;
    if (r3g_decode(&gate, 0x3fff, 16384, &rx) ||
        r3g_decode(&gate, 8192, 8192, &rx) || r3g_valid(&gate, &rx))
        return 17;
    return 0;
}
