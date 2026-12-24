/* SPDX-License-Identifier: GPL-2.0-only */
/* Kernel interfaces that Linux 6.18 removed or renamed and the two vendor drivers still call. */
#ifndef _MTKWIFI_COMPAT_6_18_H
#define _MTKWIFI_COMPAT_6_18_H

#include <linux/types.h>
#include <linux/version.h>
#include <linux/dma-mapping.h>
#include <linux/etherdevice.h>
#include <linux/fs.h>
#include <linux/netdevice.h>
#include <linux/pci.h>
#include <linux/proc_fs.h>
#include <linux/random.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>

/* 5.6: struct timeval left the kernel. */
#define timeval __kernel_old_timeval
static inline void do_gettimeofday(struct timeval *tv)
{
	struct timespec64 now;

	ktime_get_real_ts64(&now);
	tv->tv_sec = now.tv_sec;
	tv->tv_usec = now.tv_nsec / NSEC_PER_USEC;
}

/* 5.17, 5.18, 6.1 and 6.15 renames. */
#define PDE_DATA(inode)		pde_data(inode)
#define netif_rx_ni(skb)	netif_rx(skb)
#define prandom_u32()		get_random_u32()
#define del_timer(t)		timer_delete(t)
#define del_timer_sync(t)	timer_delete_sync(t)

/* 5.18: the pci_* DMA wrappers were removed. They allocated with GFP_ATOMIC.
 * The drivers pass the PCI device as void *. */
#define _mtk_dma_dev(p)		(&((struct pci_dev *)(p))->dev)
#define PCI_DMA_BIDIRECTIONAL	DMA_BIDIRECTIONAL
#define PCI_DMA_TODEVICE	DMA_TO_DEVICE
#define PCI_DMA_FROMDEVICE	DMA_FROM_DEVICE
#define pci_alloc_consistent(p, size, handle) \
	dma_alloc_coherent(_mtk_dma_dev(p), size, handle, GFP_ATOMIC)
#define pci_free_consistent(p, size, va, handle) \
	dma_free_coherent(_mtk_dma_dev(p), size, va, handle)
#define pci_map_single(p, va, size, dir) \
	dma_map_single(_mtk_dma_dev(p), va, size, (enum dma_data_direction)(dir))
#define pci_unmap_single(p, handle, size, dir) \
	dma_unmap_single(_mtk_dma_dev(p), handle, size, (enum dma_data_direction)(dir))
#define pci_dma_mapping_error(p, handle)	dma_mapping_error(_mtk_dma_dev(p), handle)
#define pci_set_dma_mask(p, mask)		dma_set_mask(_mtk_dma_dev(p), mask)
#define pci_set_consistent_dma_mask(p, mask)	dma_set_coherent_mask(_mtk_dma_dev(p), mask)

#endif
