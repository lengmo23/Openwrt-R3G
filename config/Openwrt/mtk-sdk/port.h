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
