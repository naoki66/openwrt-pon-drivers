/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * GPON (ITU-T G.984) ONU driver for the AN7581/AN7583 PON MAC.
 *
 * The GPON MAC occupies the DTS "gpon" window (0x1fb64000); it is a separate
 * register block from the XG-PON MAC and uses 8-bit ONU-IDs, 12-bit Alloc-IDs
 * and GEM Port IDs, a one-byte PLOAM destination, and the G.984.3 message set.
 * Reference: airoha_sdk private/xpon_1g (gpon_dev.c, gpon_ploam.c, gpon_act.c),
 * which supports EN7581 (TCSUPPORT_CPU_EN7581).
 */
#ifndef _AIROHA_XPON_GPON_H_
#define _AIROHA_XPON_GPON_H_

#include <linux/interrupt.h>
#include <linux/types.h>

#include "airoha-xpon-private.h"
#include "airoha-xpon-netlink.h"

struct airoha_xpon;
struct seq_file;

/* G.984.3 ONU states; the hardware ACTIVATION_ST field holds the O number. */
enum airoha_gpon_onu_state {
	AIROHA_GPON_O1 = 1, /* Initial */
	AIROHA_GPON_O2 = 2, /* Standby */
	AIROHA_GPON_O3 = 3, /* Serial number */
	AIROHA_GPON_O4 = 4, /* Ranging */
	AIROHA_GPON_O5 = 5, /* Operation */
	AIROHA_GPON_O6 = 6, /* Pop-up */
	AIROHA_GPON_O7 = 7, /* Emergency stop */
};

int airoha_xpon_gpon_prepare(struct airoha_xpon *xpon);
int airoha_xpon_gpon_start_rx(struct airoha_xpon *xpon);
int airoha_xpon_gpon_start_control(struct airoha_xpon *xpon);
void airoha_xpon_gpon_stop_rx(struct airoha_xpon *xpon);
void airoha_xpon_gpon_restart_mac(struct airoha_xpon *xpon, const char *reason);
void airoha_xpon_gpon_mask_irqs(struct airoha_xpon *xpon);
bool airoha_xpon_gpon_los(struct airoha_xpon *xpon);
bool airoha_xpon_gpon_pcs_synced(struct airoha_xpon *xpon);
void airoha_xpon_gpon_set_state(struct airoha_xpon *xpon,
                                enum airoha_xgpon_onu_state state);
void airoha_xpon_gpon_update_omci_link(struct airoha_xpon *xpon);
int airoha_xpon_gpon_replace_flows(struct airoha_xpon *xpon, u16 alloc_id,
                                   u16 gem_id);
int airoha_xpon_gpon_clear_flows(struct airoha_xpon *xpon);
int airoha_xpon_gpon_advance(struct airoha_xpon *xpon, u32 phy_events,
                             unsigned long *delay);
irqreturn_t airoha_xpon_gpon_irq(struct airoha_xpon *xpon);
irqreturn_t airoha_xpon_gpon_phy_irq(struct airoha_xpon *xpon);
void airoha_xpon_gpon_debug_pcs(struct airoha_xpon *xpon, struct seq_file *m);
void airoha_xpon_gpon_debug_mac(struct airoha_xpon *xpon, struct seq_file *m);
unsigned int airoha_xpon_gpon_drain_ploamd(struct airoha_xpon *xpon);
#endif
