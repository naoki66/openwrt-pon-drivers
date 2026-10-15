// SPDX-License-Identifier: GPL-2.0-only
/*
 * GPON (ITU-T G.984) ONU driver for the AN7581/AN7583 PON MAC.
 *
 * Vendor reference: airoha_sdk private/xpon_1g (gpon_dev.c, gpon_ploam.c,
 * gpon_act.c, gpon_init.c) plus the register map in
 * inc/gpon/gpon_mac_reg_c_header_en7521.h. EN7581 is in that driver's chip
 * list (TCSUPPORT_CPU_EN7581), and gpon_init.c selects PHY_GPON_CONFIG for it.
 * Every register write below cites the vendor site it was derived from; any
 * behaviour that could not be traced is marked "待真机验证".
 */

#include <airoha-pon-frontend.h>
#include <linux/airoha-eth.h>
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/pcs/pcs-airoha.h>
#include <linux/random.h>
#include <linux/regmap.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include "airoha-xpon-gpon.h"
#include "airoha-xpon-omci.h"
#include "airoha-xpon-private.h"

/* PLOu (upstream physical overhead) registers, vendor 0x4094-0x40A0. */
#define AIROHA_GPON_PLOU_GUARD_BIT      0x0094
#define AIROHA_GPON_PLOU_GUARD_MASK     GENMASK(7, 0)
#define AIROHA_GPON_PLOU_PREAMBLE_12    0x0098
#define AIROHA_GPON_PLOU_PREAMBLE1_MASK GENMASK(7, 0)
#define AIROHA_GPON_PLOU_PREAMBLE2_MASK GENMASK(15, 8)
#define AIROHA_GPON_PLOU_PREAMBLE3     0x009c
#define AIROHA_GPON_PLOU_PREAMBLE3_O34_MASK GENMASK(7, 0)
#define AIROHA_GPON_PLOU_PREAMBLE3_O5_MASK  GENMASK(15, 8)
#define AIROHA_GPON_PLOU_EBL_EN         BIT(24)
#define AIROHA_GPON_PLOU_DELIMITER     0x00a0
#define AIROHA_GPON_PLOU_DELIMITER_MASK GENMASK(7, 0)

/* The digital PHY takes the PON mode through the GEPON PHY block, whose CSR
 * base is the DTS pon-phy window itself (vendor REG_BASE_GEPON_CSR =
 * 0x1faf0000, en7581_reg.h:76).
 */
#define AIROHA_GPON_PHY_PREAMBLE       0x0400
#define AIROHA_GPON_PHY_GUARD_BITS_MASK GENMASK(7, 0)
#define AIROHA_GPON_PHY_PRE_T1_MASK    GENMASK(15, 8)
#define AIROHA_GPON_PHY_PRE_T2_MASK    GENMASK(23, 16)
#define AIROHA_GPON_PHY_PRE_T3_MASK    GENMASK(31, 24)
#define AIROHA_GPON_PHY_DELIMITER_GUARD 0x0404
#define AIROHA_GPON_PHY_DELIMITER_MASK  GENMASK(23, 0)
#define AIROHA_GPON_PHY_GUARD_PAT_SHIFT 24
#define AIROHA_GPON_PHY_GUARD_PATTERN  0xaa
/* gpon_init.c: PHY_TX_EN_BIT_LEN_CONST, used for both MAC and PHY guard. */
#define AIROHA_GPON_GUARD_BIT_NUM      20

/* G.984.3 PLOAM message IDs. The destination is one byte; 0xff broadcasts. */
#define AIROHA_GPON_PLOAMD_UPSTREAM_OVERHEAD 0x01
#define AIROHA_GPON_PLOAMD_ASSIGN_ONU_ID     0x03
#define AIROHA_GPON_PLOAMD_RANGING_TIME      0x04
#define AIROHA_GPON_PLOAMD_DEACTIVATE        0x05
#define AIROHA_GPON_PLOAMD_DISABLE_SN        0x06
#define AIROHA_GPON_PLOAMD_ENCRYPTED_PORT_ID 0x08
#define AIROHA_GPON_PLOAMD_REQUEST_PASSWORD  0x09
#define AIROHA_GPON_PLOAMD_ASSIGN_ALLOC_ID   0x0a
#define AIROHA_GPON_PLOAMD_REQUEST_KEY       0x0d
#define AIROHA_GPON_PLOAMD_KEY_SWITCH_TIME   0x13
#define AIROHA_GPON_PLOAMU_SERIAL_NUMBER     0x01
#define AIROHA_GPON_PLOAMU_PASSWORD          0x02
#define AIROHA_GPON_PLOAMU_DYING_GASP        0x03
#define AIROHA_GPON_PLOAMU_ENCRYPTION_KEY    0x05
#define AIROHA_GPON_PLOAMU_ACK               0x09

#define AIROHA_GPON_ALLOC_ID_MASK GENMASK(11, 0)
#define AIROHA_GPON_ALLOC_ID_MAX  0xfff
#define AIROHA_GPON_TCONT_HW_COUNT 16 /* pairs 0-15 via the direct registers */
#define AIROHA_GPON_ASSIGN_ALLOCATE   0x01
#define AIROHA_GPON_ASSIGN_DEALLOCATE 0xff
#define AIROHA_GPON_PLOAM_ACK_OK      0x00
#define AIROHA_GPON_PASSWD_LEN        10
#define AIROHA_GPON_PASSWD_REPEAT     3
/* DBG_US_DYING_GASP_CTRL bit 8 enables the hardware dying-gasp report. */
#define AIROHA_GPON_DG_CTRL           0x021c
#define AIROHA_GPON_DG_HW_ENABLE      BIT(8)

/* Ranging_Time splits the equalization delay into MAC bytes and PHY bits. */
#define AIROHA_GPON_EQD_BYTE_MASK ~0x7
#define AIROHA_GPON_EQD_BIT_MASK  0x7

/* The response time used while O5 is not yet reached (vendor GPON_RSP_TIME). */
#define AIROHA_GPON_RSP_TIME_DEFAULT 0x551
/* ToD clock period the vendor programs at bring-up. */
#define AIROHA_GPON_TOD_PERIOD 0x0a

static void airoha_xpon_gpon_clear_tconts(struct airoha_xpon *xpon);
static int airoha_xpon_gpon_send_ack(struct airoha_xpon *xpon, u8 msg_id);
static int airoha_xpon_gpon_send_ploamu(struct airoha_xpon *xpon,
                                        const u8 *message);

void airoha_xpon_gpon_set_state(struct airoha_xpon *xpon,
                                enum airoha_xgpon_onu_state state)
{
	airoha_gpon_update_bits(xpon, AIROHA_GPON_ACTIVATION_ST,
	                        AIROHA_GPON_ACT_STATE_MASK,
	                        FIELD_PREP(AIROHA_GPON_ACT_STATE_MASK, state));
	xpon->onu_state = state;
	airoha_xpon_leds_update(xpon);
}

static void airoha_xpon_gpon_program_identity(struct airoha_xpon *xpon)
{
	const struct airoha_xpon_identity *identity =
		&xpon->identity.active_identity;

	/* gponDevSetSerialNumber(): VENDOR_ID then VS_SN hold the 8-byte SN. */
	if (identity->serial_configured) {
		airoha_gpon_write(xpon, AIROHA_GPON_VENDOR_ID,
		                  airoha_xpon_bytes_to_u32(identity->serial_number));
		airoha_gpon_write(
			xpon, AIROHA_GPON_VS_SN,
			airoha_xpon_bytes_to_u32(identity->serial_number + 4));
	}
}

static void airoha_xpon_gpon_clear_tconts(struct airoha_xpon *xpon);

/*
 * Program the GEPON PHY CSRs for GPON.  The vendor does this in
 * en7581_gepon_phy_dev_init() (xpon_phy_10g en7581.c) and in the EN7581
 * branch of gpon_dev.c __gpon_dev_typeB_reset(), both before the PMA
 * bring-up and with the same registers:
 *
 *   - GEPON_CSR_XPON_SETTING takes the transceiver's electrical setting.
 *     en7581_set_trans_setting() writes the same IOT value in its GPON and
 *     XEPON_1G_1G cases.
 *   - PHYSET3 clears PHY_TX_EPON_CONT_MODE so the transmitter runs bursts.
 *   - PHYSET10 selects GPON framing with GPON_MODE and PHY_GPON_DEMASK; the
 *     de-mask bit only ever appears in the GPON path.
 *   - PHYSET3 then pulses PHY_PLL_RST and PHY_COUNT_RST and restores the
 *     value read after the burst-mode update.
 */
static void airoha_xpon_gpon_program_gepon_phy(struct airoha_xpon *xpon)
{
	u32 physet3;

	airoha_pon_phy_write(xpon, AIROHA_GEPON_XPON_SETTING,
	                     xpon->frontend_link.gepon_xpon_setting);

	physet3 = airoha_pon_phy_read(xpon, AIROHA_GEPON_PHYSET3);
	airoha_pon_phy_write(xpon, AIROHA_GEPON_PHYSET3,
	                     physet3 & ~AIROHA_GEPON_PHY_TX_CONT_MODE);

	airoha_pon_phy_update_bits(xpon, AIROHA_GEPON_PHYSET10,
	                           AIROHA_GEPON_GPON_MODE |
	                                   AIROHA_GEPON_GPON_DEMASK,
	                           AIROHA_GEPON_GPON_MODE |
	                                   AIROHA_GEPON_GPON_DEMASK);

	physet3 = airoha_pon_phy_read(xpon, AIROHA_GEPON_PHYSET3);
	airoha_pon_phy_write(xpon, AIROHA_GEPON_PHYSET3,
	                     physet3 | AIROHA_GEPON_PHY_PLL_RST |
	                             AIROHA_GEPON_PHY_COUNT_RST);
	udelay(1);
	airoha_pon_phy_write(xpon, AIROHA_GEPON_PHYSET3, physet3);
}

int airoha_xpon_gpon_prepare(struct airoha_xpon *xpon)
{
	/* gponDevResetCtrl(XPON_ENABLE): stop MBI/MPI, pulse the MAC reset. */
	airoha_gpon_write(xpon, AIROHA_GPON_INT_ENABLE, 0);
	airoha_gpon_update_bits(xpon, AIROHA_GPON_MBI_MPI_STOP,
	                        AIROHA_GPON_MBI_MPI_STOP_MASK,
	                        AIROHA_GPON_MBI_MPI_STOP_MASK);
	regmap_set_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                AIROHA_SCU_PON_MAC_RESET);
	udelay(1);
	regmap_clear_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                  AIROHA_SCU_PON_MAC_RESET);
	udelay(1);

	/*
	 * GEPON_PHYSET10 is deliberately not programmed here. The 1.25G GEPON
	 * PHY block only accepts writes after the XPON PHY top reset, which
	 * gpon_start_rx() runs before airoha_xpon_gpon_program_gepon_phy() makes
	 * the first GEPON access (vendor order: xPON_Phy_Reset() then
	 * en7581_gepon_phy_dev_init()).
	 */
	xpon->lifecycle = AIROHA_XPON_WAIT_OPTICAL_SIGNAL;

	return 0;
}

int airoha_xpon_gpon_start_rx(struct airoha_xpon *xpon)
{
	enum airoha_pcs_pon_mode pcs_mode = AIROHA_PCS_PON_MODE_GPON;
	int ret;

	/*
	 * Every GPON activation re-runs the full GEPON bring-up.  The vendor
	 * has no GPON retrain step: xPON_Phy_Reset() (the SCU XPON PHY top
	 * reset), en7581_gepon_phy_dev_init() and FIRST_PLUG_IN all run again,
	 * both on the first activation and on every re-initialization through
	 * PON_SET_PHY_SCU_RST (en7581.c).  The PCS retrain entry point skips
	 * the top reset and runs the ethernet SerDes bring-up instead, so the
	 * netdev down/up and fiber re-plug paths must not use it.
	 */
	ret = airoha_pcs_pon_phy_top_reset(xpon->pcs);
	if (ret)
		dev_warn(xpon->dev, "XPON PHY top reset failed: %d\n", ret);

	/*
	 * The top reset restores the PHY defaults, so the GEPON PHY CSRs are
	 * programmed again right after it and before any other GEPON access,
	 * matching en7581_gepon_phy_dev_init().
	 */
	airoha_xpon_gpon_program_gepon_phy(xpon);

	ret = airoha_pcs_pon_config_rx(
		xpon->pcs, pcs_mode, xpon->frontend_link.pma_xpon_setting0,
		xpon->frontend_link.pma_xpon_setting1);
	if (!ret) {
		xpon->pcs_profile = pcs_mode;
		xpon->pcs_profile_valid = true;
	}
	if (ret)
		return ret;

	/* Enable the digital PHY receive path (shared with the XG-PON MAC). */
	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_SFP_VLD_LEVEL,
	                     xpon->frontend_link.xgpon_sfp_valid_level);
	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_INT_ENABLE, 0);
	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_INT_STATUS,
	                     AIROHA_XGPON_PHY_INT_RX_MASK);
	/*
	 * RX_SYNC_CTRL[10:8] selects the digital receive mode: mode 0 is the 1G
	 * PON path and the XG-PON driver programs mode 1, so the field is
	 * cleared here instead of inheriting a previous XG-PON/XGS-PON session.
	 */
	airoha_pon_phy_update_bits(xpon, AIROHA_XGPON_PHY_RX_SYNC_CTRL,
	                           AIROHA_XGPON_PHY_RX_MODE_MASK |
	                                   AIROHA_XGPON_PHY_RX_ENABLE,
	                           AIROHA_XGPON_PHY_RX_ENABLE);
	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_INT_ENABLE,
	                     AIROHA_XGPON_PHY_INT_RX_MASK);

	xpon->rx_active = true;
	xpon->no_sync_since = jiffies;
	xpon->stats.rx_start_count++;
	xpon->lifecycle = AIROHA_XPON_WAIT_LINE_SYNC;

	dev_info(xpon->dev, "GPON RX started, burst TX remains disabled\n");

	return 0;
}

void airoha_xpon_gpon_stop_rx(struct airoha_xpon *xpon)
{
	airoha_gpon_write(xpon, AIROHA_GPON_INT_ENABLE, 0);
	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_INT_ENABLE, 0);
	airoha_pon_phy_update_bits(xpon, AIROHA_XGPON_PHY_RX_SYNC_CTRL,
	                           AIROHA_XGPON_PHY_RX_ENABLE, 0);
	airoha_pcs_pon_stop_rx(xpon->pcs);

	airoha_pon_frontend_set_tx_enable(xpon->frontend, false);
	WRITE_ONCE(xpon->tx_armed, false);

	airoha_gpon_update_bits(xpon, AIROHA_GPON_MBI_MPI_STOP,
	                        AIROHA_GPON_MBI_MPI_STOP_MASK,
	                        AIROHA_GPON_MBI_MPI_STOP_MASK);

	airoha_gpon_write(xpon, AIROHA_GPON_ONU_ID,
	                  AIROHA_GPON_BROADCAST_ONU_ID);
	xpon->onu_id = AIROHA_GPON_BROADCAST_ONU_ID;
	xpon->eqd = 0;
	airoha_xpon_gpon_clear_tconts(xpon);

	/*
	 * The MAC reset is the last step, after every MAC register access, and
	 * it is a pulse.  The vendor never touches the MAC with RSTCTRL1[31]
	 * asserted: gponDevResetCtrl() (xpon_1g gpon_dev.c) and the reset ioctl
	 * (xpon_1g xpondrv.c) both pulse it as set -> 1us -> clear and only
	 * then program the ONU-ID and T-CONTs.  clear_tconts() drives the
	 * command port and polls AIROHA_GPON_TCONT_ID_16_31_STS, which the
	 * MAC cannot answer while it is held in reset.  Leaving it asserted
	 * would also hand a reset MAC to the next start_control() on the
	 * no-sync recovery path, which does not run prepare() again.
	 */
	regmap_set_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                AIROHA_SCU_PON_MAC_RESET);
	udelay(1);
	regmap_clear_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                  AIROHA_SCU_PON_MAC_RESET);
	xpon->onu_state = AIROHA_XGPON_O1;
	xpon->burst_profile_programmed = false;
	xpon->rx_active = false;
	xpon->mac_initialized = false;
	xpon->lifecycle = AIROHA_XPON_WAIT_OPTICAL_SIGNAL;
}

static int airoha_xpon_gpon_set_tcont(struct airoha_xpon *xpon, u8 index,
                                      u16 alloc_id, bool valid)
{
	u32 value, status, reg;

	if (index >= AIROHA_GPON_TCONT_COUNT || alloc_id > AIROHA_GPON_ALLOC_ID_MAX)
		return -EINVAL;

	/*
	 * T-CONTs 0-15 use paired direct registers; 16-31 go through the
	 * command port (gponDevSetTCont16_31 / gponDevSetTCont0_15).
	 */
	if (index >= AIROHA_GPON_TCONT_HW_COUNT) {
		value = AIROHA_GPON_TCONT_CMD_WRITE |
		        (valid ? AIROHA_GPON_TCONT_WR_VLD : 0) |
		        FIELD_PREP(AIROHA_GPON_TCONT_INDEX_MASK,
		                   index - AIROHA_GPON_TCONT_HW_COUNT) |
		        FIELD_PREP(AIROHA_GPON_TCONT_ID_MASK, alloc_id);
		airoha_gpon_write(xpon, AIROHA_GPON_TCONT_ID_16_31_CFG, value);

		return readl_poll_timeout_atomic(
			xpon->gpon_base + AIROHA_GPON_TCONT_ID_16_31_STS, status,
			status & AIROHA_GPON_TCONT_CMD_DONE, 1, 3000);
	}

	reg = AIROHA_GPON_TCONT_ID_0_1 + (index / 2) * 4;
	if (index & 1) {
		value = FIELD_PREP(AIROHA_GPON_TCONT1_ID_MASK, alloc_id) |
		        (valid ? AIROHA_GPON_TCONT1_VALID : 0);
	} else {
		value = FIELD_PREP(AIROHA_GPON_TCONT0_ID_MASK, alloc_id) |
		        (valid ? AIROHA_GPON_TCONT0_VALID : 0);
	}
	airoha_gpon_write(xpon, reg, value);

	return 0;
}

static void airoha_xpon_gpon_clear_tconts(struct airoha_xpon *xpon)
{
	unsigned int i;

	for (i = 0; i < AIROHA_GPON_TCONT_COUNT; i++)
		airoha_xpon_gpon_set_tcont(xpon, i, 0, false);
}

static int airoha_xpon_gpon_find_tcont(struct airoha_xpon *xpon, u16 alloc_id,
                                       u8 *index, u8 *first_free)
{
	unsigned int i;

	if (first_free)
		*first_free = 0xff;
	for (i = 1; i < AIROHA_GPON_TCONT_COUNT; i++) {
		u32 value;

		if (i < AIROHA_GPON_TCONT_HW_COUNT) {
			u32 reg = AIROHA_GPON_TCONT_ID_0_1 + (i / 2) * 4;

			value = airoha_gpon_read(xpon, reg);
			if (i & 1) {
				if (value & AIROHA_GPON_TCONT1_VALID) {
					if (FIELD_GET(AIROHA_GPON_TCONT1_ID_MASK,
					              value) == alloc_id) {
						*index = i;
						return 0;
					}
					continue;
				}
			} else {
				if (value & AIROHA_GPON_TCONT0_VALID) {
					if (FIELD_GET(AIROHA_GPON_TCONT0_ID_MASK,
					              value) == alloc_id) {
						*index = i;
						return 0;
					}
					continue;
				}
			}
		} else {
			/* 待真机验证: the upper range is read back by command. */
			continue;
		}
		if (first_free && *first_free == 0xff)
			*first_free = i;
	}

	return -ENOENT;
}

static int airoha_xpon_gpon_find_or_create_tcont(struct airoha_xpon *xpon,
                                                 u16 alloc_id, u8 *index)
{
	u8 first_free;
	int ret;

	ret = airoha_xpon_gpon_find_tcont(xpon, alloc_id, index, &first_free);
	if (ret != -ENOENT)
		return ret;
	if (first_free == 0xff)
		return -ENOSPC;

	*index = first_free;
	return airoha_xpon_gpon_set_tcont(xpon, first_free, alloc_id, true);
}

static int airoha_xpon_gpon_set_gem(struct airoha_xpon *xpon, u16 gem_id,
                                    bool valid, bool encrypt)
{
	u32 value = AIROHA_GPON_GEM_CMD_WRITE |
	            FIELD_PREP(AIROHA_GPON_GEM_ID_MASK, gem_id);
	u32 status;

	if (gem_id > AIROHA_GPON_ALLOC_ID_MAX)
		return -EINVAL;
	if (valid)
		value |= AIROHA_GPON_GEM_VALID;
	if (encrypt)
		value |= AIROHA_GPON_GEM_ENCRYPT;

	airoha_gpon_write(xpon, AIROHA_GPON_GEM_PORT_CFG, value);

	return readl_poll_timeout_atomic(
		xpon->gpon_base + AIROHA_GPON_GEM_PORT_STS, status,
		status & AIROHA_GPON_GEM_CMD_DONE, 1, 3000);
}

static void airoha_xpon_gpon_set_omci_port(struct airoha_xpon *xpon, u16 gpid,
                                           bool valid)
{
	u32 value = FIELD_PREP(AIROHA_GPON_OMCI_ID_MASK, gpid);

	if (valid)
		value |= AIROHA_GPON_OMCI_ID_VALID;
	airoha_gpon_write(xpon, AIROHA_GPON_OMCI_ID, value);
}

int airoha_xpon_gpon_replace_flows(struct airoha_xpon *xpon, u16 alloc_id,
                                   u16 gem_id)
{
	u8 index;
	int ret;

	lockdep_assert_held(&xpon->state_lock);
	if (xpon->onu_state != AIROHA_XGPON_O5)
		return -ENOLINK;

	ret = airoha_xpon_gpon_find_or_create_tcont(xpon, alloc_id, &index);
	if (ret)
		return ret;

	return airoha_xpon_gpon_set_gem(xpon, gem_id, true, false);
}

int airoha_xpon_gpon_clear_flows(struct airoha_xpon *xpon)
{
	lockdep_assert_held(&xpon->state_lock);
	airoha_xpon_gpon_clear_tconts(xpon);
	airoha_xpon_gpon_set_omci_port(xpon, 0, false);
	return 0;
}

int airoha_xpon_gpon_start_control(struct airoha_xpon *xpon)
{
	u32 enable;

	/* gpon_dev_init(): enable mask for EN7581 (gpon_INT_init). */
	enable = AIROHA_GPON_INT_PLOAMD_RECV | AIROHA_GPON_INT_SN_REQUEST |
	         AIROHA_GPON_INT_SN_SENT_O3 | AIROHA_GPON_INT_RANGING_REQUEST |
	         AIROHA_GPON_INT_SN_SENT_O4 | AIROHA_GPON_INT_SN_REQUEST_CRS |
	         AIROHA_GPON_INT_LOS_GEM_DEL | AIROHA_GPON_INT_AES_KEY_SWITCH |
	         AIROHA_GPON_INT_TOD_UPDATE | AIROHA_GPON_INT_DYING_GASP_SENT |
	         AIROHA_GPON_INT_RX_ERROR | AIROHA_GPON_INT_FIFO_ERROR |
	         AIROHA_GPON_INT_BURST_SGL_DIFF | AIROHA_GPON_INT_TX_LATE_START |
	         AIROHA_GPON_INT_RX_EOF_ERROR |
	         AIROHA_GPON_INT_RX_GEM_INTERLEAVE;

	/* Release MBI/MPI, then leave the MAC reset. */
	airoha_gpon_write(xpon, AIROHA_GPON_MBI_MPI_STOP, 0);
	regmap_clear_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                  AIROHA_SCU_PON_MAC_RESET);
	udelay(1);

/* Hardware answers O2/O3/O4 PLOAMu itself when o23_o4_ploamu_ctrl is set. */
airoha_gpon_update_bits(xpon, AIROHA_GPON_PLOAMU_CTRL,
                        AIROHA_XGPON_O23_O4_PLOAMU_CTRL,
                        AIROHA_XGPON_O23_O4_PLOAMU_CTRL);

	airoha_gpon_write(xpon, AIROHA_GPON_ONU_ID,
	                  AIROHA_GPON_UNASSIGNED_ONU_ID);
	airoha_gpon_update_bits(xpon, AIROHA_GPON_RSP_TIME,
	                        AIROHA_GPON_RESPONSE_TIME_MASK,
	                        AIROHA_GPON_RSP_TIME_DEFAULT);
	airoha_gpon_update_bits(xpon, AIROHA_GPON_TOD_CLK_PERIOD,
	                        AIROHA_GPON_TOD_SPF_CNT_MASK,
	                        AIROHA_GPON_TOD_PERIOD);
	/* gpon_dev_init(): hardware Dying Gasp reporting is enabled in O1/O2. */
	airoha_gpon_update_bits(xpon, AIROHA_GPON_DG_CTRL,
	                        AIROHA_GPON_DG_HW_ENABLE,
	                        AIROHA_GPON_DG_HW_ENABLE);
	airoha_xpon_gpon_program_identity(xpon);
	airoha_xpon_gpon_clear_tconts(xpon);

	xpon->onu_id = AIROHA_GPON_BROADCAST_ONU_ID;
	xpon->eqd = 0;
	airoha_xpon_gpon_set_state(xpon, AIROHA_XGPON_O2);

	airoha_gpon_write(xpon, AIROHA_GPON_INT_STATUS, U32_MAX);
	airoha_gpon_write(xpon, AIROHA_GPON_INT_ENABLE, enable);

	xpon->mac_initialized = true;
	xpon->lifecycle = AIROHA_XPON_PROTOCOL_ACTIVATING;

	dev_info(xpon->dev,
	         "GPON MAC entered O2, SN=%s, upstream TX remains disabled\n",
	         xpon->identity.active_identity.serial_source);

	return 0;
}

static void airoha_xpon_gpon_program_overhead(struct airoha_xpon *xpon,
                                              const u8 *message)
{
	u8 t1 = message[3];
	u8 t2 = message[4];
	u8 t3 = message[5];
	u32 delimiter = (u32)message[6] << 16 | (u32)message[7] << 8 | message[8];
	u8 flags = message[9];
	u16 delay = (u16)message[10] << 8 | message[11];
	u32 preamble;

	/*
	 * ploam_recv_upstream_overhead(): the guard bit count is the platform
	 * constant, not the message byte, and G_PLOu_PRMBL_TYPE1_2 carries the
	 * t1/t2 preamble lengths. G_PRE_ASSIGNED_DLY takes the delay option.
	 */
	airoha_gpon_update_bits(xpon, AIROHA_GPON_PLOU_GUARD_BIT,
	                        AIROHA_GPON_PLOU_GUARD_MASK,
	                        AIROHA_GPON_GUARD_BIT_NUM);
	airoha_gpon_update_bits(xpon, AIROHA_GPON_PLOU_PREAMBLE_12,
	                        AIROHA_GPON_PLOU_PREAMBLE1_MASK |
	                                AIROHA_GPON_PLOU_PREAMBLE2_MASK,
	                        FIELD_PREP(AIROHA_GPON_PLOU_PREAMBLE1_MASK, t1) |
	                                FIELD_PREP(AIROHA_GPON_PLOU_PREAMBLE2_MASK,
	                                           t2));
	airoha_gpon_update_bits(xpon, AIROHA_GPON_PLOU_PREAMBLE3,
	                        AIROHA_GPON_PLOU_PREAMBLE3_O34_MASK,
	                        FIELD_PREP(AIROHA_GPON_PLOU_PREAMBLE3_O34_MASK, t3));
	airoha_gpon_update_bits(xpon, AIROHA_GPON_PLOU_DELIMITER,
	                        AIROHA_GPON_PLOU_DELIMITER_MASK,
	                        delimiter & AIROHA_GPON_PLOU_DELIMITER_MASK);
	airoha_gpon_update_bits(xpon, AIROHA_GPON_PRE_ASSIGNED_DLY,
	                        AIROHA_GPON_PRE_DLY_MASK | AIROHA_GPON_PRE_DLY_EN,
	                        FIELD_PREP(AIROHA_GPON_PRE_DLY_MASK, delay) |
	                                (flags & BIT(3) ? AIROHA_GPON_PRE_DLY_EN : 0));

	/*
	 * The GEPON PHY holds its own patterns. Its t1/t2 fields take the
	 * message's t2/t1 values in swapped order, exactly as the vendor
	 * assigns them (gpon_ploam.c:369-375); the delimiter pattern shares
	 * one register with the 0xaa guard pattern.
	 */
	preamble = FIELD_PREP(AIROHA_GPON_PHY_GUARD_BITS_MASK,
	                      AIROHA_GPON_GUARD_BIT_NUM) |
	           FIELD_PREP(AIROHA_GPON_PHY_PRE_T1_MASK, t2) |
	           FIELD_PREP(AIROHA_GPON_PHY_PRE_T2_MASK, t1) |
	           FIELD_PREP(AIROHA_GPON_PHY_PRE_T3_MASK, t3);
	airoha_pon_phy_write(xpon, AIROHA_GPON_PHY_PREAMBLE, preamble);
	airoha_pon_phy_write(xpon, AIROHA_GPON_PHY_DELIMITER_GUARD,
	                     (AIROHA_GPON_PHY_GUARD_PATTERN
	                      << AIROHA_GPON_PHY_GUARD_PAT_SHIFT) |
	                             (delimiter & AIROHA_GPON_PHY_DELIMITER_MASK));
}

static int airoha_xpon_gpon_handle_ranging(struct airoha_xpon *xpon,
                                           const u8 *message)
{
	u32 new_eqd = (u32)message[3] << 24 | (u32)message[4] << 16 |
	              (u32)message[5] << 8 | message[6];
	bool absolute = !(message[2] & BIT(0));

	if (message[0] != xpon->onu_id)
		return -EADDRNOTAVAIL;

	if (absolute) {
		if (xpon->onu_state == AIROHA_XGPON_O4) {
			/* MAC takes the byte delay; the low bits stay in the PHY. */
			xpon->eqd = new_eqd & AIROHA_GPON_EQD_BYTE_MASK;
			airoha_gpon_write(xpon, AIROHA_GPON_EQD, xpon->eqd);
			/* O4 completes with upstream FEC enabled (us_fec_en). */
			airoha_gpon_update_bits(xpon, AIROHA_GPON_GBL_CFG,
			                        AIROHA_GPON_GBL_US_FEC_EN,
			                        AIROHA_GPON_GBL_US_FEC_EN);
			airoha_xpon_gpon_set_state(xpon, AIROHA_XGPON_O5);
			xpon->lifecycle = AIROHA_XPON_OPERATIONAL;
			airoha_xpon_gpon_update_omci_link(xpon);
			dev_info(xpon->dev,
			         "GPON ranging complete: EqD=0x%08x, entered O5\n",
			         xpon->eqd);
		} else if (xpon->onu_state == AIROHA_XGPON_O5) {
			xpon->eqd = new_eqd & AIROHA_GPON_EQD_BYTE_MASK;
			airoha_gpon_write(xpon, AIROHA_GPON_EQD, xpon->eqd);
		} else {
			return -EINVAL;
		}
	}

	airoha_xpon_gpon_send_ack(xpon, message[1]);
	return 0;
}

static int airoha_xpon_gpon_handle_assign_onu_id(struct airoha_xpon *xpon,
                                                 const u8 *message)
{
	u8 onu_id = message[2];

	if (message[0] != AIROHA_GPON_BROADCAST_ONU_ID)
		return -EADDRNOTAVAIL;
	if (!xpon->identity.active_identity.serial_configured)
		return -EINVAL;
	if (memcmp(message + 3, xpon->identity.active_identity.serial_number, 8))
		return -EADDRNOTAVAIL;
	if (xpon->onu_state != AIROHA_XGPON_O3)
		return -EINVAL;

	xpon->onu_id = onu_id;
	airoha_gpon_update_bits(xpon, AIROHA_GPON_ONU_ID,
	                        AIROHA_GPON_ONU_ID_MASK | AIROHA_GPON_ONU_ID_VALID,
	                        FIELD_PREP(AIROHA_GPON_ONU_ID_MASK, onu_id) |
	                                AIROHA_GPON_ONU_ID_VALID);
	/* T-CONT 0 shadows the ONU-ID, exactly as the vendor sets allocId[0]. */
	airoha_xpon_gpon_set_tcont(xpon, 0, onu_id, true);
	airoha_xpon_gpon_set_state(xpon, AIROHA_XGPON_O4);

	dev_info(xpon->dev, "GPON ONU-ID=%u assigned, entering O4\n", onu_id);
	return 0;
}

static int airoha_xpon_gpon_handle_assign_alloc_id(struct airoha_xpon *xpon,
                                                   const u8 *message)
{
	u16 alloc_id = ((u16)message[2] << 4) | (message[3] & 0x0f);
	u8 type = message[4];
	u8 index;
	int ret = 0;

	if (message[0] != xpon->onu_id || xpon->onu_state != AIROHA_XGPON_O5)
		return -EINVAL;
	if (alloc_id == xpon->onu_id) {
		ret = 0;
		goto ack;
	}

	if (type == AIROHA_GPON_ASSIGN_ALLOCATE)
		ret = airoha_xpon_gpon_find_or_create_tcont(xpon, alloc_id,
		                                            &index);
	else
		ret = -EINVAL;

ack:
	airoha_xpon_gpon_send_ack(xpon, message[1]);
	return ret;
}

/*
 * G.984.3 key exchange. The OLT requests a key in O5, the ONU generates a
 * random 128-bit key, loads it into the shadow key registers and reports it in
 * two 8-byte Encryption_Key fragments. Encrypted_Port_ID then tells the ONU
 * which GEM ports are encrypted; the shadow key becomes active at that point.
 * Vendor: gpon_ploam.c ploam_recv_request_key/ploam_send_encryption_key,
 * gpon_dev.c gponDevSetEncryptKey/gponDevSetAesKeySwitchBySw.
 */
#define AIROHA_GPON_ENCRYPT_KEY_LEN   16
#define AIROHA_GPON_KEY_FRAG_LEN      8
#define AIROHA_GPON_KEY_FRAG_COUNT    2
#define AIROHA_GPON_KEY_REPORT_REPEAT 3
#define AIROHA_GPON_AES_PORT_ENCRYPTED 0x3
#define AIROHA_GPON_AES_SWITCH_CMD    BIT(0)
#define AIROHA_GPON_AES_SWITCH_DONE   BIT(31)

static void airoha_xpon_gpon_program_encrypt_key(struct airoha_xpon *xpon,
                                                 const u8 *key)
{
	/* gponDevSetEncryptKey(): key[12..15] land in KEY0, key[0..3] in KEY3. */
	airoha_gpon_write(xpon, AIROHA_GPON_AES_SHADOW_KEY0,
	                  airoha_xpon_bytes_to_u32(key + 12));
	airoha_gpon_write(xpon, AIROHA_GPON_AES_SHADOW_KEY0 + 4,
	                  airoha_xpon_bytes_to_u32(key + 8));
	airoha_gpon_write(xpon, AIROHA_GPON_AES_SHADOW_KEY0 + 8,
	                  airoha_xpon_bytes_to_u32(key + 4));
	airoha_gpon_write(xpon, AIROHA_GPON_AES_SHADOW_KEY3,
	                  airoha_xpon_bytes_to_u32(key));
}

static int airoha_xpon_gpon_send_encryption_key(struct airoha_xpon *xpon,
                                                u8 key_idx, const u8 *key)
{
	unsigned int frag, repeat;
	int ret = 0;

	for (frag = 0; frag < AIROHA_GPON_KEY_FRAG_COUNT && !ret; frag++) {
		u8 message[AIROHA_GPON_PLOAMU_BYTES] = {};

		message[0] = xpon->onu_id;
		message[1] = AIROHA_GPON_PLOAMU_ENCRYPTION_KEY;
		message[2] = key_idx;
		message[3] = frag;
		memcpy(message + 4, key + frag * AIROHA_GPON_KEY_FRAG_LEN,
		       AIROHA_GPON_KEY_FRAG_LEN);
		/* The vendor repeats each fragment three times. */
		for (repeat = 0; repeat < AIROHA_GPON_KEY_REPORT_REPEAT; repeat++) {
			ret = airoha_xpon_gpon_send_ploamu(xpon, message);
			if (ret)
				break;
		}
	}

	return ret;
}

static int airoha_xpon_gpon_send_password(struct airoha_xpon *xpon)
{
	const struct airoha_xpon_identity *identity =
		&xpon->identity.active_identity;
	u8 message[AIROHA_GPON_PLOAMU_BYTES] = {};
	unsigned int repeat;
	int ret = 0;

	/*
	 * The G.984.3 Password message carries the same credential the XG-PON
	 * path sends in its Registration message, so it reads the same
	 * identity field. Only ten bytes fit here, and an unset
	 * Registration-ID stays all zeros exactly as G.987.3 represents it.
	 */
	message[0] = xpon->onu_id;
	message[1] = AIROHA_GPON_PLOAMU_PASSWORD;
	memcpy(message + 2, identity->registration_id,
	       min_t(size_t, sizeof(identity->registration_id),
	             AIROHA_GPON_PASSWD_LEN));
	for (repeat = 0; repeat < AIROHA_GPON_PASSWD_REPEAT && !ret; repeat++)
		ret = airoha_xpon_gpon_send_ploamu(xpon, message);

	return ret;
}

static int airoha_xpon_gpon_send_encryption_key(struct airoha_xpon *xpon,
                                                u8 key_idx, const u8 *key);

static int airoha_xpon_gpon_handle_request_key(struct airoha_xpon *xpon,
                                               const u8 *message)
{
	u8 key[AIROHA_GPON_ENCRYPT_KEY_LEN];
	int ret;

	if (message[0] != xpon->onu_id || xpon->onu_state != AIROHA_XGPON_O5)
		return -EINVAL;

	/* ploam_recv_request_key(): fresh random key, index flips each round. */
	get_random_bytes(key, sizeof(key));
	xpon->gpon_key_idx = xpon->gpon_key_idx ? 0 : 1;
	airoha_xpon_gpon_program_encrypt_key(xpon, key);
	ret = airoha_xpon_gpon_send_encryption_key(xpon, xpon->gpon_key_idx,
	                                           key);
	memzero_explicit(key, sizeof(key));
	if (!ret) {
		xpon->crypto.key_report_tx_count++;
		dev_info(xpon->dev,
		         "GPON encryption key reported: index=%u\n",
		         xpon->gpon_key_idx);
	}

	return ret;
}

static int airoha_xpon_gpon_handle_encrypted_port_id(struct airoha_xpon *xpon,
                                                     const u8 *message)
{
	u16 port_id = ((u16)message[3] << 4) | (message[4] & 0x0f);
	bool encrypt = (message[2] & 0x3) == AIROHA_GPON_AES_PORT_ENCRYPTED;

	if (message[0] != xpon->onu_id)
		return -EADDRNOTAVAIL;

	/* Update the GEM entry's encryption flag when the port is installed. */
	if (xpon->data_path.configured ||
	    airoha_xpon_gpon_find_tcont(xpon, port_id, NULL, NULL) == 0) {
		int ret = airoha_xpon_gpon_set_gem(xpon, port_id, true, encrypt);

		if (ret)
			dev_warn_ratelimited(
				xpon->dev,
				"GPON Encrypted_Port_ID: GEM %u update failed: %d\n",
				port_id, ret);
	}

	/* The reported key becomes active once the OLT encrypts a port. */
	if (encrypt) {
		u32 status;

		airoha_gpon_write(xpon, AIROHA_GPON_AES_KEY_SWITCH,
		                  AIROHA_GPON_AES_SWITCH_CMD);
		if (readl_poll_timeout_atomic(
			    xpon->gpon_base + AIROHA_GPON_AES_KEY_SWITCH, status,
			    status & AIROHA_GPON_AES_SWITCH_DONE, 1, 3000))
			dev_warn_ratelimited(
				xpon->dev,
				"GPON AES shadow-to-active key switch timed out\n");
	}

	airoha_xpon_gpon_send_ack(xpon, message[1]);
	return 0;
}

static int airoha_xpon_gpon_handle_ploamd(struct airoha_xpon *xpon,
                                          const u8 *message)
{
	u8 msg_id = message[1];
	switch (msg_id) {
	case AIROHA_GPON_PLOAMD_UPSTREAM_OVERHEAD:
		if (message[0] != AIROHA_GPON_BROADCAST_ONU_ID)
			return -EADDRNOTAVAIL;
		if (xpon->onu_state != AIROHA_XGPON_O2)
			return -EINVAL;
		airoha_xpon_gpon_program_overhead(xpon, message);
		/*
		 * ploam_recv_upstream_overhead() enables the transceiver in O2.
		 * The hardware SN reply during O3 needs the burst gate open.
		 */
		if (!READ_ONCE(xpon->tx_armed)) {
			int ret =
				airoha_pon_frontend_set_tx_enable(xpon->frontend,
				                                 true);

		if (!ret)
			WRITE_ONCE(xpon->tx_armed, true);
	}
	dev_info(xpon->dev,
	         "GPON: PLOAMd Upstream_Overhead received; entering O3 (serial-number)\n");
	airoha_xpon_gpon_set_state(xpon, AIROHA_XGPON_O3);
	return 0;
	case AIROHA_GPON_PLOAMD_ASSIGN_ONU_ID:
		return airoha_xpon_gpon_handle_assign_onu_id(xpon, message);
	case AIROHA_GPON_PLOAMD_RANGING_TIME:
		return airoha_xpon_gpon_handle_ranging(xpon, message);
	case AIROHA_GPON_PLOAMD_ASSIGN_ALLOC_ID:
		return airoha_xpon_gpon_handle_assign_alloc_id(xpon, message);
	case AIROHA_GPON_PLOAMD_REQUEST_KEY:
		return airoha_xpon_gpon_handle_request_key(xpon, message);
	case AIROHA_GPON_PLOAMD_ENCRYPTED_PORT_ID:
		return airoha_xpon_gpon_handle_encrypted_port_id(xpon, message);
	case AIROHA_GPON_PLOAMD_REQUEST_PASSWORD:
		/* ploam_recv_request_passwd(): three Password messages in O5. */
		if (message[0] != xpon->onu_id ||
		    xpon->onu_state != AIROHA_XGPON_O5)
			return -EINVAL;
		return airoha_xpon_gpon_send_password(xpon);
	default:
		return -EOPNOTSUPP;
	}
}

unsigned int airoha_xpon_gpon_drain_ploamd(struct airoha_xpon *xpon)
{
	unsigned int count;

	mutex_lock(&xpon->ploam_lock);
	for (count = 0; count < AIROHA_XGPON_PLOAMD_MAX_DRAIN; count++) {
		u8 message[AIROHA_GPON_PLOAMD_BYTES];
		u32 fifo_status, word;
		unsigned int i, used;
		int ret;

		fifo_status =
			airoha_gpon_read(xpon, AIROHA_GPON_PLOAMD_FIFO_STS);
		used = FIELD_GET(AIROHA_GPON_PLOAMD_USED_MASK, fifo_status);
		if (used < AIROHA_GPON_PLOAMD_WORDS)
			break;

		/* gponDevGetPloamMsg(): 3 words, big-endian word order. */
		for (i = 0; i < AIROHA_GPON_PLOAMD_WORDS; i++) {
			word = airoha_gpon_read(xpon, AIROHA_GPON_PLOAMD_RDATA);
			message[i * 4] = word >> 24;
			message[i * 4 + 1] = word >> 16;
			message[i * 4 + 2] = word >> 8;
			message[i * 4 + 3] = word;
		}

		ret = airoha_xpon_gpon_handle_ploamd(xpon, message);
		dev_info_ratelimited(
			xpon->dev,
			"GPON PLOAMd: dest=0x%02x, msg-id=0x%02x, result=%d\n",
			message[0], message[1], ret);
	}
	mutex_unlock(&xpon->ploam_lock);

	return count;
}

static int airoha_xpon_gpon_send_ploamu(struct airoha_xpon *xpon,
                                        const u8 *message)
{
	u32 status;
	unsigned int i;

	status = airoha_gpon_read(xpon, AIROHA_GPON_PLOAMU_FIFO_STS);
	if (FIELD_GET(AIROHA_GPON_PLOAMU_AVAIL_MASK, status) <
	    AIROHA_GPON_PLOAMU_WORDS)
		return -ENOSPC;

	/* gponDevSendPloamMsg(): three words, big-endian word order. */
	for (i = 0; i < AIROHA_GPON_PLOAMU_WORDS; i++) {
		u8 part[4] = { 0, 0, 0, 0 };

		memcpy(part, message + i * 4, 4);
		airoha_gpon_write(xpon, AIROHA_GPON_PLOAMU_WDATA,
		                  airoha_xpon_bytes_to_u32(part));
	}

	return 0;
}

static int airoha_xpon_gpon_send_ack(struct airoha_xpon *xpon, u8 msg_id)
{
	u8 message[AIROHA_GPON_PLOAMU_BYTES] = {};

	message[0] = xpon->onu_id;
	message[1] = AIROHA_GPON_PLOAMU_ACK;
	message[2] = AIROHA_GPON_PLOAM_ACK_OK;
	message[3] = msg_id;

	return airoha_xpon_gpon_send_ploamu(xpon, message);
}

irqreturn_t airoha_xpon_gpon_irq(struct airoha_xpon *xpon)
{
	u32 enabled, events, status;

	status = airoha_gpon_read(xpon, AIROHA_GPON_INT_STATUS);
	enabled = airoha_gpon_read(xpon, AIROHA_GPON_INT_ENABLE);
	events = status & enabled;
	if (!events)
		return IRQ_NONE;

	airoha_gpon_write(xpon, AIROHA_GPON_INT_STATUS, events);
	if (READ_ONCE(xpon->stopping))
		return IRQ_HANDLED;

	if (events & AIROHA_GPON_INT_SN_REQUEST)
		xpon->stats.sn_request_count++;
	if (events & AIROHA_GPON_INT_RANGING_REQUEST)
		xpon->stats.ranging_request_count++;
	if (events & AIROHA_GPON_INT_SN_SENT_O4)
		xpon->stats.registration_sent_count++;
	if (events & AIROHA_GPON_INT_ERROR_MASK) {
		u32 err = airoha_gpon_read(xpon, AIROHA_GPON_INT_STATUS);

		WRITE_ONCE(xpon->stats.latched_rx_error, err);
		xpon->stats.mac_error_irq_count++;
		dev_warn_ratelimited(xpon->dev,
		                     "GPON MAC error: int=0x%08x\n", err);
		airoha_gpon_write(xpon, AIROHA_GPON_INT_STATUS, err);
	}

	if (events & AIROHA_GPON_INT_PLOAMD_RECV)
		airoha_xpon_gpon_drain_ploamd(xpon);
	if (events & AIROHA_GPON_INT_LOS_GEM_DEL)
		mod_delayed_work(system_wq, &xpon->link_work, 0);

	return IRQ_HANDLED;
}

irqreturn_t airoha_xpon_gpon_phy_irq(struct airoha_xpon *xpon)
{
	u32 events, status, sync;

	status = airoha_pon_phy_read(xpon, AIROHA_XGPON_PHY_INT_STATUS);
	events = status & AIROHA_XGPON_PHY_INT_RX_MASK;
	if (!events)
		return IRQ_NONE;

	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_INT_STATUS, events);
	if (READ_ONCE(xpon->stopping))
		return IRQ_HANDLED;

	if ((events & (AIROHA_XGPON_PHY_INT_RX_SYNC_OK |
	               AIROHA_XGPON_PHY_INT_RX_LOF)) ==
	    (AIROHA_XGPON_PHY_INT_RX_SYNC_OK | AIROHA_XGPON_PHY_INT_RX_LOF)) {
		sync = airoha_pon_phy_read(xpon,
		                           AIROHA_XGPON_PHY_DBG_RX_SYNC_ST);
		if (FIELD_GET(AIROHA_XGPON_PHY_RX_SYNC_MASK, sync) ==
		    AIROHA_XGPON_PHY_RX_SYNC_IN)
			events &= ~AIROHA_XGPON_PHY_INT_RX_LOF;
		else
			events &= ~AIROHA_XGPON_PHY_INT_RX_SYNC_OK;
	}

	atomic_or(events, &xpon->phy_events);
	xpon->stats.phy_irq_count++;
	if (events & AIROHA_XGPON_PHY_INT_RX_LOS)
		xpon->stats.phy_los_count++;
	if (events & AIROHA_XGPON_PHY_INT_RX_RDY)
		xpon->stats.phy_rx_ready_count++;

	mod_delayed_work(system_wq, &xpon->link_work, 0);

	return IRQ_HANDLED;
}

void airoha_xpon_gpon_mask_irqs(struct airoha_xpon *xpon)
{
	airoha_gpon_write(xpon, AIROHA_GPON_INT_ENABLE, 0);
	airoha_pon_phy_write(xpon, AIROHA_XGPON_PHY_INT_ENABLE, 0);
}

bool airoha_xpon_gpon_los(struct airoha_xpon *xpon)
{
	return !!(airoha_pon_phy_read(xpon, AIROHA_XGPON_PHY_SFP_STA) &
	          AIROHA_XGPON_PHY_SFP_RX_LOS);
}

bool airoha_xpon_gpon_pcs_synced(struct airoha_xpon *xpon)
{
	/*
	 * The GEPON PHY reports line readiness through PHYSTA1[20:18] == 0x06.
	 * en7581_gepon_phy_event_poll() and the PON_GET_PHY_IS_SYNC dispatch of
	 * en7581_gepon_phy_get_api_dispatch() test exactly that field for GPON
	 * and 1G-EPON alike, and the 1G-EPON driver already used it.  The
	 * XG-PON digital sync state (DBG_RX_SYNC_ST) belongs to the 10G PHY
	 * section of the shared window and stays in HUNT in GPON mode.  It is
	 * reported by debug_pcs() for comparison.
	 */
	return FIELD_GET(AIROHA_GEPON_PHY_READY,
	                 airoha_pon_phy_read(xpon, AIROHA_GEPON_PHYSTA1)) ==
	       AIROHA_GEPON_PHY_READY_VALUE;
}

void airoha_xpon_gpon_update_omci_link(struct airoha_xpon *xpon)
{
	bool ready;

	ready = xpon->onu_state == AIROHA_XGPON_O5 &&
	        xpon->onu_id != AIROHA_GPON_BROADCAST_ONU_ID &&
	        READ_ONCE(xpon->tx_armed);
	airoha_xpon_omci_set_link(xpon->omci, ready,
	                          ready ? xpon->onu_id :
	                                  AIROHA_GPON_BROADCAST_ONU_ID,
	                          false);
}

void airoha_xpon_gpon_restart_mac(struct airoha_xpon *xpon, const char *reason)
{
	airoha_gpon_write(xpon, AIROHA_GPON_INT_ENABLE, 0);
	airoha_pon_frontend_set_tx_enable(xpon->frontend, false);
	WRITE_ONCE(xpon->tx_armed, false);
	airoha_gpon_update_bits(xpon, AIROHA_GPON_MBI_MPI_STOP,
	                        AIROHA_GPON_MBI_MPI_STOP_MASK,
	                        AIROHA_GPON_MBI_MPI_STOP_MASK);
	/*
	 * Clear the T-CONTs while the MAC can still answer the command port,
	 * then assert the reset.  See airoha_xpon_gpon_stop_rx() for the
	 * vendor reference (gponDevResetCtrl() / xpondrv.c reset ioctl); the
	 * vendor pulses the reset and leaves it released.
	 */
	airoha_xpon_gpon_clear_tconts(xpon);
	regmap_set_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                AIROHA_SCU_PON_MAC_RESET);
	udelay(1);
	regmap_clear_bits(xpon->scu, AIROHA_SCU_RSTCTRL1,
	                  AIROHA_SCU_PON_MAC_RESET);
	xpon->mac_initialized = false;
	xpon->onu_state = AIROHA_XGPON_O1;
	xpon->burst_profile_programmed = false;
	xpon->lifecycle = AIROHA_XPON_WAIT_LINE_SYNC;

	dev_info(xpon->dev, "GPON MAC epoch reset (%s); PHY RX retained\n",
	         reason);
}

int airoha_xpon_gpon_advance(struct airoha_xpon *xpon, u32 phy_events,
                             unsigned long *delay)
{
	int ret;

	if (!xpon->rx_active) {
		ret = airoha_xpon_gpon_start_rx(xpon);
		if (ret) {
			xpon->last_start_error = ret;
			xpon->lifecycle = AIROHA_XPON_ERROR;
			*delay = msecs_to_jiffies(AIROHA_XPON_RETRAIN_RETRY_MS);
			return ret;
		}
		return 0;
	}

	if (airoha_xpon_gpon_pcs_synced(xpon)) {
		xpon->no_sync_since = 0;
		if (!xpon->mac_initialized) {
			ret = airoha_xpon_gpon_start_control(xpon);
			if (ret) {
				xpon->last_start_error = ret;
				xpon->lifecycle = AIROHA_XPON_ERROR;
				*delay = msecs_to_jiffies(
					AIROHA_XPON_RETRAIN_RETRY_MS);
				return ret;
			}
		}
		return 0;
	}

	if (xpon->mac_initialized) {
		if (!xpon->no_sync_since)
			xpon->no_sync_since = jiffies;
		if (time_before(jiffies, xpon->no_sync_since +
		                                  msecs_to_jiffies(
			                                  AIROHA_XPON_SYNC_LOSS_CONFIRM_MS)))
			return 0;
		dev_warn_ratelimited(xpon->dev,
		                     "GPON sync lost; resetting MAC epoch\n");
		airoha_xpon_gpon_restart_mac(xpon, "PHY LOF");
		*delay = msecs_to_jiffies(AIROHA_XPON_LINK_POLL_MS);
		return 0;
	}

	if (!xpon->no_sync_since)
		xpon->no_sync_since = jiffies;
	if (time_after(jiffies, xpon->no_sync_since +
	                                 msecs_to_jiffies(
		                                 AIROHA_XPON_NO_SYNC_RECOVERY_MS))) {
		xpon->stats.no_ready_recovery_count++;
		xpon->pcs_profile_valid = false;
		dev_warn_ratelimited(
			xpon->dev,
			"optical signal present without GPON sync; reinitializing PON PHY\n");
		airoha_xpon_gpon_stop_rx(xpon);
		ret = airoha_xpon_gpon_start_rx(xpon);
		if (ret)
			xpon->last_start_error = ret;
	}

	return 0;
}

void airoha_xpon_gpon_debug_pcs(struct airoha_xpon *xpon, struct seq_file *m)
{
	seq_printf(m,
	           "sfp_status: 0x%08x\n"
	           "phy_ready: %d\n"
	           "gpon_sync: %d\n"
	           "gepon_phy_status: 0x%08x\n"
	           "xg_rx_sync_state: %lu\n"
	           "xg_continue_ctrl: 0x%08x\n",
	           airoha_pon_phy_read(xpon, AIROHA_XGPON_PHY_SFP_STA),
	           !!(airoha_pon_phy_read(xpon, AIROHA_XGPON_PHY_XG_PHY_STA) &
	              AIROHA_XGPON_PHY_PHYA_READY),
	           airoha_xpon_gpon_pcs_synced(xpon),
	           airoha_pon_phy_read(xpon, AIROHA_GEPON_PHYSTA1),
	           FIELD_GET(AIROHA_XGPON_PHY_RX_SYNC_MASK,
	                     airoha_pon_phy_read(
			     xpon, AIROHA_XGPON_PHY_DBG_RX_SYNC_ST)),
	           airoha_pon_phy_read(xpon,
	                               AIROHA_XGPON_PHY_XG_CONTINUE_CTRL));
}

void airoha_xpon_gpon_debug_mac(struct airoha_xpon *xpon, struct seq_file *m)
{
	seq_printf(m,
	           "interrupt_status: 0x%08x\n"
	           "interrupt_enable: 0x%08x\n"
	           "activation_state: %lu\n"
	           "onu_id: 0x%08x\n"
	           "global_config: 0x%08x\n"
	           "eqd: 0x%08x\n"
	           "response_time: 0x%08x\n"
	           "sn_msg_cfg: 0x%08x\n"
	           "ploamu_fifo: 0x%08x\n"
	           "ploamd_fifo: 0x%08x\n",
	           airoha_gpon_read(xpon, AIROHA_GPON_INT_STATUS),
	           airoha_gpon_read(xpon, AIROHA_GPON_INT_ENABLE),
	           FIELD_GET(AIROHA_GPON_ACT_STATE_MASK,
	                     airoha_gpon_read(xpon, AIROHA_GPON_ACTIVATION_ST)),
	           airoha_gpon_read(xpon, AIROHA_GPON_ONU_ID),
	           airoha_gpon_read(xpon, AIROHA_GPON_GBL_CFG),
	           airoha_gpon_read(xpon, AIROHA_GPON_EQD),
	           airoha_gpon_read(xpon, AIROHA_GPON_RSP_TIME),
	           airoha_gpon_read(xpon, AIROHA_GPON_SN_MSG_CFG),
	           airoha_gpon_read(xpon, AIROHA_GPON_PLOAMU_FIFO_STS),
	           airoha_gpon_read(xpon, AIROHA_GPON_PLOAMD_FIFO_STS));
}
