/* SPDX-License-Identifier: GPL-2.0-only */
#define R3G_WIFI 16	/* egress "port" of a Wi-Fi netdev, outside the switch */

static int r3g_candidate(u32 saved, u32 epoch, int in, int out)
{
	if (saved != epoch || (epoch & 1))
		return 0;
	return (in == 1 && (out == 2 || out == 3 || out == R3G_WIFI)) ||
	       (out == 1 && (in == 2 || in == 3 || in == R3G_WIFI));
}
