/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * LCN40-PHY portable core (BCM43142: PHY rev 3, radio 2065, 2.4 GHz).
 *
 * Written from the project's prose specifications (specs/phy-init.md,
 * specs/chanspec.md, specs/acceso-registros.md), not from vendor code.
 * Vendor register lists and tables are NOT part of this code: they are
 * loaded at run time from a private firmware file extracted locally from
 * the vendor driver (scripts/extraer_phy_lcn40.py), like b43's initvals.
 */
#ifndef LCN40_H_
#define LCN40_H_

#include "lcn40_port.h"

/* Hardware access supplied by the host driver (b43, verifier, macOS...). */
struct lcn40_hw {
	void *ctx;
	u16 (*phy_read)(void *ctx, u16 reg);
	void (*phy_write)(void *ctx, u16 reg, u16 val);
	/* Plain radio register numbers; the host adds any read flag. */
	u16 (*radio_read)(void *ctx, u16 reg);
	void (*radio_write)(void *ctx, u16 reg, u16 val);
	/* Shared memory with the microcode, 16-bit words, byte offset. */
	u16 (*shm_read)(void *ctx, u16 offset);
	void (*shm_write)(void *ctx, u16 offset, u16 val);
	/*
	 * Optional: send one OFDM dummy frame with Bluetooth coexistence held
	 * off (the PHY measures the idle TSSI during it).
	 */
	void (*dummy_tx)(void *ctx);
	/*
	 * Optional: PMU PLL control register <reg> = (old & ~mask) | set,
	 * then request the PLL update.
	 */
	void (*pmu_pll)(void *ctx, u32 reg, u32 mask, u32 set);
	/* Optional: hold Bluetooth off the shared antenna, or release it. */
	void (*btcx_hold)(void *ctx, bool hold);
	/* May sleep for long waits. */
	void (*delay_us)(void *ctx, unsigned int us);
	/* Optional: progress and error messages. */
	void (*log)(void *ctx, const char *msg);
};

/* Firmware file format (our own; see scripts/extraer_phy_lcn40.py). */
#define LCN40_FW_MAGIC		"L40F"
#define LCN40_FW_VERSION	1
enum lcn40_fw_type {
	LCN40_FW_LIST		= 1,	/* u32 key, u16 words */
	LCN40_FW_TABLE		= 2,	/* u16 id, u16 width, u32 offset, u32 n, values */
	LCN40_FW_RADIO_DEF	= 3,	/* u16 (address, value) pairs */
	LCN40_FW_CHANNELS	= 4,	/* 12-byte channel entries */
	LCN40_FW_BYTES		= 5,	/* u32 key, raw bytes */
	LCN40_FW_REPLAY		= 7,	/* u32 key, 4-byte operations */
};

/*
 * Keys of the register lists: offset of the list in .rodata of
 * wl.o 6.30.223.271 (the only version the extractor accepts).
 * The step numbers refer to specs/phy-init.md and specs/chanspec.md.
 */
enum lcn40_list_key {
	LCN40_L_RADIO_ON	= 0x2d5420,	/* switch_radio, on */
	LCN40_L_RADIO_OFF	= 0x2d53e0,	/* switch_radio, off */
	LCN40_L_INIT_A		= 0x2d6670,	/* init 4.1 (50 words) */
	LCN40_L_INIT_B		= 0x2d6650,	/* init 4.3 (14 words) */
	LCN40_L_INIT_C		= 0x2d65c0,	/* init 4.6 (15 words) */
	LCN40_L_RCCAL_1		= 0x2d67a0,	/* init 11, before measurement 1 */
	LCN40_L_RCCAL_2		= 0x2d6780,	/* init 11, before measurement 2 */
	LCN40_L_RCCAL_3		= 0x2d6760,	/* init 11, before measurement 3 */
	LCN40_L_RCCAL_END	= 0x2d6740,	/* init 11, restore */
	LCN40_L_INIT_END	= 0x2d6430,	/* init 15 */
	LCN40_L_SEQ_S		= 0x2d2840,	/* chanspec 4, 6, 12 */
	LCN40_L_PLL_START	= 0x2d54e0,	/* chanspec 5.11 */
	LCN40_L_TWEAK_A		= 0x2d5cb0,	/* chanspec 8 (12 words) */
	LCN40_L_TWEAK_B		= 0x2d5c80,	/* chanspec 8, rev 1/3 (24 words) */
	LCN40_L_TXFILT		= 0x2d2b30,	/* chanspec 8, after each TX filter */
	LCN40_L_AFE_A		= 0x2d5e00,	/* chanspec 9 (20 words) */
	LCN40_L_AFE_B		= 0x2d5da0,	/* chanspec 9, rev 1/3 (48 words) */
	LCN40_L_AFE_C		= 0x2d5eb0,	/* chanspec 9 (9 words) */
	LCN40_L_AFE_D20		= 0x2d5e90,	/* chanspec 9, 20 MHz (14 words) */
	LCN40_L_AFE_D40		= 0x2d5e70,	/* chanspec 9, 40 MHz (13 words) */
	LCN40_L_AFE_E		= 0x2d5e50,	/* chanspec 9 (13 words) */
	LCN40_L_AFE_F		= 0x2d5e30,	/* chanspec 9 (13 words) */
	LCN40_L_REV3_A		= 0x2d6030,	/* chanspec 12 (31 words) */
	LCN40_L_REV3_B		= 0x2d6010,	/* chanspec 12 (15 words) */
	LCN40_L_REV3_C		= 0x2d5ff0,	/* chanspec 12 (15 words) */
	LCN40_L_CHAN_END	= 0x2d5440,	/* chanspec 15 (28 words) */
	LCN40_L_TSSI_MUX	= 0x2d3340,	/* init 12: TSSI input selection */
	LCN40_L_TSSI_A		= 0x2d32f0,	/* init 12: TSSI setup */
	LCN40_L_TSSI_B		= 0x2d32b0,
	LCN40_L_TSSI_C		= 0x2d3290,
	LCN40_L_TSSI_D		= 0x2d31f0,	/* TSSI setup, 2.4 GHz */
	LCN40_L_TSSI_E		= 0x2d31d0,
	LCN40_L_TSSI_F		= 0x2d3180,	/* TSSI setup, rev < 4 */
	LCN40_L_TSSI_G		= 0x2d3360,
	LCN40_L_IDLE_TSSI	= 0x2d3380,	/* init 12: before the dummy frame */
	LCN40_L_TEMP_A		= 0x2d3ab0,	/* temperature measurement */
	LCN40_L_TEMP_B		= 0x2d3a60,
	LCN40_L_TEMP_C		= 0x2d3a30,
	LCN40_L_PWRCTL_END	= 0x2d33d0,	/* init 12: after the TSSI table */
	LCN40_L_IQLO_A		= 0x2d34c0,	/* TX IQ/LO calibration setup */
	LCN40_L_IQLO_B		= 0x2d3620,
	LCN40_L_IQLO_C		= 0x2d35b0,
	LCN40_L_IQLO_D		= 0x2d3590,	/* 2.4 GHz */
	LCN40_L_IQLO_E		= 0x2d3570,
	LCN40_L_IQLO_END	= 0x2d3660,
	LCN40_L_TONE_STOP	= 0x2d3120,
	LCN40_L_PAPD_A		= 0x2d2a70,	/* PA predistortion calibration */
	LCN40_L_PAPD_B		= 0x2d2b70,	/* 2.4 GHz */
	LCN40_L_PAPD_C		= 0x2d2a50,
	LCN40_L_PAPD_D		= 0x2d2e40,	/* 2.4 GHz */
	LCN40_L_PAPD_E		= 0x2d2da0,
	LCN40_L_PAPD_F		= 0x2d2d30,	/* 2.4 GHz */
	LCN40_L_PAPD_G		= 0x2d2d00,
	LCN40_L_PAPD_H		= 0x2d2bb0,
	LCN40_L_PAPD_I		= 0x2d2b90,
	LCN40_L_PAPD_J		= 0x2d2a30,
	LCN40_L_PAPD_RUN_A	= 0x2d3090,	/* PAPD engine run */
	LCN40_L_PAPD_RUN_B	= 0x2d3070,
	LCN40_L_PAPD_RUN_C	= 0x2d3050,
	LCN40_L_CHANNEL		= 0x10000,	/* + channel: chanspec 5.13 lists */
};

/* Keys of the named byte blobs (LCN40_FW_BYTES). */
enum lcn40_blob_key {
	LCN40_B_TXFILT_CCK	= 1,	/* 36-byte entries: u16 id, 16 coefficients */
	LCN40_B_TXFILT_OFDM	= 2,
	LCN40_B_TXFILT_OFDM40	= 3,
	LCN40_B_TX_GAINTABLE	= 4,
	LCN40_B_RSSI_GAIN_OFFS	= 5,
	LCN40_B_REV3_8BIT_20	= 6,	/* chanspec 12: 9 values for PHY 0x5E0-0x5E4 */
	LCN40_B_REV3_7BIT_20	= 7,	/* chanspec 12: 9 values for PHY 0x5E5-0x5E9 */
	LCN40_B_REV3_8BIT_40	= 8,
	LCN40_B_REV3_7BIT_40	= 9,
	LCN40_B_TXFILT_REGS_CCK	= 10,	/* 17 PHY register numbers per filter type */
	LCN40_B_TXFILT_REGS_OFDM = 11,
	LCN40_B_TXFILT_REGS_OFDM40 = 12,
	LCN40_B_IQLO_RADIO	= 13,	/* 25 radio registers saved by the IQ/LO cal */
	LCN40_B_IQLO_CMD_A	= 14,	/* IQ/LO engine tables: 20 u16 at table 0, 0x00 */
	LCN40_B_IQLO_CMD_B	= 15,	/* and 20 u16 at 0x20 */
	LCN40_B_PAPD_FILT_REGS	= 16,	/* 17 PHY registers saved by the PAPD cal */
	LCN40_B_PAPD_PHY_REGS	= 17,	/* 22 PHY registers */
	LCN40_B_PAPD_RADIO_REGS	= 18,	/* 19 radio registers (2.4 GHz) */
	LCN40_B_PAPD_TONE	= 19,	/* 8 u32 samples for table 21 */
	/*
	 * Board data: the regulatory TX power limits the vendor applies on
	 * the HP Pavilion 14-al001la, rebuilt from its trace. Per channel
	 * (+ channel) 20 s8 limits in quarter dBm: 4 DSSS, 8 OFDM, 8 MCS.
	 */
	LCN40_B_TXPWR_LIMIT	= 0x31000,
};

/*
 * Keys of the replays (LCN40_FW_REPLAY): register writes measured in a
 * trace of the vendor driver on the HP Pavilion 14-al001la. They are
 * either a diagnosis tool (full init, per-channel) or stand-ins for
 * steps whose specification is still pending (to be replaced).
 */
enum lcn40_replay_key {
	LCN40_R_INIT_ALL	= 0x20001,	/* whole vendor init (diagnosis) */
	LCN40_R_CHANNEL		= 0x21000,	/* + channel (diagnosis) */
};

#define LCN40_FW_MAX_LISTS	192
#define LCN40_FW_MAX_TABLES	24
#define LCN40_FW_MAX_BLOBS	40
#define LCN40_FW_MAX_REPLAYS	24

struct lcn40_fw_list {
	u32 key;
	const u8 *words;	/* little-endian u16 */
	unsigned int nwords;
};

struct lcn40_fw_table {
	u16 id, width;
	u32 offset, count;
	const u8 *values;
};

struct lcn40_fw_blob {
	u32 key;
	const u8 *data;
	unsigned int len;	/* bytes (blobs) or operations (replays) */
};

struct lcn40_fw {
	struct lcn40_fw_list lists[LCN40_FW_MAX_LISTS];
	unsigned int nlists;
	struct lcn40_fw_table tables[LCN40_FW_MAX_TABLES];
	unsigned int ntables;
	struct lcn40_fw_blob blobs[LCN40_FW_MAX_BLOBS];
	unsigned int nblobs;
	struct lcn40_fw_blob replays[LCN40_FW_MAX_REPLAYS];
	unsigned int nreplays;
	const u8 *radio_def;	/* u16 pairs */
	unsigned int radio_def_n;
	const u8 *channels;	/* 12-byte entries */
	unsigned int nchannels;
};

/*
 * Board and chip data (specs/phy-init.md, "Valores de placa"). The host
 * fills it from the chip, its OTP and the SPROM; lcn40_board_defaults()
 * gives the values of the HP Pavilion 14-al001la, the only board tested.
 * What the vendor takes from variables that a SPROM board does not carry
 * (NVRAM only) is a constant of the core, not board data.
 */
struct lcn40_board {
	/* Chip */
	u32 xtal_hz;		/* crystal, Hz */
	u16 chip_id;		/* 0xA886 = BCM43142 */
	u8 chip_rev;		/* chip revision (0 selects other settings) */
	u8 otp_radio_trim;	/* OTP word 0x10 bits 0-3 (0: none) */
	bool rx_diversity;	/* RX antenna diversity enabled (host) */
	/* SPROM: PA parameters pa0b0-pa0b2 (TX power control, init 12) */
	s16 pa_b0, pa_b1, pa_a1;
	/* SPROM: rssismf2g, rssismc2g, rssisav2g (TSSI averaging) */
	u8 rssi_smf, rssi_smc, rssi_sav;
	/* SPROM rev 10: cckPwrOffset (word 218) */
	s16 cck_pwr_offset;
	/* SPROM rev 10: swctrlmap_2g as stored (words 220-228) */
	u32 swctrlmap_2g[5];
	bool ext_lna_2g;	/* board flag (probably external LNA, 2.4 GHz) */
	bool papd;		/* PA predistortion calibration (mode 2) */
	/*
	 * TX power limits of the SPROM (quarter dBm): maximum, and per rate
	 * 2 x one nibble less (cck_po: 4 DSSS, ofdm_po: 8 OFDM, mcs_po:
	 * 8 MCS, lowest nibble first). Then a board backoff for all rates.
	 */
	u8 maxpwr_2g;
	u16 cck_po;
	u32 ofdm_po, mcs_po;
	u8 txpwr_backoff;
};

struct lcn40 {
	const struct lcn40_hw *hw;
	const struct lcn40_fw *fw;
	struct lcn40_board board;
	u8 phy_rev;
	u16 radio_id, radio_rev;

	bool replay_only;	/* diagnosis: replay the vendor's writes */
	unsigned int channel;	/* current channel, 0 = none */
	u16 rccal[7];		/* PHY 0x933-0x937, 0x53C, 0x53D */
	u8 txpwr_index;		/* TX power index set by software */
	bool txpwr_ready;	/* TX power target known (after the init) */
	u8 user_limit;		/* power asked for, quarter dBm (127: none) */
	s8 txpwr_rate[20];	/* last targets per rate, quarter dBm */
	u8 txpwr_4a7;		/* last PHY 0x4A7 (reference target) */
	u32 now;		/* seconds, set by the host's watchdog */
	struct lcn40_aci {	/* interference mitigation (0xA886) */
		bool on;		/* active */
		bool hit;		/* interference in the last pass (on) */
		u16 glitch, badplcp;	/* microcode counters, last pass */
		u32 last;		/* when the state was last confirmed */
		u8 r472, a57_lo, a57_hi;	/* current register values */
		s8 r432;
		unsigned int steps;	/* register updates since the init */
	} aci;
	u8 txpwr_hw_idx;	/* start index of the HW power control */
	u16 tssi_tx_cnt;	/* microcode TX frames at its last update */
	s16 temp_prev;		/* last temperature of chanspec 13, degrees C */
	s16 temp_raw;		/* last temperature measurement (raw) */
	u32 tbuf[256];		/* scratch for table blocks */
	/* TX calibration results, restored on each channel */
	u16 idle_tssi;		/* last idle TSSI estimate */
	bool idle_tssi_valid;	/* a valid one was read since attach */
	unsigned int cal_channel;	/* channel of the last TX calibration */
	bool verbose;		/* log the calibration results */
	struct lcn40_txcal {
		bool valid;
		u16 iq_a, iq_b;		/* IQ correction (table 0, 0x50-0x51) */
		u16 lo;			/* LO correction (table 0, 0x55) */
		s8 radio_lo[4];		/* Radio 0x5C-0x5F (signed offsets) */
		u16 iqlo_645, iqlo_646;	/* PHY 0x645-0x64A, bits 0-9 */
		bool papd;		/* PA predistortion calibrated */
		u32 papd_tbl[64];	/* table 24, 0x00-0x3F */
		u16 papd_regs[7];	/* PHY 0x671, 673, 674, 675, 679, 676, 6DA */
		u8 papd_index;		/* last PAPD run: TX power index, */
		u8 papd_gain;		/* loopback gain (0-9), */
		u16 papd_mag;		/* |table 24 entry 0x3F| */
		u8 papd_runs, papd_timeouts;
	} txcal;
	int error;		/* first error seen (negative errno) */
};

/* cckPwrOffset when the SPROM does not have it (the vendor's default) */
#define LCN40_DEF_CCK_PWR_OFFSET	10

int lcn40_fw_parse(struct lcn40_fw *fw, const u8 *data, unsigned int len);

void lcn40_board_defaults(struct lcn40_board *board);
int lcn40_attach(struct lcn40 *pi, const struct lcn40_hw *hw,
		 const struct lcn40_fw *fw, const struct lcn40_board *board,
		 u8 phy_rev, u16 radio_id, u16 radio_rev);
void lcn40_analog(struct lcn40 *pi, bool on);
void lcn40_radio(struct lcn40 *pi, bool on);
int lcn40_init(struct lcn40 *pi, unsigned int channel);
int lcn40_set_channel(struct lcn40 *pi, unsigned int channel);
int lcn40_txcal(struct lcn40 *pi);
void lcn40_set_txpower_limit(struct lcn40 *pi, int qdbm);
void lcn40_set_rx_diversity(struct lcn40 *pi, bool on);
void lcn40_aci_update(struct lcn40 *pi, unsigned int since_beacon);
void lcn40_watchdog(struct lcn40 *pi);
int lcn40_temperature(const struct lcn40 *pi);

/* Exposed for the verifier. */
int lcn40_list(struct lcn40 *pi, u32 key);
int lcn40_replay(struct lcn40 *pi, u32 key);

#endif /* LCN40_H_ */
