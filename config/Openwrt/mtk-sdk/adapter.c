// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include "../mtk_eth_soc.h"
#include "wired.c"
#include "cases.h"

/* Compile against the real kernel types. Deliberately no registration. */
static int __used r3g_check(struct net_device *bridge, struct net_device *user,
                            struct net_device *conduit)
{
    return r3g_cases(bridge, user, conduit);
}
MODULE_LICENSE("GPL");
