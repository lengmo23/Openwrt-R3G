// SPDX-License-Identifier: GPL-2.0-only
/* Caller supplies a live dev_fill_forward_path result under RCU.
 * Zero means decline acceleration. No device pointers escape the call.
 */
static int r3g_wired_port(const struct net_device_path_stack *stack,
                          const struct net_device *conduit)
{
    const struct net_device_path *path = stack->path;

    if (!conduit || stack->num_paths != 2 ||
        path[0].type != DEV_PATH_DSA || !path[0].dev ||
        path[1].type != DEV_PATH_ETHERNET || path[1].dev != conduit ||
        path[0].dev == conduit)
        return 0;
    return path[0].dsa.port >= 1 && path[0].dsa.port <= 3 ?
           path[0].dsa.port : 0;
}
