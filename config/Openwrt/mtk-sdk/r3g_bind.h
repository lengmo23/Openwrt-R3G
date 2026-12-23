/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef R3G_BIND_H
#define R3G_BIND_H
int r3g_bind_start(void);
void r3g_bind_stop(void);
void r3g_reset_begin(void);
void r3g_reset_end(void);
void r3g_quarantine(void);
bool r3g_is_quarantined(void);
#endif
