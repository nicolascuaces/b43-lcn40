// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Broadcom B43 wireless driver
 * IEEE 802.11n LCN40-PHY support (BCM43142, D11 core rev 33, radio 2065)
 *
 * Glue between b43 and the portable LCN40 core (lcn40/). The core holds the
 * PHY init, the channel switch for 2.4 GHz / 20 MHz, the calibrations and
 * the TX power control; this file feeds it the board data.
 * Vendor register lists and tables are read from the private file
 * b43/lcn40phy_rev3.fw, extracted locally like the microcode.
 *
 * Not done yet: 40 MHz, HT rates, 5 GHz.
 *
 * Written from the project's own prose specifications (clean room), not
 * from Broadcom code.
 */

#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/module.h>

#include "b43.h"
#include "phy_lcn40.h"
#include "main.h"

#define LCN40_FW_NAME	"b43/lcn40phy_rev3.fw"

static unsigned int modparam_lcn40_recal = 120;
module_param_named(lcn40_recal, modparam_lcn40_recal, uint, 0644);
MODULE_PARM_DESC(lcn40_recal,
		 "LCN40: TX calibration again every this many seconds (0 = only at init; default 120, as the vendor)");

static bool modparam_lcn40_aci = true;
module_param_named(lcn40_aci, modparam_lcn40_aci, bool, 0444);
MODULE_PARM_DESC(lcn40_aci,
		 "LCN40: interference mitigation, as the vendor (default 1; 0 = registers stay at their base values, for comparison)");

static bool modparam_lcn40_replay;
module_param_named(lcn40_replay, modparam_lcn40_replay, bool, 0444);
MODULE_PARM_DESC(lcn40_replay,
		 "LCN40 diagnosis: replay the vendor driver's measured PHY writes instead of running the PHY init");

/**************************************************
 * Hardware access for the portable core
 **************************************************/

static u16 lcn40_hw_phy_read(void *ctx, u16 reg)
{
	return b43_phy_read(ctx, reg);
}

static void lcn40_hw_phy_write(void *ctx, u16 reg, u16 val)
{
	b43_phy_write(ctx, reg, val);
}

static u16 lcn40_hw_radio_read(void *ctx, u16 reg)
{
	return b43_radio_read(ctx, reg);
}

static void lcn40_hw_radio_write(void *ctx, u16 reg, u16 val)
{
	b43_radio_write(ctx, reg, val);
}

static u16 lcn40_hw_shm_read(void *ctx, u16 offset)
{
	return b43_shm_read16(ctx, B43_SHM_SHARED, offset);
}

static void lcn40_hw_shm_write(void *ctx, u16 offset, u16 val)
{
	b43_shm_write16(ctx, B43_SHM_SHARED, offset, val);
}

static void lcn40_hw_delay(void *ctx, unsigned int us)
{
	fsleep(us);
}

/*
 * Bluetooth coexistence interface (ECI): register select and data. The
 * roles are inferred from how the vendor driver uses them.
 */
#define LCN40_MMIO_ECI_SEL	0x6F0
#define LCN40_MMIO_ECI_DATA	0x6F2

/* Keep Bluetooth off the shared antenna for a moment. */
static void lcn40_btcx_hold(struct b43_wldev *dev)
{
	unsigned int i;

	b43_write16(dev, B43_MMIO_BTCOEX_CTL,
		    b43_read16(dev, B43_MMIO_BTCOEX_CTL) | 0x3);
	b43_write16(dev, B43_MMIO_BTCOEX_TXCTL,
		    b43_read16(dev, B43_MMIO_BTCOEX_TXCTL) & ~0xC0);
	b43_write16(dev, LCN40_MMIO_ECI_SEL, 1);
	b43_read16(dev, LCN40_MMIO_ECI_DATA);
	/* wait (up to 0.5 s) until the BT side reports no activity */
	for (i = 0; i < 5000; i++) {
		b43_write16(dev, LCN40_MMIO_ECI_SEL, 1);
		if (!(b43_read16(dev, LCN40_MMIO_ECI_DATA) & 0xF0))
			break;
		usleep_range(100, 200);
	}
	b43_write16(dev, B43_MMIO_BTCOEX_TXCTL,
		    b43_read16(dev, B43_MMIO_BTCOEX_TXCTL) | 0x80);
	for (i = 0; i < 500; i++) {
		if (!(b43_read16(dev, B43_MMIO_BTCOEX_STAT) & 0x1))
			break;
		usleep_range(100, 200);
	}
	b43_write16(dev, B43_MMIO_BTCOEX_TXCTL,
		    b43_read16(dev, B43_MMIO_BTCOEX_TXCTL) | 0xC0);
}

static void lcn40_btcx_release(struct b43_wldev *dev)
{
	b43_write16(dev, B43_MMIO_BTCOEX_CTL,
		    b43_read16(dev, B43_MMIO_BTCOEX_CTL) | 0x3);
	b43_write16(dev, B43_MMIO_BTCOEX_TXCTL,
		    b43_read16(dev, B43_MMIO_BTCOEX_TXCTL) & ~0xC0);
}

static void lcn40_hw_dummy_tx(void *ctx)
{
	struct b43_wldev *dev = ctx;

	lcn40_btcx_hold(dev);
	b43_dummy_transmission(dev, true, false);
	lcn40_btcx_release(dev);
}

static void lcn40_hw_btcx_hold(void *ctx, bool hold)
{
	if (hold)
		lcn40_btcx_hold(ctx);
	else
		lcn40_btcx_release(ctx);
}

/* PMU PLL control (chipcommon), then the PLL update request. */
static void lcn40_hw_pmu_pll(void *ctx, u32 reg, u32 mask, u32 set)
{
#ifdef CONFIG_B43_BCMA
	struct b43_wldev *dev = ctx;
	struct bcma_drv_cc *cc;

	if (dev->dev->bus_type != B43_BUS_BCMA)
		return;
	cc = &dev->dev->bdev->bus->drv_cc;
	bcma_chipco_pll_maskset(cc, reg, ~mask, set & mask);
	bcma_pmu_set32(cc, BCMA_CC_PMU_CTL, BCMA_CC_PMU_CTL_PLL_UPD);
#endif
}

static void lcn40_hw_log(void *ctx, const char *msg)
{
	struct b43_wldev *dev = ctx;

	b43warn(dev->wl, "%s\n", msg);
}

/**************************************************
 * Board data that bcma does not keep
 **************************************************/

#define LCN40_SPROM_R10_WORDS	230
#define LCN40_GOT_SPROM		1
#define LCN40_GOT_OTP		2

/*
 * Board and chip values the vendor reads and bcma does not keep
 * (specs/phy-init.md, "Valores de placa"):
 *  - SPROM rev 10 words 218 (cckPwrOffset) and 220-228 (swctrlmap_2g):
 *    bcma parses every revision with the rev 8 layout. They are read again
 *    from where bcma read the SPROM, behind chipcommon 0x800: the external
 *    SPROM or the general-use region of the OTP.
 *  - OTP word 0x10 bits 0-3 (Radio 0x02): without an external SPROM the
 *    OTP itself sits at chipcommon 0x800. It is trusted only if the SPROM
 *    image read from the same OTP is the one bcma parsed.
 * Returns which of them were read (LCN40_GOT_*).
 */
static unsigned int lcn40_board_extra(struct b43_wldev *dev,
				      struct lcn40_board *board)
{
	unsigned int got = 0;
#ifdef CONFIG_B43_BCMA
	const struct ssb_sprom *sprom = dev->dev->bus_sprom;
	struct bcma_drv_cc *cc;
	struct bcma_device *core;
	u16 base = BCMA_CC_SPROM, trim = 0, *w;
	bool ext = true;
	unsigned int i;

	if (dev->dev->bus_type != B43_BUS_BCMA || sprom->revision != 10)
		return 0;
	cc = &dev->dev->bdev->bus->drv_cc;
	core = cc->core;
	if (!core)
		return 0;
	/* the same choice as bcma_sprom_get() */
	if (core->id.rev >= 31)
		ext = (cc->capabilities & BCMA_CC_CAP_SPROM) &&
		      (bcma_read32(core, BCMA_CC_SROM_CONTROL) &
		       BCMA_CC_SROM_CONTROL_PRESENT);
	if (!ext) {
		if (!(cc->capabilities & BCMA_CC_CAP_OTPS) ||
		    !(bcma_read32(core, BCMA_CC_OTPS) &
		      BCMA_CC_OTPS_GU_PROG_HW))
			return 0;
		trim = bcma_read16(core, BCMA_CC_SPROM + 2 * 0x10) & 0xF;
		base += (bcma_read32(core, BCMA_CC_OTPL) &
			 BCMA_CC_OTPL_GURGN_OFFSET) >> 3;
	}

	w = kmalloc_array(LCN40_SPROM_R10_WORDS, sizeof(*w), GFP_KERNEL);
	if (!w)
		return 0;
	for (i = 0; i < LCN40_SPROM_R10_WORDS; i++)
		w[i] = bcma_read16(core, base + 2 * i);
	/* the image bcma parsed: revision, board flags and a PA word */
	if ((w[LCN40_SPROM_R10_WORDS - 1] & 0xFF) == 10 &&
	    w[66] == sprom->boardflags_lo && w[97] == (u16)sprom->pa0b0) {
		board->cck_pwr_offset = (s16)w[218];
		for (i = 0; i < 4; i++)
			board->swctrlmap_2g[i] = w[220 + 2 * i] |
						 (u32)w[221 + 2 * i] << 16;
		board->swctrlmap_2g[4] = w[228];
		got |= LCN40_GOT_SPROM;
		if (!ext) {
			board->otp_radio_trim = trim;
			got |= LCN40_GOT_OTP;
		}
	}
	kfree(w);
#endif
	return got;
}

/* Fill the board data; log it against the values measured on the Pavilion. */
static void lcn40_board_fill(struct b43_wldev *dev, struct lcn40_board *board)
{
	const struct ssb_sprom *sprom = dev->dev->bus_sprom;
	struct lcn40_board pav;
	unsigned int got;
	bool same;

	lcn40_board_defaults(board);
	pav = *board;
	board->chip_rev = dev->dev->chip_rev;
	if (sprom->revision >= 8 && sprom->revision <= 10) {
		board->rssi_smf = sprom->rssismf2g;
		board->rssi_smc = sprom->rssismc2g;
		board->rssi_sav = sprom->rssisav2g;
	}
	got = lcn40_board_extra(dev, board);
	if (sprom->revision != 10)
		board->cck_pwr_offset = LCN40_DEF_CCK_PWR_OFFSET;
	same = board->chip_rev == pav.chip_rev &&
	       board->otp_radio_trim == pav.otp_radio_trim &&
	       board->rssi_smf == pav.rssi_smf &&
	       board->rssi_smc == pav.rssi_smc &&
	       board->rssi_sav == pav.rssi_sav &&
	       board->cck_pwr_offset == pav.cck_pwr_offset &&
	       board->swctrlmap_2g[0] == pav.swctrlmap_2g[0] &&
	       (board->swctrlmap_2g[1] & 0xFFFF) == pav.swctrlmap_2g[1] &&
	       (board->swctrlmap_2g[2] & 0xFFFF) == pav.swctrlmap_2g[2] &&
	       board->swctrlmap_2g[3] == pav.swctrlmap_2g[3] &&
	       board->swctrlmap_2g[4] == pav.swctrlmap_2g[4];
	b43info(dev->wl, "LCN40-PHY: board: chip rev %u, OTP trim %u%s, RSSI %u/%u/%u, cckPwrOffset %d%s, swctrlmap_2g 0x%08X 0x%08X 0x%08X 0x%08X 0x%X (%s)\n",
		board->chip_rev, board->otp_radio_trim,
		got & LCN40_GOT_OTP ? "" : " (not read)",
		board->rssi_smf, board->rssi_smc, board->rssi_sav,
		board->cck_pwr_offset,
		got & LCN40_GOT_SPROM ? "" : " (SPROM words not read)",
		board->swctrlmap_2g[0], board->swctrlmap_2g[1],
		board->swctrlmap_2g[2], board->swctrlmap_2g[3],
		board->swctrlmap_2g[4],
		same ? "= measured" : "differ from measured");
}

/*
 * Load the data file and attach the core the first time it is needed.
 * b43 calls switch_analog() and software_rfkill() before init().
 */
static int b43_phy_lcn40_ready(struct b43_wldev *dev)
{
	struct b43_phy *phy = &dev->phy;
	struct b43_phy_lcn40 *lcn40 = phy->lcn40;
	const struct ssb_sprom *sprom;
	struct lcn40_board board;
	s16 b0, b1, a1;
	int err;

	if (lcn40->core.hw)
		return 0;

	if (!lcn40->data) {
		err = request_firmware(&lcn40->data, LCN40_FW_NAME, dev->dev->dev);
		if (err) {
			b43err(dev->wl, "LCN40-PHY: cannot load %s (%d); extract it with scripts/extraer_phy_lcn40.py\n",
			       LCN40_FW_NAME, err);
			lcn40->data = NULL;
			return err;
		}
		err = lcn40_fw_parse(&lcn40->fw, lcn40->data->data,
				     lcn40->data->size);
		if (err) {
			b43err(dev->wl, "LCN40-PHY: %s is not valid (%d)\n",
			       LCN40_FW_NAME, err);
			release_firmware(lcn40->data);
			lcn40->data = NULL;
			return err;
		}
		b43info(dev->wl, "LCN40-PHY: %s: %u lists, %u tables, %u replays\n",
			LCN40_FW_NAME, lcn40->fw.nlists, lcn40->fw.ntables,
			lcn40->fw.nreplays);
	}

	lcn40->hw.ctx = dev;
	lcn40->hw.phy_read = lcn40_hw_phy_read;
	lcn40->hw.phy_write = lcn40_hw_phy_write;
	lcn40->hw.radio_read = lcn40_hw_radio_read;
	lcn40->hw.radio_write = lcn40_hw_radio_write;
	lcn40->hw.shm_read = lcn40_hw_shm_read;
	lcn40->hw.shm_write = lcn40_hw_shm_write;
	lcn40->hw.dummy_tx = lcn40_hw_dummy_tx;
	lcn40->hw.pmu_pll = lcn40_hw_pmu_pll;
	lcn40->hw.btcx_hold = lcn40_hw_btcx_hold;
	lcn40->hw.delay_us = lcn40_hw_delay;
	lcn40->hw.log = lcn40_hw_log;

	/* Chip, OTP and SPROM values; PA and TX power below. */
	lcn40_board_fill(dev, &board);
	sprom = dev->dev->bus_sprom;
	b0 = sprom->pa0b0;
	b1 = sprom->pa0b1;
	a1 = sprom->pa0b2;
	if (sprom->revision >= 8) {
		board.maxpwr_2g = min_t(u8, sprom->maxpwr_bg, 127);
		board.cck_po = sprom->cck2gpo;
		if (sprom->revision >= 9) {
			/*
			 * The vendor reads cckbw202gpo, legofdmbw202gpo and
			 * mcsbw202gpo (words 160, 162-163 and 178-179);
			 * bcma parses every revision with the rev 8 layout.
			 */
			board.ofdm_po = sprom->ofdm2gpo >> 16 |
					(sprom->ofdm5gpo & 0xFFFF) << 16;
			board.mcs_po = sprom->mcs5gpo[1] |
				       (u32)sprom->mcs5gpo[2] << 16;
		} else {
			board.ofdm_po = sprom->ofdm2gpo;
			board.mcs_po = sprom->mcs2gpo[0] |
				       (u32)sprom->mcs2gpo[1] << 16;
		}
	}
	b43info(dev->wl, "LCN40-PHY: SPROM rev %u: PA %d %d %d (%s), maxpwr %u, CCK 0x%04X, OFDM 0x%08X, MCS 0x%08X\n",
		sprom->revision, b0, b1, a1,
		!b0 ? "absent, measured ones used" :
		b0 == board.pa_b0 && b1 == board.pa_b1 && a1 == board.pa_a1 ?
		"= measured" : "differ from measured",
		board.maxpwr_2g, board.cck_po, board.ofdm_po, board.mcs_po);
	if (b0) {
		board.pa_b0 = b0;
		board.pa_b1 = b1;
		board.pa_a1 = a1;
	}
	err = lcn40_attach(&lcn40->core, &lcn40->hw, &lcn40->fw, &board,
			   phy->rev, phy->radio_ver, phy->radio_rev);
	if (err) {
		b43err(dev->wl, "LCN40-PHY: PHY rev %u / radio 0x%04X rev %u not supported\n",
		       phy->rev, phy->radio_ver, phy->radio_rev);
		lcn40->core.hw = NULL;
		return err;
	}
	lcn40->core.replay_only = modparam_lcn40_replay;
	lcn40->core.verbose = b43_modparam_verbose >= B43_VERBOSITY_DEBUG;
	if (modparam_lcn40_replay)
		b43warn(dev->wl, "LCN40-PHY: diagnosis mode, replaying the vendor's measured writes\n");
	return 0;
}

/**************************************************
 * Basic PHY ops
 **************************************************/

static int b43_phy_lcn40_op_allocate(struct b43_wldev *dev)
{
	struct b43_phy_lcn40 *phy_lcn40;

	phy_lcn40 = kzalloc(sizeof(*phy_lcn40), GFP_KERNEL);
	if (!phy_lcn40)
		return -ENOMEM;
	dev->phy.lcn40 = phy_lcn40;

	return 0;
}

static void b43_phy_lcn40_op_free(struct b43_wldev *dev)
{
	struct b43_phy *phy = &dev->phy;

	if (phy->lcn40)
		release_firmware(phy->lcn40->data);
	kfree(phy->lcn40);
	phy->lcn40 = NULL;
}

/*
 * Called on every core init (and not NULL-checked by b43): reset the
 * runtime state, keep the loaded data file.
 */
static void b43_phy_lcn40_op_prepare_structs(struct b43_wldev *dev)
{
	struct b43_phy_lcn40 *phy_lcn40 = dev->phy.lcn40;

	memset(&phy_lcn40->core, 0, sizeof(phy_lcn40->core));
}

/* Power asked for by mac80211 (user and regulatory), quarter dBm. */
static int lcn40_user_limit(struct b43_wldev *dev)
{
	int dbm = dev->phy.desired_txpower;

	return dbm > 0 && dbm < 32 ? dbm * 4 : 127;
}

static int b43_phy_lcn40_op_init(struct b43_wldev *dev)
{
	struct b43_phy_lcn40 *lcn40 = dev->phy.lcn40;
	unsigned int channel = dev->phy.channel ? dev->phy.channel : 1;
	int err;

	err = b43_phy_lcn40_ready(dev);
	if (err)
		return err;
	lcn40_set_txpower_limit(&lcn40->core, lcn40_user_limit(dev));
	err = lcn40_init(&lcn40->core, channel);
	lcn40->since_cal = 0;
	if (err)
		b43err(dev->wl, "LCN40-PHY: init failed (%d)\n", err);
	else
		b43info(dev->wl, "LCN40-PHY: initialised on channel %u, RC calibration 0x%04X\n",
			channel, lcn40->core.rccal[0]);
	return err;
}

/**************************************************
 * Register access
 **************************************************/

static void b43_phy_lcn40_op_maskset(struct b43_wldev *dev, u16 reg, u16 mask,
				     u16 set)
{
	b43_write16f(dev, B43_MMIO_PHY_CONTROL, reg);
	b43_write16(dev, B43_MMIO_PHY_DATA,
		    (b43_read16(dev, B43_MMIO_PHY_DATA) & mask) | set);
}

/* Core rev 33 uses the 16-bit indirect radio access pair; reads set 0x200. */
static u16 b43_phy_lcn40_op_radio_read(struct b43_wldev *dev, u16 reg)
{
	b43_write16f(dev, B43_MMIO_RADIO24_CONTROL, reg | 0x200);
	return b43_read16(dev, B43_MMIO_RADIO24_DATA);
}

static void b43_phy_lcn40_op_radio_write(struct b43_wldev *dev, u16 reg,
					 u16 value)
{
	b43_write16f(dev, B43_MMIO_RADIO24_CONTROL, reg);
	b43_write16(dev, B43_MMIO_RADIO24_DATA, value);
}

/**************************************************
 * Radio, antenna and channel
 **************************************************/

static void b43_phy_lcn40_op_software_rfkill(struct b43_wldev *dev,
					     bool blocked)
{
	if (b43_phy_lcn40_ready(dev))
		return;
	lcn40_radio(&dev->phy.lcn40->core, !blocked);
}

static void b43_phy_lcn40_op_switch_analog(struct b43_wldev *dev, bool on)
{
	if (b43_phy_lcn40_ready(dev))
		return;
	lcn40_analog(&dev->phy.lcn40->core, on);
}

static void b43_phy_lcn40_op_set_rx_antenna(struct b43_wldev *dev, int antenna)
{
	bool diversity = antenna == B43_ANTENNA_AUTO0 ||
			 antenna == B43_ANTENNA_AUTO1;
	u64 hf;

	if (b43_phy_lcn40_ready(dev))
		return;
	/* Same as the vendor driver: PHY side and microcode host flag. */
	hf = b43_hf_read(dev);
	if (diversity)
		hf |= B43_HF_ANTDIVHELP;
	else
		hf &= ~B43_HF_ANTDIVHELP;
	b43_hf_write(dev, hf);
	lcn40_set_rx_diversity(&dev->phy.lcn40->core, diversity);
}

static int b43_phy_lcn40_op_switch_channel(struct b43_wldev *dev,
					   unsigned int new_channel)
{
	int err;

	if (b43_current_band(dev->wl) != NL80211_BAND_2GHZ)
		return -EINVAL;
	if (new_channel < 1 || new_channel > 14)
		return -EINVAL;

	err = b43_phy_lcn40_ready(dev);
	if (err)
		return err;
	err = lcn40_set_channel(&dev->phy.lcn40->core, new_channel);
	if (err)
		b43err(dev->wl, "LCN40-PHY: channel %u failed (%d)\n",
		       new_channel, err);
	return err;
}

static unsigned int b43_phy_lcn40_op_get_default_chan(struct b43_wldev *dev)
{
	/* The vendor driver also comes up on channel 1. */
	return 1;
}

/**************************************************
 * TX power: the hardware loop aims at the targets per rate; here only a
 * new limit from mac80211 changes them.
 **************************************************/

static enum b43_txpwr_result
b43_phy_lcn40_op_recalc_txpower(struct b43_wldev *dev, bool ignore_tssi)
{
	struct lcn40 *pi = &dev->phy.lcn40->core;

	if (!pi->hw || lcn40_user_limit(dev) == pi->user_limit)
		return B43_TXPWR_RES_DONE;
	return B43_TXPWR_RES_NEED_ADJUST;
}

static void b43_phy_lcn40_op_adjust_txpower(struct b43_wldev *dev)
{
	struct lcn40 *pi = &dev->phy.lcn40->core;

	if (!pi->hw)
		return;
	b43_mac_suspend(dev);
	lcn40_set_txpower_limit(pi, lcn40_user_limit(dev));
	b43_mac_enable(dev);
}

/**************************************************
 * PHY ops struct
 **************************************************/

/*
 * Seconds since the last beacon of our BSS (or since joining it), as the
 * vendor counts it: associated or in an IBSS; 0 otherwise.
 */
static unsigned int b43_phy_lcn40_since_beacon(struct b43_wldev *dev)
{
	struct ieee80211_vif *vif = dev->wl->vif;
	unsigned long t;

	if (!vif ||
	    !((vif->type == NL80211_IFTYPE_STATION && vif->cfg.assoc) ||
	      (vif->type == NL80211_IFTYPE_ADHOC && vif->cfg.ibss_joined)))
		return 0;
	t = (jiffies - READ_ONCE(dev->last_bss_beacon)) / HZ;
	return min_t(unsigned long, t, 255);
}

/*
 * The vendor's watchdog, every second, not while scanning (b43 sets "skip
 * CFP update" during a scan), in its order:
 *  - interference mitigation, with the MAC suspended;
 *  - TX calibration again after a channel change or when the period is
 *    over, with the MAC suspended;
 *  - the core's watchdog: start index of the hardware power control and
 *    temperature.
 */
static void b43_phy_lcn40_op_pwork_1sec(struct b43_wldev *dev)
{
	struct b43_phy_lcn40 *lcn40 = dev->phy.lcn40;
	struct lcn40 *pi = &lcn40->core;
	unsigned int steps;
	bool cal = false;
	char temp[24];
	u8 idx;
	int err;

	if (!pi->hw || pi->replay_only)
		return;
	pi->now++;
	lcn40->since_cal++;
	if (b43_hf_read(dev) & B43_HF_SKCFPUP)
		return;
	steps = pi->aci.steps;
	if (modparam_lcn40_aci) {
		b43_mac_suspend(dev);
		lcn40_aci_update(pi, b43_phy_lcn40_since_beacon(dev));
		b43_mac_enable(dev);
	}
	if (modparam_lcn40_recal &&
	    (pi->channel != pi->cal_channel ||
	     lcn40->since_cal >= modparam_lcn40_recal)) {
		b43_shm_write16(dev, B43_SHM_SHARED, 0x00B8, 10000);
		b43_mac_suspend(dev);
		err = lcn40_txcal(pi);
		b43_mac_enable(dev);
		lcn40->since_cal = 0;
		cal = true;
		if (err)
			b43err(dev->wl, "LCN40-PHY: TX calibration failed (%d)\n",
			       err);
	}
	idx = pi->txpwr_hw_idx;
	lcn40_watchdog(pi);
	/*
	 * Log changes, and the temperature once a minute. Right after a
	 * calibration the power control has no new sample yet: the vendor
	 * reads raw 0 there too, not a temperature.
	 */
	if (!pi->verbose || (idx == pi->txpwr_hw_idx &&
			     steps == pi->aci.steps && pi->now % 60))
		return;
	if (cal)
		snprintf(temp, sizeof(temp), "no new sample");
	else
		snprintf(temp, sizeof(temp), "%d C (raw %d)",
			 lcn40_temperature(pi), pi->temp_raw);
	b43info(dev->wl, "LCN40-PHY: watchdog: %s, HW power control start index %u -> %u, interference mitigation %s (0x472 0x%02X, 0x432 0x%02X, 0xA57 0x%02X%02X)\n",
		temp, idx, pi->txpwr_hw_idx, pi->aci.on ? "on" : "off",
		pi->aci.r472, (u8)pi->aci.r432, pi->aci.a57_hi,
		pi->aci.a57_lo);
}

const struct b43_phy_operations b43_phyops_lcn40 = {
	.allocate		= b43_phy_lcn40_op_allocate,
	.free			= b43_phy_lcn40_op_free,
	.prepare_structs	= b43_phy_lcn40_op_prepare_structs,
	.init			= b43_phy_lcn40_op_init,
	.phy_maskset		= b43_phy_lcn40_op_maskset,
	.radio_read		= b43_phy_lcn40_op_radio_read,
	.radio_write		= b43_phy_lcn40_op_radio_write,
	.software_rfkill	= b43_phy_lcn40_op_software_rfkill,
	.switch_analog		= b43_phy_lcn40_op_switch_analog,
	.switch_channel		= b43_phy_lcn40_op_switch_channel,
	.get_default_chan	= b43_phy_lcn40_op_get_default_chan,
	.set_rx_antenna		= b43_phy_lcn40_op_set_rx_antenna,
	.recalc_txpower		= b43_phy_lcn40_op_recalc_txpower,
	.adjust_txpower		= b43_phy_lcn40_op_adjust_txpower,
	.pwork_1sec		= b43_phy_lcn40_op_pwork_1sec,
};
