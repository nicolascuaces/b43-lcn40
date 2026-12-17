// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * LCN40-PHY portable core: radio on/off, PHY init, RC calibration and
 * channel switch for PHY rev 3 / radio 2065 in the 2.4 GHz band, 20 MHz.
 *
 * Every step follows the numbering of specs/phy-init.md ("init N") and
 * specs/chanspec.md ("chanspec N"). Register lists, tables and other vendor
 * data come from the private firmware file (lcn40_fw.c); this file only
 * holds the sequence and the formulas described in the specifications.
 *
 * Not done yet (F4a scope): TX calibrations, temperature compensation,
 * noise measurement, 40 MHz and 5 GHz. A few init steps whose
 * specification is pending are replaced by measured replays
 * (LCN40_R_* keys); each one is marked "stand-in".
 */
#include "lcn40.h"

#define TBL_ADDR	0x455	/* table id << 10 | offset */
#define TBL_DATA_LO	0x456	/* low 16 bits; writing it stores the entry */
#define TBL_DATA_HI	0x457	/* high 16 bits of 32-bit tables, written first */

#define RCCAL_POLLS	10000	/* x 10 us: 100 ms (normal: < 1 ms) */

/*
 * Defaults the vendor uses for variables that only NVRAM text files carry
 * (a board with a SPROM never has them). specs/phy-init.md, "Valores de
 * placa".
 */
#define DEF_INITXIDX_2G		90	/* first index of the HW power control */
#define DEF_CCK_FILTER		0x15	/* TX digital filter ids (chanspec 8) */
#define DEF_OFDM_FILTER		2
#define DEF_NOISE_HIGH_GAIN_2G	70	/* PHY 0x472 bits 0-7 (init 6) */
#define DEF_NOISE_CAL_PO_2G	(-3)	/* RX gain base offset (chanspec 13) */
#define DEF_NOISE_LOG_NSAMPS	6	/* microcode noise estimate (init 16) */
#define DEF_NOISE_IQEST_EN	1
#define DEF_RSSI_IQEST_EN	0
#define DEF_STARTDIQ_2G		0x0A0A	/* IQ/LO cal: start of the LO result */
#define DEF_PAPD_INDEX_2G	0x2D	/* PAPD mode 2: start TX power index */
#define DEF_RADIO_TRIM		10	/* Radio 0x02 bits 4-7 without OTP value */
#define DEF_TEMP_MULT		189	/* temperature in degrees C: */
#define DEF_TEMP_ADD		26836	/* (raw * mult + add) >> q, rounded */
#define DEF_TEMP_Q		8
#define DEF_TEMP_OFFSET_2G	0	/* added before the RX gain bands */
#define DEF_TEMPCALADJ_2G	0x3FEFB	/* RX gain offsets: cold, cool, hot */
#define TEMP_PREV_INIT		25	/* degrees C before the first reading */

/**************************************************
 * Register access
 **************************************************/

static void lcn40_log(struct lcn40 *pi, const char *msg)
{
	if (pi->hw->log)
		pi->hw->log(pi->hw->ctx, msg);
}

static LCN40_PRINTF(2, 3) void lcn40_logf(struct lcn40 *pi, const char *fmt, ...)
{
	char buf[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	lcn40_log(pi, buf);
}

static void lcn40_fail(struct lcn40 *pi, int err, const char *msg)
{
	if (!pi->error)
		pi->error = err;
	lcn40_log(pi, msg);
}

static u16 phy_read(struct lcn40 *pi, u16 reg)
{
	return pi->hw->phy_read(pi->hw->ctx, reg);
}

static void phy_write(struct lcn40 *pi, u16 reg, u16 val)
{
	pi->hw->phy_write(pi->hw->ctx, reg, val);
}

static void phy_mod(struct lcn40 *pi, u16 reg, u16 mask, u16 val)
{
	phy_write(pi, reg, (phy_read(pi, reg) & ~mask) | (val & mask));
}

static void phy_and(struct lcn40 *pi, u16 reg, u16 val)
{
	phy_write(pi, reg, phy_read(pi, reg) & val);
}

static void phy_or(struct lcn40 *pi, u16 reg, u16 val)
{
	phy_write(pi, reg, phy_read(pi, reg) | val);
}

static u16 radio_read(struct lcn40 *pi, u16 reg)
{
	return pi->hw->radio_read(pi->hw->ctx, reg);
}

static void radio_write(struct lcn40 *pi, u16 reg, u16 val)
{
	pi->hw->radio_write(pi->hw->ctx, reg, val);
}

static void radio_mod(struct lcn40 *pi, u16 reg, u16 mask, u16 val)
{
	radio_write(pi, reg, (radio_read(pi, reg) & ~mask) | (val & mask));
}

static void radio_and(struct lcn40 *pi, u16 reg, u16 val)
{
	radio_write(pi, reg, radio_read(pi, reg) & val);
}

static void radio_or(struct lcn40 *pi, u16 reg, u16 val)
{
	radio_write(pi, reg, radio_read(pi, reg) | val);
}

static void delay_us(struct lcn40 *pi, unsigned int us)
{
	pi->hw->delay_us(pi->hw->ctx, us);
}

/* PHY tables: values are little-endian, 1, 2 or 4 bytes each. */
static void table_write(struct lcn40 *pi, u16 id, u16 width, u32 offset,
			u32 count, const u8 *values)
{
	u32 i;

	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	for (i = 0; i < count; i++) {
		switch (width) {
		case 8:
			phy_write(pi, TBL_DATA_LO, values[i]);
			break;
		case 16:
			phy_write(pi, TBL_DATA_LO, lcn40_le16(values + 2 * i));
			break;
		default:
			phy_write(pi, TBL_DATA_HI, lcn40_le16(values + 4 * i + 2));
			phy_write(pi, TBL_DATA_LO, lcn40_le16(values + 4 * i));
			break;
		}
	}
}

static void table_write16(struct lcn40 *pi, u16 id, u32 offset, u16 val)
{
	u8 v[2] = { val & 0xFF, val >> 8 };

	table_write(pi, id, 16, offset, 1, v);
}

static void table_write32(struct lcn40 *pi, u16 id, u32 offset, u32 count,
			  const u32 *v)
{
	u32 i;

	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	for (i = 0; i < count; i++) {
		phy_write(pi, TBL_DATA_HI, v[i] >> 16);
		phy_write(pi, TBL_DATA_LO, v[i] & 0xFFFF);
	}
}

/* A block of 32-bit entries: one address, then low and high halves. */
static void table_read32_block(struct lcn40 *pi, u16 id, u32 offset,
			       u32 count, u32 *v)
{
	u32 i, lo;

	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	for (i = 0; i < count; i++) {
		lo = phy_read(pi, TBL_DATA_LO);
		v[i] = (u32)phy_read(pi, TBL_DATA_HI) << 16 | lo;
	}
}

/**************************************************
 * Data from the firmware file
 **************************************************/

static const struct lcn40_fw_list *find_list(struct lcn40 *pi, u32 key)
{
	unsigned int i;

	for (i = 0; i < pi->fw->nlists; i++)
		if (pi->fw->lists[i].key == key)
			return &pi->fw->lists[i];
	return NULL;
}

static const struct lcn40_fw_blob *find_blob(struct lcn40 *pi, u32 key,
					     unsigned int min_len)
{
	unsigned int i;

	for (i = 0; i < pi->fw->nblobs; i++)
		if (pi->fw->blobs[i].key == key) {
			if (pi->fw->blobs[i].len < min_len)
				break;
			return &pi->fw->blobs[i];
		}
	lcn40_fail(pi, -ENOENT, "LCN40: data block missing in firmware file");
	return NULL;
}

/*
 * Register list (specs/acceso-registros.md): an operation word (bits
 * 13-15), a register word (13 low bits) and one value, or mask and value
 * for "modify". Operations 0-3 act on the PHY, 4-7 on the radio.
 */
static int apply_list(struct lcn40 *pi, const u8 *w, unsigned int n)
{
	unsigned int i = 0;

	while (i < n) {
		unsigned int op, nval;
		u16 reg, a, b;

		if (n - i < 3)
			return -EINVAL;
		op = lcn40_le16(w + 2 * i) >> 13;
		reg = lcn40_le16(w + 2 * (i + 1)) & 0x1FFF;
		nval = (op & 3) == 0 ? 2 : 1;
		if (n - i < 2 + nval)
			return -EINVAL;
		a = lcn40_le16(w + 2 * (i + 2));
		b = nval == 2 ? lcn40_le16(w + 2 * (i + 3)) : 0;

		switch (op) {
		case 0: phy_mod(pi, reg, a, b); break;
		case 1: phy_and(pi, reg, a); break;
		case 2: phy_write(pi, reg, a); break;
		case 3: phy_or(pi, reg, a); break;
		case 4: radio_mod(pi, reg, a, b); break;
		case 5: radio_and(pi, reg, a); break;
		case 6: radio_write(pi, reg, a); break;
		default: radio_or(pi, reg, a); break;
		}
		i += 2 + nval;
	}
	return 0;
}

int lcn40_list(struct lcn40 *pi, u32 key)
{
	const struct lcn40_fw_list *l = find_list(pi, key);

	if (!l) {
		lcn40_fail(pi, -ENOENT, "LCN40: register list missing in firmware file");
		return -ENOENT;
	}
	if (apply_list(pi, l->words, l->nwords)) {
		lcn40_fail(pi, -EINVAL, "LCN40: malformed register list");
		return -EINVAL;
	}
	return 0;
}

/*
 * Replay of measured writes (LCN40_FW_REPLAY): u16 command, u16 value.
 * Command bits 12-15: 0 PHY write, 1 PHY read (table pointer side effect),
 * 2 radio write, 3 wait <value> us, 4 shared memory write; bits 0-11:
 * register or SHM byte offset.
 */
int lcn40_replay(struct lcn40 *pi, u32 key)
{
	const struct lcn40_fw_blob *r = NULL;
	unsigned int i;

	for (i = 0; i < pi->fw->nreplays; i++)
		if (pi->fw->replays[i].key == key)
			r = &pi->fw->replays[i];
	if (!r) {
		lcn40_fail(pi, -ENOENT, "LCN40: replay missing in firmware file");
		return -ENOENT;
	}
	for (i = 0; i < r->len; i++) {
		u16 cmd = lcn40_le16(r->data + 4 * i);
		u16 val = lcn40_le16(r->data + 4 * i + 2);
		u16 reg = cmd & 0xFFF;

		switch (cmd >> 12) {
		case 0: phy_write(pi, reg, val); break;
		case 1: phy_read(pi, reg); break;
		case 2: radio_write(pi, reg, val); break;
		case 3: delay_us(pi, val); break;
		case 4: pi->hw->shm_write(pi->hw->ctx, reg, val); break;
		default:
			lcn40_fail(pi, -EINVAL, "LCN40: bad replay operation");
			return -EINVAL;
		}
	}
	return 0;
}

/**************************************************
 * Attach, board data
 **************************************************/

/*
 * The HP Pavilion 14-al001la. Read on it (bcma, b43): chip rev 1, PA and
 * TX power. Rebuilt from the trace carga1 of the vendor driver, because
 * bcma does not keep them: the OTP nibble (Radio 0x02), the RSSI values
 * (PHY 0x4DB), cckPwrOffset (PHY 0x4D0 = -44 with the vendor's -28 x 2)
 * and swctrlmap_2g (table 15; only the low half of words 1-2 is used).
 */
void lcn40_board_defaults(struct lcn40_board *b)
{
	memset(b, 0, sizeof(*b));
	b->xtal_hz = 20000000;
	b->chip_id = 0xA886;
	b->chip_rev = 1;
	b->otp_radio_trim = 0xC;
	b->rx_diversity = true;
	b->pa_b0 = 6084;
	b->pa_b1 = -664;
	b->pa_a1 = -73;
	b->rssi_smf = 8;
	b->rssi_smc = 8;
	b->rssi_sav = 2;
	b->cck_pwr_offset = 12;
	b->swctrlmap_2g[0] = 0x04000400;
	b->swctrlmap_2g[1] = 0x0C08;
	b->swctrlmap_2g[2] = 0x0400;
	b->swctrlmap_2g[3] = 0;
	b->swctrlmap_2g[4] = 0x2FF;
	b->papd = true;
	/* TX power of the Pavilion's SPROM (rev 10) and the vendor's backoff */
	b->maxpwr_2g = 72;
	b->cck_po = 0;
	b->ofdm_po = 0x86444444;
	b->mcs_po = 0xB8644444;
	b->txpwr_backoff = 4;
}

/*
 * cckPwrIdxCorr: the vendor fixes it at -28 on the 0xA886 (the variable
 * would come from NVRAM elsewhere).
 */
static s32 cck_idx_corr(const struct lcn40 *pi)
{
	return pi->board.chip_id == 0xA886 ? -28 : 0;
}

/* PHY 0x4D0 bits 6-14: CCK power offset of the power control. */
static u16 pwrctl_4d0(const struct lcn40 *pi)
{
	return (2 * cck_idx_corr(pi) + pi->board.cck_pwr_offset) & 0x1FF;
}

/* PHY 0x4DB/0x4DC/0x40A bits 0-9 and 12-14: TSSI averaging. */
static u16 tssi_ctl(const struct lcn40 *pi)
{
	const struct lcn40_board *b = &pi->board;

	return b->rssi_sav << 12 | b->rssi_smc << 4 | b->rssi_smf;
}

/* Radio 0x02 bits 4-7 at the radio init: the chip's OTP nibble. */
static u8 radio_trim(const struct lcn40 *pi)
{
	return pi->board.otp_radio_trim ? pi->board.otp_radio_trim :
	       DEF_RADIO_TRIM;
}

int lcn40_attach(struct lcn40 *pi, const struct lcn40_hw *hw,
		 const struct lcn40_fw *fw, const struct lcn40_board *board,
		 u8 phy_rev, u16 radio_id, u16 radio_rev)
{
	memset(pi, 0, sizeof(*pi));
	pi->hw = hw;
	pi->fw = fw;
	pi->board = *board;
	pi->phy_rev = phy_rev;
	pi->radio_id = radio_id;
	pi->radio_rev = radio_rev;
	pi->user_limit = 127;	/* no limit */
	pi->txpwr_hw_idx = DEF_INITXIDX_2G;
	pi->temp_prev = TEMP_PREV_INIT;
	/* Only the combination of the BCM43142 is described so far. */
	if (phy_rev != 3 || radio_id != 0x2065 || radio_rev == 2)
		return -ENODEV;
	return 0;
}

/**************************************************
 * Radio on/off (specs/phy-init.md, "Encendido")
 **************************************************/

/* Analog front end ("anacore"; b43: switch_analog). */
void lcn40_analog(struct lcn40 *pi, bool on)
{
	if (pi->phy_rev <= 5)
		phy_or(pi, 0x44A, 0x47);
	if (on) {
		phy_and(pi, 0x577, 0xFBFE);
	} else {
		phy_and(pi, 0x576, 0xBFE0);
		phy_or(pi, 0x577, 0x401);
	}
}

/* Radio power (b43: software_rfkill). */
void lcn40_radio(struct lcn40 *pi, bool on)
{
	if (pi->phy_rev <= 5)
		phy_or(pi, 0x44A, 0x47);
	lcn40_list(pi, on ? LCN40_L_RADIO_ON : LCN40_L_RADIO_OFF);
}

/* RX antenna diversity (only the 0xA886 part is described). */
void lcn40_set_rx_diversity(struct lcn40 *pi, bool on)
{
	pi->board.rx_diversity = on;
	if (on && pi->board.chip_id == 0xA886)
		phy_mod(pi, 0x44C, 0x4, 0x4);
}

/**************************************************
 * RC calibration (init 11)
 **************************************************/

/* Start already requested: wait 50 us and poll Radio 0x14 bit 4. */
static bool rccal_wait(struct lcn40 *pi)
{
	unsigned int i;

	delay_us(pi, 50);
	for (i = 0; i < RCCAL_POLLS; i++) {
		if (radio_read(pi, 0x14) & 0x10)
			break;
		delay_us(pi, 10);
	}
	return radio_read(pi, 0x14) & 0x10;
}

static void rccal(struct lcn40 *pi)
{
	u32 x = pi->board.xtal_hz;
	u16 target, saved40, saved17, a, b, c37, r8, r9, m;
	bool rev_lt4 = pi->phy_rev < 4;

	if (x >= 37400000 - 999 && x <= 37400000 + 999)
		target = rev_lt4 ? 0x164 : 0x16E;
	else if (x >= 20000000 - 999 && x <= 20000000 + 999)
		target = rev_lt4 ? 0xC6 : 0xBE;
	else
		return;	/* other crystals: no RC calibration */

	/* Measurement 1 */
	saved40 = radio_read(pi, 0x40);
	radio_or(pi, 0x11, 0x2);
	saved17 = radio_read(pi, 0x17);
	lcn40_list(pi, LCN40_L_RCCAL_1);
	radio_mod(pi, 0x13, 0x1FFF, target);
	radio_mod(pi, 0x11, 0x18, 0);
	radio_mod(pi, 0x12, 0xFFFD, 0x6355);
	if (rccal_wait(pi)) {
		a = (radio_read(pi, 0x17) >> 8) & 0x1F;
		radio_mod(pi, 0x40, 0x1F, a - 4);
		c37 = a > 0x1D ? 8 : a;
	} else {
		lcn40_log(pi, "LCN40: RC calibration 1 timed out");
		a = (saved17 >> 8) & 0x1F;
		c37 = saved40 & 0x1F;
	}

	/* Measurement 2 */
	saved17 = radio_read(pi, 0x17);
	lcn40_list(pi, LCN40_L_RCCAL_2);
	radio_mod(pi, 0x13, 0x1FFF, target);
	radio_mod(pi, 0x12, 0xFF01, 0x6301);
	if (rccal_wait(pi)) {
		b = radio_read(pi, 0x17) & 0x1F;
	} else {
		lcn40_log(pi, "LCN40: RC calibration 2 timed out");
		b = saved17 & 0x1F;
	}
	radio_read(pi, 0x14);

	/* Measurement 3: its result is not used */
	lcn40_list(pi, LCN40_L_RCCAL_3);
	radio_mod(pi, 0x13, 0x1FFF, target);
	radio_mod(pi, 0x12, 0xFF01, 0x3001);
	if (rccal_wait(pi))
		radio_read(pi, 0x14);
	lcn40_list(pi, LCN40_L_RCCAL_END);

	/* Three 5-bit fields per register */
	pi->rccal[0] = a << 10 | a << 5 | a;		/* 0x933 */
	pi->rccal[1] = pi->rccal[0];			/* 0x934 */
	pi->rccal[2] = b << 10 | a << 5 | a;		/* 0x935 */
	pi->rccal[3] = b << 10 | b << 5 | b;		/* 0x936 */
	pi->rccal[4] = c37 << 5 | c37;			/* 0x937 */
	r8 = b + 0x13;
	r9 = 2 * r8 + 0xE;
	m = (r9 + r8) >> 1;
	pi->rccal[5] = (u16)((((u16)(m - 3)) >> 1) - 8) | (u16)((b + 0xF) << 7);
	pi->rccal[6] = (u16)((r9 - 9) << 7) | (u16)(m - 9);

	phy_write(pi, 0x933, pi->rccal[0]);
	phy_write(pi, 0x934, pi->rccal[1]);
	phy_write(pi, 0x935, pi->rccal[2]);
	phy_write(pi, 0x936, pi->rccal[3]);
	phy_write(pi, 0x937, pi->rccal[4]);
	phy_write(pi, 0x53C, pi->rccal[5]);
	phy_write(pi, 0x53D, pi->rccal[6]);
}

/**************************************************
 * Channel switch (specs/chanspec.md)
 **************************************************/

struct chan_info {
	unsigned int freq;	/* MHz */
	u8 p[12];		/* p[3]..p[11] used */
};

static bool chan_lookup(struct lcn40 *pi, unsigned int channel,
			struct chan_info *ci)
{
	unsigned int i;

	for (i = 0; i < pi->fw->nchannels; i++) {
		const u8 *e = pi->fw->channels + 12 * i;

		if (e[2] == channel) {
			ci->freq = lcn40_le16(e);
			memcpy(ci->p, e, 12);
			return true;
		}
	}
	return false;
}

static u32 div_round(u32 a, u32 b)
{
	return (a + b / 2) / b;
}

/* Fixed-point 12.20 of num / den (num < 2^12 * den). */
static u32 fixp_12_20(u32 num, u32 den, bool round)
{
	u64 v = (u64)num << 20;

	if (round)
		v += den / 2;
	return (u32)lcn40_div64(v, den);
}

/* chanspec 5: synthesizer of the 2065 radio */
static void radio_tune(struct lcn40 *pi, unsigned int channel,
		       const struct chan_info *ci)
{
	u32 xk = pi->board.xtal_hz / 1000;
	u32 xp = pi->board.xtal_hz;	/* no crystal doubler on this board */
	u32 v = 9 * ci->freq;		/* 2.4 GHz */
	u32 n, d, t, q;

	radio_mod(pi, 0x7E, 0x1, 0);					/* 5.1 */
	radio_mod(pi, 0x95, 0xFF, 5);					/* 5.3 */
	n = (4 * xk + 5000) / 10000;					/* 5.4 */
	radio_mod(pi, 0x96, 0xFF00, (n - 1) << 8);
	d = 4 * xk / (n * 1000);					/* 5.5 */
	if ((4 * xk / 1000) % n == 0)
		d--;
	radio_mod(pi, 0x96, 0xFF, d);
	t = ((n * 1000 * (d + 1) * 1024 / xk) * v / 48 + 1024) / 1024 - 1; /* 5.6 */
	radio_mod(pi, 0x93, 0xFFF0, t << 4);
	q = fixp_12_20(10 * v, (xk / 100) * 48, true);		/* 5.7 */
	radio_write(pi, 0x9A, (q >> 20) << 4 | ((q >> 16) & 0xF));
	radio_write(pi, 0x9B, q & 0xFFFF);
	radio_mod(pi, 0x90, 0xE0, 3 << 5);				/* 5.8 */
	q = fixp_12_20(10 * v, (xp / 100000) * 6, false);		/* 5.9 */
	radio_write(pi, 0x84, q & 0xFFFF);
	radio_write(pi, 0x85, (q >> 20) << 4 | ((q >> 16) & 0xF));
	/*
	 * 5.10: fixed loop filter fields. Radio 0x88/0x87 (computed) are
	 * skipped: on the 0xA886 the per-channel list (5.13) sets them.
	 */
	radio_mod(pi, 0x8C, 0x3F, 0x0E);
	radio_mod(pi, 0x8C, 0x3F00, 5 << 8);
	radio_mod(pi, 0x8B, 0x3F, 5);
	radio_mod(pi, 0x8A, 0x1F, 0x1F);
	radio_mod(pi, 0x8A, 0x1F00, 0x1F00);
	radio_mod(pi, 0x89, 0x1F, 0x1F);
	radio_mod(pi, 0x89, 0x1F00, 0x1F00);
	/* 5.11: PLL start */
	lcn40_list(pi, LCN40_L_PLL_START);
	delay_us(pi, 20);
	radio_mod(pi, 0x82, 0x40, 0x40);
	delay_us(pi, 20);
	radio_mod(pi, 0x90, 0x1, 0x1);
	delay_us(pi, 20);
	radio_mod(pi, 0x90, 0x2, 0x2);
	delay_us(pi, 100);
	/* 5.12: per-channel radio parameters */
	radio_mod(pi, 0xC4, 0x400, 0x400);
	radio_mod(pi, 0x9D, 0x3300, ci->p[4] << 12 | ci->p[3] << 8);
	radio_mod(pi, 0x28, 0xFFF, ci->p[6] | ci->p[7] << 4 | ci->p[8] << 8);
	radio_mod(pi, 0x5A, 0xF00, ci->p[9] << 8);
	radio_mod(pi, 0x61, 0x7, ci->p[10]);
	radio_mod(pi, 0x6B, 0x7, ci->p[11]);
	/* 5.13: per-channel list of the 0xA886 (default list otherwise) */
	if (find_list(pi, LCN40_L_CHANNEL + channel))
		lcn40_list(pi, LCN40_L_CHANNEL + channel);
	else
		lcn40_list(pi, LCN40_L_CHANNEL);
	radio_mod(pi, 0x77, 0x0F0F, 0x0606);
	radio_mod(pi, 0x61, 0x7, pi->board.chip_rev ? 5 : 7);	/* 20 MHz */
}

/* chanspec 8: TX digital filter <type> (0 CCK, 1 OFDM, 2 OFDM 40 MHz) */
static void tx_filter(struct lcn40 *pi, unsigned int type, u16 id)
{
	static const u32 coef_key[3] = {
		LCN40_B_TXFILT_CCK, LCN40_B_TXFILT_OFDM, LCN40_B_TXFILT_OFDM40 };
	static const u32 regs_key[3] = {
		LCN40_B_TXFILT_REGS_CCK, LCN40_B_TXFILT_REGS_OFDM,
		LCN40_B_TXFILT_REGS_OFDM40 };
	const struct lcn40_fw_blob *coef = find_blob(pi, coef_key[type], 36);
	const struct lcn40_fw_blob *regs = find_blob(pi, regs_key[type], 32);
	unsigned int e, k;

	if (coef && regs) {
		for (e = 0; e + 36 <= coef->len; e += 36) {
			if (lcn40_le16(coef->data + e) != id)
				continue;
			for (k = 0; k < 16; k++)
				phy_write(pi, lcn40_le16(regs->data + 2 * k),
					  lcn40_le16(coef->data + e + 2 + 2 * k));
			break;
		}
		if (e + 36 > coef->len)
			lcn40_log(pi, "LCN40: TX filter id not found");
	}
	lcn40_list(pi, LCN40_L_TXFILT);
}

/* chanspec 8: base band tweaks */
static void chanspec_tweaks(struct lcn40 *pi, unsigned int channel,
			    const struct chan_info *ci)
{
	u32 f = ci->freq, fs = 1920;

	phy_write(pi, 0x960, (u16)(div_round(fs << 15, f) - 32768));
	phy_write(pi, 0x962, 0);
	phy_write(pi, 0x963, f / gcd(f, fs));
	lcn40_list(pi, LCN40_L_TWEAK_A);
	lcn40_list(pi, LCN40_L_TWEAK_B);			/* rev 1/3 */
	radio_mod(pi, 0x77, 0x0F0F, 0x0404);			/* 20 MHz */
	radio_mod(pi, 0x5A, 0xF000, 0);
	phy_mod(pi, 0x62A, 0xFF, 0x45);
	phy_mod(pi, 0x800, 0xFF, 0x29);
	table_write16(pi, 8, 1, 0xBC);				/* 0xA886 */
	/* rev < 4, normal mode, 20 MHz: gain mode 3 */
	phy_mod(pi, 0x4EB, 0x3F, 3 | 3 << 3);
	phy_mod(pi, 0x4F2, 0x700, 3 << 8);
	if (pi->board.chip_rev) {
		phy_mod(pi, 0x60A, 0x3FF, 0x28);
		table_write16(pi, 8, 5, 4);
		table_write16(pi, 8, 7, 0x10);
	}
	radio_mod(pi, 0xA7, 0x1000, 0);
	tx_filter(pi, 0, channel == 14 ? 0x1F : DEF_CCK_FILTER);
	tx_filter(pi, 1, DEF_OFDM_FILTER);
	tx_filter(pi, 2, 0);
	phy_mod(pi, 0x448, 0x300, 0x200);
	radio_mod(pi, 0xCE, 0x4, 0);				/* 2.4 GHz */
	radio_mod(pi, 0xC9, 0x1, 0);
	radio_mod(pi, 0x58, 0x3700, 0x2300);
	radio_mod(pi, 0x02, 0x2, 0x2);
}

/* chanspec 9: AFE/ADC clocks */
static void afe_clk_setup(struct lcn40 *pi, const struct chan_info *ci)
{
	u32 f = ci->freq;
	u32 fs = f < 3500 ? 1920 : (f < 5321 ? 3840 : 4320);

	phy_mod(pi, 0x6F2, 0x1FFF, fs / gcd(fs, f));
	phy_mod(pi, 0x6F1, 0x7FFF, (u16)((((f << 9) / 15 + 1) >> 1) - 0x8000));
	lcn40_list(pi, LCN40_L_AFE_A);
	lcn40_list(pi, LCN40_L_AFE_B);				/* rev 1/3 */
	phy_mod(pi, 0x573, 0x8, 0x8);
	phy_mod(pi, 0x572, 0xE0, 3 << 5);
	phy_mod(pi, 0x4EB, 0x1C0, 0);				/* 20 MHz */
	phy_mod(pi, 0x570, 0x3000, 2 << 12);
	phy_mod(pi, 0x571, 0x8, 0x8);
	lcn40_list(pi, LCN40_L_AFE_C);
	delay_us(pi, 100);
	phy_mod(pi, 0x576, 0xC00, 0);
	lcn40_list(pi, LCN40_L_AFE_D20);
	lcn40_list(pi, LCN40_L_AFE_E);
	delay_us(pi, 300);
	lcn40_list(pi, LCN40_L_AFE_F);
	delay_us(pi, 100);
	phy_mod(pi, 0x577, 0x80, 0);
	phy_mod(pi, 0x577, 0x41, 0);
	phy_mod(pi, 0x440, 0x1, 0x1);
	radio_mod(pi, 0xC8, 0x10, 0x10);			/* rev != 6 */
	radio_mod(pi, 0x42, 0x200, 0);
	phy_mod(pi, 0x577, 0x100, 0x100);
	phy_mod(pi, 0x576, 0x1000, 0x1000);
}

/* chanspec 12: revision 3 tweaks (20 MHz) */
static void rev3_tweaks(struct lcn40 *pi)
{
	const struct lcn40_fw_blob *v8 = find_blob(pi, LCN40_B_REV3_8BIT_20, 18);
	const struct lcn40_fw_blob *v7 = find_blob(pi, LCN40_B_REV3_7BIT_20, 18);
	unsigned int k;

	lcn40_list(pi, LCN40_L_REV3_A);
	phy_mod(pi, 0xA58, 0x0FF0, 0x280);
	phy_mod(pi, 0x42F, 0x38, 3 << 3);
	phy_mod(pi, 0x5FA, 0xFF, 0x3E);
	phy_write(pi, 0x41F, 0x3F);
	if (!pi->board.rx_diversity)
		phy_mod(pi, 0x471, 0xF, 5);
	lcn40_list(pi, LCN40_L_REV3_B);
	if (v8 && v7) {
		for (k = 0; k < 4; k++)
			phy_mod(pi, 0x5E0 + k, 0xFFFF,
				lcn40_le16(v8->data + 4 * k + 2) << 8 |
				lcn40_le16(v8->data + 4 * k));
		phy_mod(pi, 0x5E4, 0xFF, lcn40_le16(v8->data + 16));
		for (k = 0; k < 4; k++)
			phy_mod(pi, 0x5E5 + k, 0x3FFF,
				lcn40_le16(v7->data + 4 * k + 2) << 7 |
				lcn40_le16(v7->data + 4 * k));
		phy_mod(pi, 0x5E9, 0x7F, lcn40_le16(v7->data + 16));
	}
	lcn40_list(pi, LCN40_L_REV3_C);
	if (!pi->board.chip_rev)
		phy_mod(pi, 0x577, 0x80, 0x80);
	phy_mod(pi, 0xA57, 0xFF00, pi->aci.a57_hi << 8);
	table_write16(pi, 8, 0x3C, 0x14);
	phy_mod(pi, 0xA6D, 0xFF, 0x1B);
	phy_mod(pi, 0x572, 0xE0, 6 << 5);			/* 20 MHz */
	lcn40_list(pi, LCN40_L_SEQ_S);
}

/**************************************************
 * TX power control (specs/potencia-tx.md)
 **************************************************/

/*
 * Table 7 (TX power control) is written with PHY 0x44B bit 3 set, as the
 * vendor does for most accesses to it.
 */
static void txpwr_table_write(struct lcn40 *pi, u32 offset, u32 count,
			      const u8 *values)
{
	u16 save = phy_read(pi, 0x44B);

	phy_or(pi, 0x44B, 0x8);
	table_write(pi, 7, 32, offset, count, values);
	phy_write(pi, 0x44B, save);
}

static void txpwr_table_write32(struct lcn40 *pi, u32 offset, u32 count,
				const u32 *v)
{
	u16 save = phy_read(pi, 0x44B);

	phy_or(pi, 0x44B, 0x8);
	table_write32(pi, 7, offset, count, v);
	phy_write(pi, 0x44B, save);
}

/* One 32-bit entry of a PHY table (low half first, as the vendor reads). */
static u32 table_read32(struct lcn40 *pi, u16 id, u32 offset)
{
	u32 lo;

	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	lo = phy_read(pi, TBL_DATA_LO);
	return (u32)phy_read(pi, TBL_DATA_HI) << 16 | lo;
}

static u16 table_read16(struct lcn40 *pi, u16 id, u32 offset)
{
	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	return phy_read(pi, TBL_DATA_LO);
}

static void table_read16_block(struct lcn40 *pi, u16 id, u32 offset,
			       unsigned int n, u16 *v)
{
	unsigned int i;

	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	for (i = 0; i < n; i++)
		v[i] = phy_read(pi, TBL_DATA_LO);
}

static void table_write16_block(struct lcn40 *pi, u16 id, u32 offset,
				unsigned int n, const u16 *v)
{
	unsigned int i;

	phy_write(pi, TBL_ADDR, (id << 10) | offset);
	for (i = 0; i < n; i++)
		phy_write(pi, TBL_DATA_LO, v[i]);
}

/* Override the TX gain with the PHY's own registers. */
static void tx_gain_override(struct lcn40 *pi, bool on)
{
	phy_mod(pi, 0x4B0, 0x80, on ? 0x80 : 0);
	phy_mod(pi, 0x43B, 0x40, on ? 0x40 : 0);
	phy_mod(pi, 0x575, 0x1000, on ? 0x1000 : 0);
}

struct tx_gains {
	u16 gm, pga, pad, dac;
};

static void tx_gain_get(struct lcn40 *pi, struct tx_gains *g)
{
	u16 r;

	g->dac = (phy_read(pi, 0x439) & 0x380) >> 7;
	r = phy_read(pi, 0x4B5);
	g->gm = r & 0xFF;
	g->pga = r >> 8;
	g->pad = phy_read(pi, 0x4FB) & 0xFF;
}

static void tx_gain_set(struct lcn40 *pi, const struct tx_gains *g)
{
	u16 r = phy_read(pi, 0x4FB);

	phy_mod(pi, 0x4B5, 0xFFFF, g->pga << 8 | g->gm);
	phy_mod(pi, 0x4FB, 0xFFFF, (r & 0xFF00) | g->pad);
	phy_mod(pi, 0x439, 0xFFF, (phy_read(pi, 0x439) & 0xC7F) | (g->dac & 7) << 7);
	tx_gain_override(pi, true);
}

/* Baseband multiplier: table 0 entry 0x57, bits 8-15. */
static u8 bbmult_get(struct lcn40 *pi)
{
	return table_read16(pi, 0, 0x57) >> 8;
}

static void bbmult_set(struct lcn40 *pi, u8 m)
{
	table_write16(pi, 0, 0x57, m << 8);
}

/*
 * Output power, in quarter dBm, for a TSSI reading t: the usual Broadcom
 * fit with the SPROM's PA parameters (as in brcmsmac).
 */
static s32 tssi2dbm(s32 t, s32 a1, s32 b0, s32 b1)
{
	s32 a = 32768 + a1 * t;
	s32 b = 1024 * b0 + 64 * b1 * t;

	return (2 * b + a) / (2 * a);
}

/*
 * TX power per rate (specs/potencia-tx.md, "Cálculo en wl"), in quarter
 * dBm, for the 20 rates of table 7 at 0x340: 4 DSSS, 8 OFDM, 8 MCS.
 */
#define TXPWR_RATES	20
#define TXPWR_FLOOR	(9 * 4)	/* the vendor's lowest target (LCN40) */
#define TXPWR_NO_LIMIT	127

/* SPROM limit of rate i: the maximum less 2 x the rate's nibble. */
static s32 txpwr_srom_limit(const struct lcn40_board *b, unsigned int i)
{
	u32 po = i < 4 ? b->cck_po : i < 12 ? b->ofdm_po : b->mcs_po;
	unsigned int n = i < 4 ? i : i < 12 ? i - 4 : i - 12;

	return b->maxpwr_2g - 2 * (s32)((po >> (4 * n)) & 0xF);
}

/* Regulatory limits of a channel (board data), NULL if there are none. */
static const s8 *txpwr_reg_limits(struct lcn40 *pi, unsigned int channel)
{
	unsigned int i;

	for (i = 0; i < pi->fw->nblobs; i++) {
		const struct lcn40_fw_blob *b = &pi->fw->blobs[i];

		if (b->key == LCN40_B_TXPWR_LIMIT + channel &&
		    b->len >= TXPWR_RATES)
			return (const s8 *)b->data;
	}
	return NULL;
}

/*
 * Bound of the target from the TSSI table: the n-th distinct power,
 * counting from TSSI 0 (upper bound) or from TSSI 127 (lower bound),
 * halved. If there is no n-th one, no bound.
 */
static s32 tssi_bound(const struct lcn40_board *b, bool upper, unsigned int n)
{
	s32 last = upper ? 0x7FFFFFFF : -1, p;
	unsigned int count = 0;
	int t;

	for (t = 0; t < 128; t++) {
		p = tssi2dbm(upper ? t : 127 - t, b->pa_a1, b->pa_b0, b->pa_b1);
		if (upper ? p < last : p > last) {
			if (++count == n)
				return p >> 1;
			last = p;
		}
	}
	return upper ? 0x3FFFFFFF : -1;
}

/*
 * Targets per rate: the lowest of the SPROM and regulatory limits, less
 * the board backoff; then the power asked for; never below the floor.
 * The hardware aims at PHY 0x4A7 less the rate's entry at 0x340. The
 * vendor takes as reference the lowest target of all its modes, which
 * is always the floor (modes this chip does not use stay there).
 */
static void txpwr_setup(struct lcn40 *pi)
{
	const struct lcn40_board *b = &pi->board;
	const s8 *reg;
	s32 corr = cck_idx_corr(pi);			/* DSSS */
	s32 lim, t, ref = TXPWR_FLOOR, hi, lo;
	unsigned int i;
	s8 *r = pi->txpwr_rate;

	if (!pi->txpwr_ready)
		return;
	reg = txpwr_reg_limits(pi, pi->channel);
	for (i = 0; i < TXPWR_RATES; i++) {
		lim = txpwr_srom_limit(b, i);
		t = reg ? reg[i] : 0;
		if (t < lim)
			lim = t;
		lim -= b->txpwr_backoff;
		if (lim < 0)
			lim = 0;
		t = lim < pi->user_limit ? lim : pi->user_limit;
		if (t < TXPWR_FLOOR)
			t = TXPWR_FLOOR;
		r[i] = t;
		t -= ref;
		if (i < 4)
			t += corr;
		pi->tbuf[i] = (u32)-t;
	}
	txpwr_table_write32(pi, 0x340, TXPWR_RATES, pi->tbuf);
	/* table 7, 0x80-0xBF: fixed for the 0xA886 (0, then 63 x -12) */
	if (b->chip_id == 0xA886) {
		pi->tbuf[0] = 0;
		for (i = 1; i < 64; i++)
			pi->tbuf[i] = (u32)-12;
		txpwr_table_write32(pi, 0x80, 64, pi->tbuf);
	}
	hi = tssi_bound(b, true, 8);
	lo = tssi_bound(b, false, 3);
	t = ref < hi ? ref : hi;
	if (t < lo)
		t = lo;
	pi->txpwr_4a7 = t & 0xFF;
	phy_mod(pi, 0x4A7, 0xFF, pi->txpwr_4a7);
}

static void txpwr_log(struct lcn40 *pi)
{
	const s8 *r = pi->txpwr_rate;

	if (!pi->verbose || !pi->txpwr_ready)
		return;
	if (!txpwr_reg_limits(pi, pi->channel))
		lcn40_logf(pi, "LCN40: no TX power limits for channel %u, the floor",
			   pi->channel);
	lcn40_logf(pi, "LCN40: TX power ch %u (qdBm): DSSS %d %d %d %d OFDM %d %d %d %d %d %d %d %d MCS %d %d %d %d %d %d %d %d, 0x4A7 %u",
		   pi->channel, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7],
		   r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15], r[16],
		   r[17], r[18], r[19], pi->txpwr_4a7);
}

static void txpwr_clear_offsets(struct lcn40 *pi)
{
	static const u8 zero[256];

	txpwr_table_write(pi, 0x340, 20, zero);
	txpwr_table_write(pi, 0x80, 64, zero);
}

/*
 * TX power control mode: 0 = off, 0xE000 = by hardware. The holds follow
 * the mode on every call; the rest only when the mode changes.
 */
#define TXPWR_OFF	0x0000
#define TXPWR_HW	0xE000

static void txpwr_ctrl(struct lcn40 *pi, u16 mode)
{
	u16 old = phy_read(pi, 0x4A4) & 0xE000;
	bool hw = mode == TXPWR_HW;

	phy_mod(pi, 0x6DA, 0x40, hw ? 0x40 : 0);
	phy_mod(pi, 0x6A3, 0x10, hw ? 0 : 0x10);
	phy_mod(pi, 0x4D0, 0x4, hw ? 0x4 : 0);
	phy_mod(pi, 0x478, 0x3, hw ? 1 : 0);
	if (old == mode)
		return;
	if (old == TXPWR_HW) {
		txpwr_clear_offsets(pi);
		phy_write(pi, 0x46E, 0);
	}
	if (hw) {
		txpwr_setup(pi);
		/* start index (in half steps) and the TSSI averaging, 0 */
		phy_mod(pi, 0x4A4, 0x1FF, pi->txpwr_hw_idx * 2);
		phy_mod(pi, 0x4A5, 0x1C00, 0);
		phy_write(pi, 0x46E, 1);
		/* the microcode's TX frame counter, for the watchdog */
		pi->tssi_tx_cnt = pi->hw->shm_read(pi->hw->ctx, 0xE0);
		tx_gain_override(pi, false);
	} else {
		tx_gain_override(pi, true);
	}
	phy_mod(pi, 0x4A4, 0xE000, mode);
}

/* TX power target after the init and on each channel. */
static void txpwr_target(struct lcn40 *pi)
{
	u16 mode = phy_read(pi, 0x4A4) & 0xE000;

	pi->txpwr_ready = true;
	txpwr_ctrl(pi, TXPWR_OFF);
	txpwr_setup(pi);
	txpwr_ctrl(pi, mode);
	txpwr_log(pi);
}

/* Index in use: the hardware's in HW mode, otherwise the last one set. */
static u8 txpwr_current_index(struct lcn40 *pi)
{
	if ((phy_read(pi, 0x4A4) >> 13) == 7)
		return (phy_read(pi, 0x473) & 0x1FF) >> 1;
	return pi->txpwr_index;
}

/*
 * Fixed TX gain from the power control table at an index (init 5):
 * entries 0xC0 + i (gains), 0x140 + i (bbmult, IQ) and 0x240 + i (RF power).
 */
static void tx_pwr_by_index(struct lcn40 *pi, u8 index)
{
	struct tx_gains g;
	u32 iq, gain, rf;

	txpwr_ctrl(pi, TXPWR_OFF);
	pi->txpwr_index = index;
	iq = table_read32(pi, 7, 0x140 + index);
	gain = table_read32(pi, 7, 0xC0 + index);
	/* gains: gm bits 0-7, pga 8-15, pad 16-23, PA 24-31; DAC in iq 28-30 */
	g.gm = gain & 0xFF;
	g.pga = (gain >> 8) & 0xFF;
	g.pad = (gain >> 16) & 0xFF;
	g.dac = (iq >> 28) & 0x7;
	tx_gain_set(pi, &g);
	phy_mod(pi, 0x4FB, 0xFF00, (gain >> 24) << 8);
	bbmult_set(pi, (iq >> 20) & 0xFF);
	tx_gain_override(pi, true);
	/*
	 * After a TX calibration, the entry's IQ/LO correction too (each
	 * part only if the calibration left it non-zero).
	 */
	if (pi->txcal.iq_a) {
		u16 a = (iq >> 10) & 0x3FF, b = iq & 0x3FF;
		u8 v[4] = { a, a >> 8, b, b >> 8 };

		table_write(pi, 0, 16, 0x50, 2, v);
	}
	if (pi->txcal.lo)
		table_write16(pi, 0, 0x55, table_read32(pi, 7, 0x1C0 + index));
	rf = table_read32(pi, 7, 0x240 + index);
	phy_mod(pi, 0x6A6, 0x1FFF, (rf << 3) & 0x1FFF);
	phy_mod(pi, 0x574, 0x2000, 0);
}

/* TSSI input: the PA output detector (20 MHz). */
static void tssi_mux(struct lcn40 *pi)
{
	lcn40_list(pi, LCN40_L_TSSI_MUX);
	radio_mod(pi, 0x1C, 0xF0, 0);
	phy_mod(pi, 0x637, 0xC000, 0);
}

/* Table 7 entries 0-127 (offset) or 0x2C0-0x33F: the identity. */
static void tssi_identity(struct lcn40 *pi, u32 offset)
{
	u32 i;

	phy_write(pi, TBL_ADDR, (7 << 10) | offset);
	for (i = 0; i < 128; i++) {
		phy_write(pi, TBL_DATA_HI, 0);
		phy_write(pi, TBL_DATA_LO, i);
	}
}

static void tssi_setup(struct lcn40 *pi)
{
	u16 a, a13, d, d7, e, e7, delay;

	tssi_identity(pi, 0);
	tssi_identity(pi, 0x2C0);
	tssi_mux(pi);
	lcn40_list(pi, LCN40_L_TSSI_A);
	phy_mod(pi, 0x4A5, 0x3FF, 0x12C);			/* 20 MHz */
	phy_mod(pi, 0x4A5, 0xE000, 0xA000);
	lcn40_list(pi, LCN40_L_TSSI_B);
	lcn40_list(pi, LCN40_L_TSSI_C);
	phy_mod(pi, 0x4D7, 0x8, 0x8);
	phy_mod(pi, 0x4D7, 0x7000, 0x2000);
	txpwr_clear_offsets(pi);

	/*
	 * Table 8 entry 6: time the power control waits for a TSSI sample,
	 * from the measurement and averaging settings; at least 1600.
	 */
	a = phy_read(pi, 0x4A5);
	a13 = phy_read(pi, 0x4A5) >> 13;
	d = phy_read(pi, 0x40D);
	d7 = (phy_read(pi, 0x40D) & 0x7000) >> 12;
	e = phy_read(pi, 0x4A2);
	e7 = (phy_read(pi, 0x4A2) & 0x7000) >> 12;
	delay = 2 * ((a & 0x3FF) + 40 + (d & 0x3FF) + (1 << a13) + (1 << d7) +
		     2 * ((1 << e7) + (e & 0x3FF)));
	if (delay < 1600)
		delay = 1600;
	table_write16(pi, 8, 6, delay);
	phy_mod(pi, 0x4A4, 0x1000, 0x1000);

	lcn40_list(pi, LCN40_L_TSSI_D);				/* 2.4 GHz */
	radio_and(pi, 0xCE, 0xF7FF);
	lcn40_list(pi, LCN40_L_TSSI_E);
	lcn40_list(pi, LCN40_L_TSSI_F);				/* rev < 4 */
	lcn40_list(pi, LCN40_L_TSSI_G);
	phy_mod(pi, 0x4DB, 0x73FF, tssi_ctl(pi));
	phy_mod(pi, 0x4DC, 0x73FF, tssi_ctl(pi));
	phy_mod(pi, 0x40A, 0x73FF, tssi_ctl(pi));
	phy_mod(pi, 0x40B, 0x73FF, 0x2095);
	phy_mod(pi, 0x40C, 0x73FF, 0x10AD);
	radio_mod(pi, 0xC8, 0x100, 0x100);
	radio_mod(pi, 0x47, 0xF00, 0);
}

/* Sampling path ready for a measurement of the auxiliary ADC. */
static void adc_sample_prep(struct lcn40 *pi)
{
	lcn40_list(pi, LCN40_L_IDLE_TSSI);
	delay_us(pi, 10);
	phy_mod(pi, 0x4E5, 0x1, 0);
	phy_mod(pi, 0x4DE, 0x4000, 0);
}

static s16 s9(u16 v)
{
	v &= 0x1FF;
	return v >= 0x100 ? (s16)v - 0x200 : (s16)v;
}

/*
 * Temperature measurement (raw value): the sensor through the auxiliary
 * ADC; everything it touches is restored.
 */
static s16 tempsense(struct lcn40 *pi)
{
	u16 r18, r24, r42, rc2, rc8, rd8, rf, r10;
	u16 p577, p576, p6da, p4a4, p50c, p410, p4de, p4e6, p4e5, p4de_b, p4de_c, p440;
	s16 raw, t0, t1, t2, t3;

	r18 = radio_read(pi, 0x18);
	r24 = radio_read(pi, 0x24);
	r42 = radio_read(pi, 0x42);
	rc2 = radio_read(pi, 0xC2);
	rc8 = radio_read(pi, 0xC8);
	p577 = phy_read(pi, 0x577);
	rd8 = radio_read(pi, 0xD8);
	rf = radio_read(pi, 0x0F);
	p576 = phy_read(pi, 0x576);
	p6da = phy_read(pi, 0x6DA);
	p4a4 = phy_read(pi, 0x4A4);
	p50c = phy_read(pi, 0x50C);
	p410 = phy_read(pi, 0x410);
	p4de = phy_read(pi, 0x4DE);
	p4e6 = phy_read(pi, 0x4E6);
	p4e5 = phy_read(pi, 0x4E5);
	r10 = radio_read(pi, 0x10);
	p4de_b = phy_read(pi, 0x4DE);
	p4de_c = phy_read(pi, 0x4DE);
	p440 = phy_read(pi, 0x440);

	lcn40_list(pi, LCN40_L_TEMP_A);
	phy_mod(pi, 0x40B, 0x3FF, 0x95);
	phy_mod(pi, 0x40B, 0x7000, 0x2000);
	phy_mod(pi, 0x40C, 0x3FF, 0xAD);
	phy_mod(pi, 0x40C, 0x7000, 0x1000);
	lcn40_list(pi, LCN40_L_TEMP_B);
	radio_or(pi, 0x42, 0xC0);
	radio_or(pi, 0xC8, 0xC0);
	lcn40_list(pi, LCN40_L_TEMP_C);
	adc_sample_prep(pi);
	delay_us(pi, 10);
	phy_mod(pi, 0x4D0, 0x20, 0x20);
	delay_us(pi, 10);
	t0 = s9(phy_read(pi, 0x476));
	t1 = s9(phy_read(pi, 0x477));
	t2 = s9(phy_read(pi, 0x479));
	t3 = s9(phy_read(pi, 0x47A));
	raw = (t1 - t0 - t2 + t3) >> 1;

	radio_write(pi, 0x18, r18);
	radio_write(pi, 0x24, r24);
	radio_write(pi, 0x42, r42);
	radio_write(pi, 0xC2, rc2);
	radio_write(pi, 0xC8, rc8);
	phy_write(pi, 0x577, p577);
	radio_write(pi, 0xD8, rd8);
	radio_write(pi, 0x0F, rf);
	radio_write(pi, 0x10, r10);
	phy_write(pi, 0x440, p440);
	phy_mod(pi, 0x4DE, 0xF0, p4de_c);
	phy_mod(pi, 0x4DE, 0x200, p4de_b);
	phy_write(pi, 0x576, p576);
	phy_write(pi, 0x6DA, p6da);
	phy_mod(pi, 0x4A4, 0x1000, p4a4);
	phy_mod(pi, 0x50C, 0x1FF, p50c);
	phy_write(pi, 0x410, p410);
	phy_write(pi, 0x4DE, p4de);
	phy_write(pi, 0x4E6, p4e6);
	phy_write(pi, 0x4E5, p4e5);
	/* the vendor notes the microcode's TX frame counter with it */
	pi->hw->shm_read(pi->hw->ctx, 0xE0);
	pi->temp_raw = raw;
	return raw;
}

/* Degrees C from a raw temperature reading. */
static s32 temp_c(s16 raw)
{
	return (raw * DEF_TEMP_MULT + DEF_TEMP_ADD + (1 << (DEF_TEMP_Q - 1))) >>
	       DEF_TEMP_Q;
}

int lcn40_temperature(const struct lcn40 *pi)
{
	return temp_c(pi->temp_raw);
}

/*
 * Interference mitigation of the 0xA886 (specs/potencia-tx.md, "Vigilante").
 * With many CRS glitches and bad PLCP headers for a few seconds, the receiver
 * is made less sensitive in steps (PHY 0x472 and 0xA57 down, 0x432 up) and
 * brought back once they stop. The microcode counts both events.
 */
#define ACI_472_BASE		0x46	/* PHY 0x472 bits 0-7 */
#define ACI_472_MIN		0x36
#define ACI_432_BASE		(-81)	/* PHY 0x432 bits 0-7, signed (0xAF) */
#define ACI_432_MAX		(-72)	/* 0xB8 */
#define ACI_A57_LO_BASE		0x61	/* PHY 0xA57 bits 0-7 */
#define ACI_A57_LO_MIN		0x4F
#define ACI_A57_HI_BASE		99	/* PHY 0xA57 bits 8-15 */
#define ACI_A57_HI_MIN		0x51
#define ACI_STEP		3
#define ACI_SHM_BADPLCP		0x10C	/* microcode: frames with a bad PLCP, */
#define ACI_SHM_GLITCH		0x10E	/* CRS glitches */
#define ACI_QUIET_GLITCH	1000	/* off: quiet below both per pass, */
#define ACI_QUIET_BADPLCP	40
#define ACI_ON_TIME		3	/* on after this many seconds not quiet */
#define ACI_HIT_GLITCH		500	/* on: interference above both per pass, */
#define ACI_HIT_BADPLCP		30
#define ACI_OFF_TIME		20	/* a step back after this long without */
#define ACI_NO_BEACON		3	/* a step back with no beacon for longer */

/* Values stay between the base and the limit of each register. */
static int aci_lim(int v, int a, int b)
{
	return v < a ? a : v > b ? b : v;
}

static void aci_write(struct lcn40 *pi)
{
	phy_mod(pi, 0x472, 0xFF, pi->aci.r472);
	phy_mod(pi, 0x432, 0xFF, (u8)pi->aci.r432);
	phy_mod(pi, 0xA57, 0xFF, pi->aci.a57_lo);
	phy_mod(pi, 0xA57, 0xFF00, pi->aci.a57_hi << 8);
	pi->aci.steps++;
}

/* Turn on (only marks it) or one step back towards the base values. */
static void aci_set(struct lcn40 *pi, bool on)
{
	struct lcn40_aci *a = &pi->aci;

	if (!on && a->on) {
		a->r472 = aci_lim(a->r472 + ACI_STEP, ACI_472_MIN, ACI_472_BASE);
		a->r432 = aci_lim(a->r432 - ACI_STEP, ACI_432_BASE, ACI_432_MAX);
		a->a57_lo = aci_lim(a->a57_lo + ACI_STEP, ACI_A57_LO_MIN,
				    ACI_A57_LO_BASE);
		a->a57_hi = aci_lim(a->a57_hi + ACI_STEP, ACI_A57_HI_MIN,
				    ACI_A57_HI_BASE);
		if (a->a57_hi == ACI_A57_HI_BASE) {
			a->on = false;
			a->hit = false;
		}
		aci_write(pi);
		lcn40_list(pi, LCN40_L_SEQ_S);
	} else if (on && !a->on) {
		a->on = true;
		a->hit = true;
	}
	a->last = pi->now;
}

static void aci_init(struct lcn40 *pi)
{
	struct lcn40_aci *a = &pi->aci;

	a->on = false;
	a->hit = false;
	a->r472 = ACI_472_BASE;
	a->r432 = ACI_432_BASE;
	a->a57_lo = ACI_A57_LO_BASE;
	a->a57_hi = ACI_A57_HI_BASE;
	aci_write(pi);
	a->steps = 0;
	aci_set(pi, false);
}

/*
 * One pass, every second (the caller holds the MAC suspended and skips it
 * while scanning). <since_beacon>: seconds since the last beacon of the
 * BSS we are associated to, 0 when not associated.
 */
void lcn40_aci_update(struct lcn40 *pi, unsigned int since_beacon)
{
	struct lcn40_aci *a = &pi->aci;
	u16 g, p, dg, dp;

	if (pi->replay_only || pi->board.chip_id != 0xA886)
		return;
	g = pi->hw->shm_read(pi->hw->ctx, ACI_SHM_GLITCH);
	p = pi->hw->shm_read(pi->hw->ctx, ACI_SHM_BADPLCP);
	dg = g - a->glitch;
	dp = p - a->badplcp;
	a->glitch = g;
	a->badplcp = p;
	if (!a->on) {
		if (dg < ACI_QUIET_GLITCH && dp < ACI_QUIET_BADPLCP)
			a->last = pi->now;
	} else {
		a->hit = dg > ACI_HIT_GLITCH && dp > ACI_HIT_BADPLCP;
		if (a->hit)
			a->last = pi->now;
	}
	if (a->hit) {
		a->r472 = aci_lim(a->r472 - ACI_STEP, ACI_472_MIN, ACI_472_BASE);
		a->r432 = aci_lim(a->r432 + ACI_STEP, ACI_432_BASE, ACI_432_MAX);
		a->a57_lo = aci_lim(a->a57_lo - ACI_STEP, ACI_A57_LO_MIN,
				    ACI_A57_LO_BASE);
		a->a57_hi = aci_lim(a->a57_hi - ACI_STEP, ACI_A57_HI_MIN,
				    ACI_A57_HI_BASE);
		aci_write(pi);
		lcn40_list(pi, LCN40_L_SEQ_S);
	}
	if (since_beacon > ACI_NO_BEACON)
		aci_set(pi, false);
	else if (a->on && (u16)(pi->now - a->last) >= ACI_OFF_TIME)
		aci_set(pi, false);
	else if (!a->on && (u16)(pi->now - a->last) >= ACI_ON_TIME)
		aci_set(pi, true);
}

/*
 * Watchdog, as the vendor's (it runs every second there, after the
 * interference mitigation; the host calls it periodically, not while
 * scanning):
 *  - with the hardware power control on, once at least two frames went out
 *    since the last time (2^0 on the 0xA886), its start index follows the
 *    index it converged to;
 *  - the temperature is read again from the last sample of the power
 *    control registers, without a new measurement.
 */
void lcn40_watchdog(struct lcn40 *pi)
{
	s16 t0, t1, t2, t3;

	if (pi->replay_only)
		return;
	if ((phy_read(pi, 0x4A4) & 0xE000) == TXPWR_HW) {
		u16 cnt = pi->hw->shm_read(pi->hw->ctx, 0xE0);

		if ((u16)(cnt - pi->tssi_tx_cnt) > 1) {
			pi->tssi_tx_cnt = cnt;
			pi->txpwr_hw_idx = txpwr_current_index(pi);
			phy_mod(pi, 0x4A4, 0x1FF, pi->txpwr_hw_idx * 2);
		}
	}
	t0 = s9(phy_read(pi, 0x476));
	t1 = s9(phy_read(pi, 0x477));
	t2 = s9(phy_read(pi, 0x479));
	t3 = s9(phy_read(pi, 0x47A));
	pi->temp_raw = (t1 - t0 - t2 + t3) >> 1;
}

/*
 * Idle TSSI: the detector's output with no signal, measured during a dummy
 * frame sent with the baseband multiplier at 0. Everything it touches is
 * restored afterwards.
 */
#define IDLE_TSSI_TRIES	4

static void idle_tssi_est(struct lcn40 *pi)
{
	u16 mode, r410, r4de, r4e6, r4e5, rc6, rc7, ovr, idle, r4ab, r63e;
	struct tx_gains g;
	unsigned int try;
	bool valid;
	u8 index, bb;

	mode = phy_read(pi, 0x4A4);
	index = txpwr_current_index(pi);
	rc6 = radio_read(pi, 0xC6);
	rc7 = radio_read(pi, 0xC7);
	r410 = phy_read(pi, 0x410);
	r4de = phy_read(pi, 0x4DE);
	r4e6 = phy_read(pi, 0x4E6);
	r4e5 = phy_read(pi, 0x4E5);
	phy_read(pi, 0x4AB);

	txpwr_ctrl(pi, TXPWR_OFF);
	ovr = phy_read(pi, 0x43B);
	tx_gain_get(pi, &g);
	tx_gain_override(pi, true);
	tx_pwr_by_index(pi, 127);
	phy_mod(pi, 0x4D7, 0x1, 0x1);
	phy_mod(pi, 0x4D7, 0x40, 0x40);
	tssi_setup(pi);
	bb = bbmult_get(pi);

	bbmult_set(pi, 0);
	adc_sample_prep(pi);
	/*
	 * PHY 0x63E: the TSSI, 9 bits signed. Now and then (about 1 load in
	 * 4 on the Pavilion) it reads saturated, 0x0FF, with the measurement
	 * marked valid (0x4AB bit 15; the vendor checks that bit when reading
	 * the TSSI, but not here, and takes the reading as it is). Neither is
	 * an idle TSSI: send the frame again, 1 ms later (it can last for a
	 * few tries in a row); in the end keep the last valid estimate.
	 */
	for (try = 0; ; try++) {
		if (pi->hw->dummy_tx)
			pi->hw->dummy_tx(pi->hw->ctx);
		r4ab = phy_read(pi, 0x4AB);
		r63e = phy_read(pi, 0x63E);
		idle = r63e & 0x1FF;
		valid = (r4ab & 0x8000) && idle != 0x0FF && idle != 0x100;
		if (valid || try == IDLE_TSSI_TRIES - 1)
			break;
		if (pi->verbose)
			lcn40_logf(pi, "LCN40: idle TSSI not valid (0x4AB 0x%04X, 0x63E 0x%04X), again",
				   r4ab, r63e);
		delay_us(pi, 1000);
	}
	if (!valid && pi->idle_tssi_valid) {
		idle = pi->idle_tssi;
		if (pi->verbose)
			lcn40_logf(pi, "LCN40: idle TSSI not valid, the last one kept (%u)", idle);
	} else if (try && pi->verbose) {
		lcn40_logf(pi, "LCN40: idle TSSI %u after %u tries", idle, try + 1);
	}
	pi->idle_tssi = idle;
	pi->idle_tssi_valid |= valid;
	phy_mod(pi, 0x4A6, 0x1FF, idle);

	phy_mod(pi, 0x44C, 0x1000, 0);
	bbmult_set(pi, bb);
	tx_gain_override(pi, ovr & 0x40);
	tx_gain_set(pi, &g);
	tx_pwr_by_index(pi, index);
	txpwr_ctrl(pi, mode & 0xE000);
	radio_mod(pi, 0xC6, 0x1, rc6);
	radio_mod(pi, 0xC7, 0x1000, rc7);
	phy_mod(pi, 0x4D0, 0x7FC0, pwrctl_4d0(pi) << 6);
	phy_write(pi, 0x410, r410);
	phy_write(pi, 0x4DE, r4de);
	phy_write(pi, 0x4E6, r4e6);
	phy_write(pi, 0x4E5, r4e5);
}

/* Init 12: hardware TX power control. */
/* Table 7, 0-127: output power for each TSSI reading (PA parameters). */
static void tssi_power_table(struct lcn40 *pi)
{
	const struct lcn40_board *b = &pi->board;
	s32 t;

	for (t = 0; t < 128; t++)
		pi->tbuf[t] = tssi2dbm(t, b->pa_a1, b->pa_b0, b->pa_b1);
	txpwr_table_write32(pi, 0, 128, pi->tbuf);
}

static void txpwr_ctrl_init(struct lcn40 *pi)
{
	txpwr_clear_offsets(pi);
	idle_tssi_est(pi);

	tssi_power_table(pi);
	lcn40_list(pi, LCN40_L_PWRCTL_END);
	phy_mod(pi, 0x410, 0x80, 0);				/* rev < 4 */
	phy_write(pi, 0x4A8, 10);
	phy_mod(pi, 0x4D0, 0x7FC0, pwrctl_4d0(pi) << 6);
	phy_mod(pi, 0x50C, 0x1FF, 0);
	/* target before the regulatory limits are known */
	phy_mod(pi, 0x4A7, 0xFF, 0);
	txpwr_ctrl(pi, TXPWR_HW);
}

/**************************************************
 * Computed tables of init 3 (specs/phy-init.md, "Tablas calculadas")
 **************************************************/

/*
 * TX gain table: 128 entries of 5 bytes (gm, pga, pad, dac, bbmult).
 * Table 7 at 0xC0 + i gets the gains with the PA byte at 0xFF (internal
 * PA, 2.4 GHz); at 0x140 + i, bits 20-27 = bbmult and 28-30 = dac,
 * keeping the IQ coefficients already there.
 */
static void tx_gain_table_load(struct lcn40 *pi)
{
	const struct lcn40_fw_blob *gt = find_blob(pi, LCN40_B_TX_GAINTABLE, 128 * 5);
	u32 *v = pi->tbuf;
	unsigned int i;

	if (!gt)
		return;
	for (i = 0; i < 128; i++) {
		const u8 *e = gt->data + 5 * i;

		v[i] = 0xFFu << 24 | e[2] << 16 | e[1] << 8 | e[0];
	}
	txpwr_table_write32(pi, 0xC0, 128, v);
	table_read32_block(pi, 7, 0x140, 128, v);
	for (i = 0; i < 128; i++) {
		const u8 *e = gt->data + 5 * i;

		v[i] = (u32)(e[3] & 0x7) << 28 | e[4] << 20 | (v[i] & 0xFFFFF);
	}
	txpwr_table_write32(pi, 0x140, 128, v);
}

static u8 byte_of(u32 w, unsigned int k)
{
	return w >> (8 * k);
}

/*
 * Antenna switch table (table 15, 64 entries of 16 bits). The index bits
 * are the radio state: bit 0 = which of a byte pair, bit 1 / 2 / 5 choose
 * the map word and half, bits 3 and 4 the Bluetooth cases.
 */
static void sw_ctrl_table_init(struct lcn40 *pi)
{
	static const u32 h[5];	/* high bytes: none on the 0xA886 */
	const u32 *sm = pi->board.swctrlmap_2g;
	u32 m[5], *v = pi->tbuf;
	unsigned int st;

	/* words 1 and 2 are stored as 16 bits: bytes b0 b1 -> b0 b1 b1 b0 */
	m[0] = sm[0];
	m[1] = (sm[1] & 0xFFFF) | (sm[1] & 0xFF00) << 8 | sm[1] << 24;
	m[2] = (sm[2] & 0xFFFF) | (sm[2] & 0xFF00) << 8 | sm[2] << 24;
	m[3] = sm[3];
	m[4] = sm[4];

	for (st = 0; st < 64; st++) {
		unsigned int sel = st & 1, w, k;
		u16 e = 0;

		if (st & 0x10) {
			if (m[4] & 0x200)
				sel = !!(m[4] & 0x400);
			k = (st & 0x8) ? 2 : (st & 0x20) ? 1 : 0;
			e = byte_of(h[3], k) << 8 | byte_of(m[3], k);
			if (m[4] & 0x100) {
				v[st] = e;
				continue;
			}
		}
		if (st & 0x4) {
			w = 0;
			k = (st & 0x2) ? 2 : 0;
		} else {
			w = (st & 0x2) ? 1 : 2;
			k = (st & 0x20) ? 2 : 0;
		}
		e |= byte_of(h[w], k + sel) << 8 | byte_of(m[w], k + sel);
		v[st] = e;
	}
	phy_mod(pi, 0x4E2, 0x7FF, byte_of(h[4], 0) << 8 | byte_of(m[4], 0));
	phy_write(pi, TBL_ADDR, 15 << 10);
	for (st = 0; st < 64; st++)
		phy_write(pi, TBL_DATA_LO, v[st]);
}

/*
 * Fixed-point arithmetic for the RF power table, after the description of
 * brcmsmac's phy_qmath.c (ISC): saturating 16/32-bit operations and a
 * table-based log10.
 */
static s16 sat16(s32 x)
{
	return x > 0x7FFF ? 0x7FFF : x < -0x8000 ? -0x8000 : x;
}

static s32 add32_sat(s32 a, s32 b)
{
	s32 r = (s32)((u32)a + (u32)b);

	if (a < 0 && b < 0 && r >= 0)
		return (s32)0x80000000;
	if (a > 0 && b > 0 && r < 0)
		return 0x7FFFFFFF;
	return r;
}

static int norm32(s32 x)
{
	int n = 0;

	if (!x)
		return 31;
	while ((x >> 31) == (x >> 30)) {
		n++;
		x = (s32)((u32)x << 1);
	}
	return n;
}

static s32 shl32_sat(s32 x, int sh)
{
	if (sh < 0)
		return x >> (sh < -31 ? 31 : -sh);
	while (sh-- > 0)
		x = add32_sat(x, x);
	return x;
}

/* Right shift (left, saturating, if negative), clamped to 15 bits. */
static s16 shr16(s16 x, int sh)
{
	if (sh > 15)
		sh = 15;
	if (sh < -15)
		sh = -15;
	if (sh >= 0)
		return x >> sh;
	while (sh++ < 0)
		x = sat16(2 * x);
	return x;
}

/* log2(1 + i/32), i = 0..32, Q15 */
static const s16 log2_tab[33] = {
	0, 1455, 2866, 4236, 5568, 6863, 8124, 9352, 10549, 11716, 12855,
	13968, 15055, 16117, 17156, 18173, 19168, 20143, 21098, 22034, 22952,
	23852, 24736, 25604, 26455, 27292, 28114, 28922, 29717, 30498, 31267,
	32024, 32767
};

/* log10(n) of a positive integer; *q receives the Q format of the result. */
static s16 log10_q(s32 n, s16 *q)
{
	int norm = norm32(n), idx;
	s16 qn = norm - 30;
	u16 frac;
	s32 l;

	n = (s32)((u32)n << norm);
	idx = (n >> 25) & 31;
	frac = (n & ((1 << 25) - 1)) >> 9;
	l = sat16(log2_tab[idx] +
		  (s16)(((u32)frac * (u16)(log2_tab[idx + 1] - log2_tab[idx])) >> 16));
	l = add32_sat(l, -(s32)qn * 32768);
	norm = norm32(l);
	l = shl32_sat(l, norm - 16);
	*q = norm;
	return (s16)(((s32)(s16)l * 19728) >> 15);	/* x log10(2), Q16 */
}

/*
 * RF power per index (table 7, 0x240 + i): about 2 i + 20 log10(bbmult / 64)
 * in half dB, with the vendor's fixed-point rounding.
 */
static void rf_power_table_init(struct lcn40 *pi)
{
	u32 *v = pi->tbuf;
	s16 l64, q64, lm = 0, qm, d = 0;
	u32 prev = 0xFFFFFFFF, m;
	int q = 0, i;

	table_read32_block(pi, 7, 0x140, 128, v);
	l64 = log10_q(64, &q64);
	for (i = 0; i < 128; i++) {
		m = v[i] >> 20;
		if (m != prev) {
			s16 a = l64;

			lm = log10_q(m, &qm);
			if (qm < q64) {
				a = shr16(l64, q64 - qm);
				q = qm;
			} else {
				lm = shr16(lm, qm - q64);
				q = q64;
			}
			d = sat16(lm - a);
			q = q < 4 ? 4 - q : q - 4;
			prev = m;
		}
		/* rev 3: x 8 / 8 (a board scale of 0 means 8) */
		v[i] = (u32)(((d * 5 + (i << q) + (1 << (q - 2))) >> (q - 1)) * 8) >> 3;
	}
	txpwr_table_write32(pi, 0x240, 128, v);
	/* indexes below the first usable one (0 here) copy its value */
	v[0] = table_read32(pi, 7, 0x240);
	txpwr_table_write32(pi, 0x240, 1, v);
}

static void tables_calc(struct lcn40 *pi)
{
	unsigned int i;

	tx_gain_table_load(pi);
	sw_ctrl_table_init(pi);
	rf_power_table_init(pi);
	for (i = 0; i < 256; i++)
		pi->tbuf[i] = 0x80000;
	table_write32(pi, 24, 0, 256, pi->tbuf);
}

/**************************************************
 * TX calibration results (specs/potencia-tx.md, "Calibración de TX")
 **************************************************/

static const u16 papd_regs[7] = { 0x671, 0x673, 0x674, 0x675, 0x679, 0x676, 0x6DA };

/*
 * Note the results the calibration left in the chip (stand-in: the
 * calibration itself is still the vendor's measured result).
 */
/**************************************************
 * TX calibration (init): tone, IQ/LO engine
 **************************************************/

/* Deaf mode (rev < 4): RX held off while calibrating. */
static void deaf_mode(struct lcn40 *pi, bool on)
{
	phy_write(pi, 0xA00, on ? 0 : 0xFF);
	if (on)
		phy_mod(pi, 0x440, 0x1, 0);
	phy_or(pi, 0x440, 0x1);
	if (on)
		phy_mod(pi, 0x440, 0x1, 0);
	phy_mod(pi, 0x410, 0x80, on ? 0x80 : 0);
}

/*
 * CORDIC rotation: cos and sin of theta (degrees, 16.16 fixed point), as
 * 16.16 values. arctan(2^-i) in degrees, 16.16; start vector 1/K.
 */
#define CORDIC_SHIFT	16
#define CORDIC_ITER	(CORDIC_SHIFT + 2)
#define CORDIC_DEG(x)	((s32)(x) << CORDIC_SHIFT)

static void cordic(s32 theta, s32 *c, s32 *sn)
{
	static const s32 atan_deg[CORDIC_ITER] = {
		2949120, 1740967, 919879, 466945, 234379, 117304, 58666, 29335,
		14668, 7334, 3667, 1833, 917, 458, 229, 115, 57, 29 };
	s32 x = 39797, y = 0, a = 0, t;
	int sign = 1;
	unsigned int i;

	/* to (-180, 180], then to [-90, 90] with a sign */
	theta %= CORDIC_DEG(360);
	if (theta > CORDIC_DEG(180))
		theta -= CORDIC_DEG(360);
	else if (theta <= -CORDIC_DEG(180))
		theta += CORDIC_DEG(360);
	if (theta > CORDIC_DEG(90)) {
		theta -= CORDIC_DEG(180);
		sign = -1;
	} else if (theta < -CORDIC_DEG(90)) {
		theta += CORDIC_DEG(180);
		sign = -1;
	}
	for (i = 0; i < CORDIC_ITER; i++) {
		if (theta > a) {
			t = x - (y >> i);
			y += x >> i;
			a += atan_deg[i];
		} else {
			t = x + (y >> i);
			y -= x >> i;
			a -= atan_deg[i];
		}
		x = t;
	}
	*c = x * sign;
	*sn = y * sign;
}

/* 16.16 to integer, rounding half away from zero. */
static s32 fix16_round(s32 v)
{
	return v >= 0 ? ((v >> 15) + 1) >> 1 : -((((-v) >> 15) + 1) >> 1);
}

/*
 * Test tone: <freq_hz> (signed), amplitude <amp>, from the sample play
 * buffer (table 21). For the IQ/LO engine (iqcal) or plain TX.
 */
static void tx_tone_start(struct lcn40 *pi, s32 freq_hz, u16 amp, bool iqcal)
{
	const u32 bw = 40;		/* sample rate in MHz, 20 MHz channel */
	u32 f = freq_hz < 0 ? -freq_hz : freq_hz;
	u32 n = 2, k, i, *v = pi->tbuf;
	s32 rot, theta = 0, c, sn;
	u16 done;

	phy_mod(pi, 0x49C, 0x1, 0x1);
	deaf_mode(pi, true);
	/* whole periods: the smallest k with k * bw MHz a multiple of f */
	if (f) {
		for (k = 1; (k * bw * 1000000) % f; k++)
			;
		n = k * bw * 1000000 / f;
		if (n > 256)
			return;
	}
	phy_mod(pi, 0x6D6, 0x3, 0);
	phy_mod(pi, 0x6DA, 0x8, 0x8);
	rot = (s32)((((u32)freq_hz * 36) / (bw * 1000)) << 16) / 100;
	for (i = 0; i < n; i++) {
		cordic(theta, &c, &sn);
		theta += rot;
		v[i] = (fix16_round(c * amp) & 0x3FF) << 10 |
		       (fix16_round(sn * amp) & 0x3FF);
	}
	table_write32(pi, 21, 0, n, v);
	phy_or(pi, 0x6DA, 0x8080);
	phy_mod(pi, 0x642, 0xFF, n - 1);
	phy_mod(pi, 0x640, 0xFFFF, 0xFFFF);
	phy_mod(pi, 0x641, 0xFFFF, 0);
	for (i = 0; i < 10; i++) {
		if (iqcal)
			phy_mod(pi, 0x453, 0x8000, 0x8000);
		else
			phy_mod(pi, 0x63F, 0x1, 0x1);
		delay_us(pi, 1);
		done = phy_read(pi, 0x644) & (iqcal ? 0x2 : 0x1);
		if (done)
			break;
	}
	if (!iqcal)
		lcn40_log(pi, "LCN40: plain TX tone: TX power-up not implemented");
}

static void tx_tone_stop(struct lcn40 *pi)
{
	unsigned int i;
	u16 v;

	phy_read(pi, 0x644);
	for (i = 0; i < 10; i++) {
		v = phy_read(pi, 0x644);
		if (v & 0x1) {
			lcn40_log(pi, "LCN40: plain TX tone: TX power-down not implemented");
			phy_mod(pi, 0x63F, 0x2, 0x2);
		} else if (v & 0x2) {
			phy_mod(pi, 0x453, 0x8000, 0);
		}
		delay_us(pi, 1);
		if (!(phy_read(pi, 0x644) & 0x3))
			break;
	}
	lcn40_list(pi, LCN40_L_TONE_STOP);
	deaf_mode(pi, false);
	phy_mod(pi, 0x49C, 0x1, 0);
}

/* Radio LO offsets (Radio 0x5C-0x5F) as signed values and back. */
static void radio_lo_get(struct lcn40 *pi, s8 x[4])
{
	unsigned int i;
	u16 a, b;

	for (i = 0; i < 4; i++) {
		a = radio_read(pi, 0x5C + i);
		b = radio_read(pi, 0x5C + i);
		x[i] = (a & 0xF) - ((b & 0xF0) >> 4);
	}
}

static void radio_lo_set(struct lcn40 *pi, const s8 x[4])
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		radio_write(pi, 0x5C + i,
			    ((8 - ((x[i] + 1) >> 1)) & 0xF) << 4 | (((x[i] >> 1) + 8) & 0xF));
}

/* IQ/LO engine busy (PHY 0x451 bits 14-15); false on timeout. */
static bool iqlo_wait(struct lcn40 *pi)
{
	unsigned int i = 0;

	while (phy_read(pi, 0x451) & 0xC000) {
		delay_us(pi, 100);
		if (++i == 5001)
			break;
	}
	return !(phy_read(pi, 0x451) & 0xC000);
}

/*
 * The chip's IQ/LO calibration engine, full calibration: six commands
 * (PHY 0x451) with their step counts (0x452) on a 2.5 MHz tone. Results
 * in table 0 at 0x60 (11 entries); the IQ correction goes to 0x50-0x53
 * and the LO correction to 0x55-0x56. Same command words as brcmsmac's
 * full LCN calibration.
 */
static void iqlo_engine(struct lcn40 *pi)
{
	static const u16 cmd[6] = { 0x8434, 0x8334, 0x8084, 0x8267, 0x8056, 0x8234 };
	static const u16 steps[6] = { 0x7A97, 0x7A97, 0x7A97, 0x7A87, 0x7A87, 0x7B97 };
	static const s8 lo_zero[4];
	const struct lcn40_fw_blob *rr = find_blob(pi, LCN40_B_IQLO_RADIO, 50);
	const struct lcn40_fw_blob *ca = find_blob(pi, LCN40_B_IQLO_CMD_A, 40);
	const struct lcn40_fw_blob *cb = find_blob(pi, LCN40_B_IQLO_CMD_B, 40);
	u16 r6db, r6da, r44b, r410, r4de, r4e6, r4e5, r6f0, r4a4_a, r4a4_b;
	u16 r4db, r4d7, r43b, pad_hi, radio[25], res[11], start[11] = { 0 };
	struct tx_gains saved, g;
	unsigned int i, k;

	if (!rr || !ca || !cb) {
		lcn40_fail(pi, -ENOENT, "LCN40: IQ/LO calibration data missing");
		return;
	}
	r6db = phy_read(pi, 0x6DB);
	r6da = phy_read(pi, 0x6DA);
	r44b = phy_read(pi, 0x44B);
	r410 = phy_read(pi, 0x410);
	r4de = phy_read(pi, 0x4DE);
	r4e6 = phy_read(pi, 0x4E6);
	r4e5 = phy_read(pi, 0x4E5);
	r6f0 = phy_read(pi, 0x6F0);
	phy_or(pi, 0x6DA, 0x40);
	radio_lo_set(pi, lo_zero);
	start[5] = DEF_STARTDIQ_2G;
	table_write16_block(pi, 0, 0x40, 11, start);	/* start coefficients */
	phy_write(pi, 0x6DA, 0xFFFF);
	phy_mod(pi, 0x503, 0x8, 0x8);
	r4a4_a = phy_read(pi, 0x4A4);
	r4a4_b = phy_read(pi, 0x4A4);
	phy_mod(pi, 0x4A4, 0x1000, 0x1000);
	txpwr_ctrl(pi, TXPWR_OFF);

	/* loopback path */
	r4db = phy_read(pi, 0x4DB);
	lcn40_list(pi, LCN40_L_IQLO_A);
	for (i = 0; i < 25; i++)
		radio[i] = radio_read(pi, lcn40_le16(rr->data + 2 * i));
	lcn40_list(pi, LCN40_L_IQLO_B);
	pad_hi = phy_read(pi, 0x4FB) >> 8;
	lcn40_list(pi, LCN40_L_IQLO_C);
	/* (0x6EC0 with a board option that the Pavilion does not have) */
	radio_mod(pi, 0x42, 0xFEC0, 0x6CC0);
	radio_mod(pi, 0xC8, 0xFC, 0xFC);
	lcn40_list(pi, LCN40_L_IQLO_D);
	radio_or(pi, 0xC2, 0x6000);
	radio_mod(pi, 0x25, 0x3FF, 0xA3);
	lcn40_list(pi, LCN40_L_IQLO_E);
	r4d7 = phy_read(pi, 0x4D7);

	/*
	 * TX gains: the caller has set a fixed index (override on). The
	 * vendor swaps the gains for some combinations; its only 2.4 GHz
	 * entry is all gains 0, which does not occur here.
	 */
	r43b = phy_read(pi, 0x43B);
	if (r43b & 0x40)
		tx_gain_get(pi, &saved);
	else
		lcn40_log(pi, "LCN40: IQ/LO cal without fixed TX gain");
	tx_gain_get(pi, &g);
	tx_gain_set(pi, &g);
	phy_write(pi, 0x453, 0xAA9);
	phy_write(pi, 0x93D, 0xC0);
	{
		u16 t[20];

		for (k = 0; k < 20; k++)
			t[k] = lcn40_le16(ca->data + 2 * k);
		table_write16_block(pi, 0, 0x00, 20, t);
		for (k = 0; k < 20; k++)
			t[k] = lcn40_le16(cb->data + 2 * k);
		table_write16_block(pi, 0, 0x20, 20, t);
	}

	adc_sample_prep(pi);
	tx_tone_start(pi, 2500000, 0x58, true);
	phy_write(pi, 0x6DA, 0xFFFF);
	for (i = 0; i < 6; i++) {
		phy_or(pi, 0x6D6, 0x4);
		phy_write(pi, 0x452, steps[i]);
		phy_write(pi, 0x451, cmd[i]);
		if (!iqlo_wait(pi)) {
			lcn40_log(pi, "LCN40: IQ/LO engine timeout");
			goto out;
		}
		/* the next command starts from these results */
		table_read16_block(pi, 0, 0x60, 11, res);
		table_write16_block(pi, 0, 0x40, 11, res);
		table_read16_block(pi, 0, 0x60, 11, res);
	}
	table_read16_block(pi, 0, 0x60, 11, res);
	table_write16_block(pi, 0, 0x50, 4, res);
	table_write16_block(pi, 0, 0x55, 2, res + 5);
out:
	tx_tone_stop(pi);
	lcn40_list(pi, LCN40_L_IQLO_END);
	for (i = 0; i < 25; i++)
		radio_write(pi, lcn40_le16(rr->data + 2 * i), radio[i]);
	phy_mod(pi, 0x4FB, 0xFF00, pad_hi << 8);
	phy_write(pi, 0x4D7, r4d7);
	phy_write(pi, 0x4DB, r4db);
	phy_write(pi, 0x453, 0);
	if (r43b & 0x40)
		tx_gain_set(pi, &saved);
	phy_write(pi, 0x4A4, r4a4_b);
	txpwr_ctrl(pi, r4a4_a & 0xE000);
	phy_write(pi, 0x6DA, r6da);
	phy_write(pi, 0x6DB, r6db);
	phy_write(pi, 0x44B, r44b);
	phy_write(pi, 0x410, r410);
	phy_write(pi, 0x4DE, r4de);
	phy_write(pi, 0x4E6, r4e6);
	phy_write(pi, 0x4E5, r4e5);
	phy_write(pi, 0x6F0, r6f0);
}

/*
 * TX IQ/LO calibration at a fixed power index (0x3C) with the narrow OFDM
 * filter (id 10); the result also goes to every power index entry of
 * table 7 (IQ at 0x140, LO at 0x1C0).
 */
static void txiqlo_cal(struct lcn40 *pi)
{
	struct lcn40_txcal *c = &pi->txcal;
	u16 mode = phy_read(pi, 0x4A4) & 0xE000;
	u8 index = 0;
	struct tx_gains g;
	u16 r4fb, r682, iq[2];
	u8 bb;
	unsigned int i;
	u32 v;

	tx_gain_get(pi, &g);
	r4fb = phy_read(pi, 0x4FB);
	bb = bbmult_get(pi);
	if (!mode)
		index = txpwr_current_index(pi);
	tx_pwr_by_index(pi, 0x3C);
	r682 = phy_read(pi, 0x682);
	phy_write(pi, 0x682, 0x1FF);
	tx_filter(pi, 1, 10);
	iqlo_engine(pi);
	radio_lo_get(pi, c->radio_lo);
	c->lo = table_read16(pi, 0, 0x55);
	table_read16_block(pi, 0, 0x50, 2, iq);
	c->iq_a = iq[0];
	c->iq_b = iq[1];
	for (i = 0; i < 128; i++) {
		v = table_read32(pi, 7, 0x140 + i);
		v = (v & 0xFFF00000) | (c->iq_a & 0x3FF) << 10 | (c->iq_b & 0x3FF);
		txpwr_table_write32(pi, 0x140 + i, 1, &v);
		v = c->lo;
		txpwr_table_write32(pi, 0x1C0 + i, 1, &v);
	}
	bbmult_set(pi, bb);
	phy_mod(pi, 0x4FB, 0xFF00, r4fb & 0xFF00);
	tx_gain_set(pi, &g);
	if (mode)
		txpwr_ctrl(pi, mode);
	else
		tx_pwr_by_index(pi, index);
	phy_write(pi, 0x682, r682);
	tx_filter(pi, 1, DEF_OFDM_FILTER);
}

/**************************************************
 * TX calibration: PA predistortion (PAPD), mode 2
 **************************************************/

/* PAPD applied to TX: PHY 0x676 bit 7, 0x6DA bit 0, 0x86C bits 2, 6, 10. */
static void papd_enable(struct lcn40 *pi, bool on)
{
	phy_mod(pi, 0x676, 0x80, on ? 0x80 : 0);
	phy_mod(pi, 0x6DA, 0x1, on ? 0x1 : 0);
	phy_mod(pi, 0x86C, 0x4, on ? 0x4 : 0);
	phy_mod(pi, 0x86C, 0x40, on ? 0x40 : 0);
	phy_mod(pi, 0x86C, 0x400, on ? 0x400 : 0);
}

/* PHY 0x4D7 bit 3 and bits 12-14. */
static void papd_4d7(struct lcn40 *pi, u16 b3, u16 f)
{
	phy_mod(pi, 0x4D7, 0x8, (b3 & 1) << 3);
	phy_mod(pi, 0x4D7, 0x7000, (f & 7) << 12);
}

/* Loopback path overrides for the PAPD measurement. */
static void papd_loopback(struct lcn40 *pi, bool on)
{
	u16 v = on;

	phy_mod(pi, 0x44C, 0x1, v);
	if (pi->board.ext_lna_2g)
		phy_mod(pi, 0x4B0, 0x1420, v << 12 | v << 10 | v << 5);
	else
		phy_mod(pi, 0x4B0, 0x1400, v << 12 | v << 10);
	phy_mod(pi, 0x4F9, 0x80, v << 7);
	phy_mod(pi, 0x53F, 0xB, v << 3 | v << 1 | v);
	phy_mod(pi, 0x571, 0x3, v << 1 | v);
	phy_mod(pi, 0x4DE, 0x200, v << 9);
}

/* TX power-up overrides (PA and mixer on), or off again. */
static void tx_pu(struct lcn40 *pi, bool on)
{
	if (!on) {
		phy_mod(pi, 0x577, 0x400, 0);
		phy_and(pi, 0x44C, 0xEFD0);
		phy_and(pi, 0x938, 0xF7FF);
		return;
	}
	phy_mod(pi, 0x576, 0x4000, 0x4000);
	phy_mod(pi, 0x577, 0x400, 0x400);
	phy_mod(pi, 0x44D, 0x4004, 0x4000);
	phy_mod(pi, 0x44C, 0x1004, 0x1004);
	phy_mod(pi, 0x44D, 0x3, 0x2);
	phy_or(pi, 0x44C, 0x3);
	/* 2.4 GHz */
	phy_mod(pi, 0x44D, 0x28, 0x8);
	phy_mod(pi, 0x44C, 0x28, 0x28);
	phy_mod(pi, 0x939, 0x800, 0x800);
	phy_mod(pi, 0x938, 0x800, 0x800);
}

/* RX/TX gain overrides of the loopback (all fields at once). */
static void papd_gains(struct lcn40 *pi, bool on, u16 a, u16 b, u16 c,
		       u16 d, u16 e, u16 f, u16 g, u16 h)
{
	phy_mod(pi, 0x44D, 0x1, on ? 0 : 1);
	phy_mod(pi, 0x4B1, pi->board.ext_lna_2g ? 0xBA00 : 0xB800,
		(c << 11 | a << 15) & 0xFFFF);
	phy_mod(pi, 0x4FA, 0xF00, (b & 0xFF) << 8);
	phy_mod(pi, 0x53E, 0x1E7F, e << 9 | d);
	phy_mod(pi, 0x570, 0xFF, g << 4 | f);
	phy_mod(pi, 0x4DE, 0xF0, (h & 0xFFF) << 4);
}

static void btcx_hold(struct lcn40 *pi, bool hold)
{
	if (pi->hw->btcx_hold)
		pi->hw->btcx_hold(pi->hw->ctx, hold);
}

/*
 * One run of the chip's PAPD engine: <n> symbols, the PAPD table (24)
 * reset to 0x80000 first if <reset>. Results: table 24, PHY 0x6B4-0x6BB.
 */
static bool papd_engine(struct lcn40 *pi, u16 n, bool reset, u16 r67b,
			u16 r67c, u16 r6cc, u16 r6a1)
{
	const struct lcn40_fw_blob *tone = find_blob(pi, LCN40_B_PAPD_TONE, 32);
	u32 i, v = 0x80000;

	phy_or(pi, 0x6A3, 0x1);
	phy_and(pi, 0x6A3, 0xFFFE);
	phy_mod(pi, 0x6A3, 0x2, 0);
	for (i = 0; reset && i < 64; i++)
		table_write32(pi, 24, i, 1, &v);
	phy_write(pi, 0x67A, 3);
	phy_write(pi, 0x673, 0x18CE);
	phy_write(pi, 0x679, 0);
	phy_write(pi, 0x674, 0x500);
	lcn40_list(pi, LCN40_L_PAPD_RUN_A);
	phy_write(pi, 0x6C9, 1 << 12);
	lcn40_list(pi, LCN40_L_PAPD_RUN_B);
	phy_write(pi, 0x6CE, 0);
	phy_write(pi, 0x6CB, 0);
	phy_write(pi, 0x6CC, r6cc);
	lcn40_list(pi, LCN40_L_PAPD_RUN_C);
	phy_write(pi, 0x6A1, r6a1);
	phy_write(pi, 0x6A2, 0);
	phy_write(pi, 0x67E, n);
	phy_write(pi, 0x687, 0x60);
	phy_write(pi, 0x640, (n + 1) * 20 - 1);
	phy_write(pi, 0x677, 0);
	if (tone) {
		for (i = 0; i < 8; i++)
			pi->tbuf[i] = lcn40_le32(tone->data + 4 * i);
		table_write32(pi, 21, 0, 8, pi->tbuf);
	}
	phy_write(pi, 0x642, 7);			/* 20 MHz */
	phy_write(pi, 0x67B, r67b);
	phy_write(pi, 0x67C, r67c);
	phy_write(pi, 0x67D, 0);
	bbmult_set(pi, 0);
	phy_mod(pi, 0x6D3, 0x8000, 0x8000);
	phy_mod(pi, 0x6D3, 0x8000, 0);
	phy_write(pi, 0x68B, 0);
	phy_write(pi, 0x676, 0xB8A1);
	/* up to ~1 s */
	for (i = 0; phy_read(pi, 0x676) & 0x1; i++) {
		if (i == 100000) {
			pi->txcal.papd_timeouts++;
			return false;
		}
		delay_us(pi, 10);
	}
	return true;
}

/* Integer square root (floor). */
static u32 isqrt(u32 x)
{
	u32 r = 0, bit = 1u << 30;

	while (bit > x)
		bit >>= 2;
	while (bit) {
		if (x >= r + bit) {
			x -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

static s32 abs32(s32 v)
{
	return v < 0 ? -v : v;
}

static s32 s10(u32 v)
{
	v &= 0x3FF;
	return v >= 0x200 ? (s32)v - 0x400 : (s32)v;
}

static s32 s12(u32 v)
{
	v &= 0xFFF;
	return v >= 0x800 ? (s32)v - 0x1000 : (s32)v;
}

/* |PAPD table entry|^2: I in bits 0-11, Q in 12-23 (signed). */
static s32 papd_mag2(u32 v)
{
	return s12(v) * s12(v) + s12(v >> 12) * s12(v >> 12);
}

/* Lowest and highest set bit of PHY 0x6B4-0x6B7 (valid table entries). */
static void papd_valid_range(struct lcn40 *pi, int *lo, int *hi)
{
	u64 m;

	m = (u64)phy_read(pi, 0x6B7) << 48;
	m |= (u64)phy_read(pi, 0x6B6) << 32;
	m |= (u64)phy_read(pi, 0x6B5) << 16;
	m |= phy_read(pi, 0x6B4);
	for (*lo = 0; *lo < 64 && !(m >> *lo & 1); (*lo)++)
		;
	for (*hi = 63; *hi >= 0 && !(m >> *hi & 1); (*hi)--)
		;
}

/*
 * One PAPD calibration at TX power index <index>: loopback set up, the
 * loopback gain searched (0-9), then an engine run of <n> symbols. The
 * table and its registers are noted for the channel restore.
 */
static void papd_run(struct lcn40 *pi, u8 index, u16 n, u16 r67c)
{
	struct lcn40_txcal *c = &pi->txcal;
	const struct lcn40_fw_blob *fr = find_blob(pi, LCN40_B_PAPD_FILT_REGS, 34);
	const struct lcn40_fw_blob *pr = find_blob(pi, LCN40_B_PAPD_PHY_REGS, 44);
	const struct lcn40_fw_blob *rr = find_blob(pi, LCN40_B_PAPD_RADIO_REGS, 38);
	u16 filt[17], phy[22], radio[19], ra0, r9f, r38, r27, r34, r21, r72;
	u16 r86d, r4d7a, r4d7b;
	struct tx_gains g;
	int gain = 5, step = 3, lo, hi;
	unsigned int i;
	u32 v, v0;
	s32 a, b, m;
	u8 bb;

	if (!fr || !pr || !rr) {
		lcn40_fail(pi, -ENOENT, "LCN40: PAPD calibration data missing");
		return;
	}
	bb = bbmult_get(pi);
	r86d = phy_read(pi, 0x86D);
	phy_mod(pi, 0x86D, 0x1, 0);
	papd_enable(pi, false);
	r4d7a = phy_read(pi, 0x4D7);
	r4d7b = phy_read(pi, 0x4D7);
	papd_4d7(pi, 1, 2);
	for (i = 0; i < 17; i++)
		filt[i] = phy_read(pi, lcn40_le16(fr->data + 2 * i));
	tx_filter(pi, 1, 12);
	for (i = 0; i < 22; i++)
		phy[i] = phy_read(pi, lcn40_le16(pr->data + 2 * i));
	for (i = 0; i < 19; i++)
		radio[i] = radio_read(pi, lcn40_le16(rr->data + 2 * i));
	ra0 = radio_read(pi, 0xA0);
	r9f = radio_read(pi, 0x9F);
	r38 = radio_read(pi, 0x38);
	r27 = radio_read(pi, 0x27);
	r34 = radio_read(pi, 0x34);
	r21 = radio_read(pi, 0x21);
	r72 = radio_read(pi, 0x72);

	papd_loopback(pi, true);
	phy_mod(pi, 0x685, 0x2000, 0x2000);
	phy_mod(pi, 0x685, 0x20, 0);
	phy_mod(pi, 0x4EB, 0x38, (phy_read(pi, 0x4EB) << 3) & 0x38);
	phy_mod(pi, 0x49C, 0x1, 0x1);
	tx_pu(pi, true);
	lcn40_list(pi, LCN40_L_PAPD_A);
	/* (the vendor builds the switch table with its own copy of the code) */
	if (pi->board.chip_id == 0xA886)
		sw_ctrl_table_init(pi);
	lcn40_list(pi, LCN40_L_PAPD_B);
	papd_gains(pi, false, 5, 0, 0, 4, 2, 0, 3, 0);
	papd_loopback(pi, true);
	phy_mod(pi, 0x44D, 0x2000, 0x2000);
	phy_mod(pi, 0x44C, 0x800, 0x800);
	tx_gain_get(pi, &g);
	tx_pwr_by_index(pi, index);
	lcn40_list(pi, LCN40_L_PAPD_C);
	btcx_hold(pi, true);
	phy_write(pi, 0x671, (table_read32(pi, 7, 0x240 + index) & 0x3FF) << 3);
	phy_mod(pi, 0x573, 0x8, 0x8);
	phy_mod(pi, 0x572, 0xE0, 0x20);
	lcn40_list(pi, LCN40_L_PAPD_D);
	radio_mod(pi, 0x21, 0xC0, 0xC0);
	radio_mod(pi, 0x21, 0x30, 0x10);
	radio_write(pi, 0x3B, 1);
	lcn40_list(pi, LCN40_L_PAPD_E);
	lcn40_list(pi, LCN40_L_PAPD_F);
	radio_mod(pi, 0x72, 0x20, 0);
	radio_mod(pi, 0xCD, 0x40, 0x40);
	lcn40_list(pi, LCN40_L_PAPD_G);
	papd_loopback(pi, true);
	papd_gains(pi, true, 0, 0, 2, 0, 0, 0, 0, 0);
	lcn40_list(pi, LCN40_L_PAPD_H);
	radio_mod(pi, 0xC8, 0x10, 0x10);
	radio_mod(pi, 0x42, 0x200, 0);
	lcn40_list(pi, LCN40_L_PAPD_I);
	lcn40_list(pi, LCN40_L_PAPD_J);
	delay_us(pi, 2);
	phy_mod(pi, 0x440, 0x1, 0);
	phy_mod(pi, 0x6DA, 0x8000, 0x8000);
	phy_mod(pi, 0x49C, 0x1, 0x1);			/* 20 MHz */
	delay_us(pi, 10);

	/* loopback gain: engine output magnitude^2 within [2^17, 2^18) */
	for (;;) {
		papd_gains(pi, true, 0, 0, 0, 0, gain, 0, 0, 0);
		papd_engine(pi, 0xDB, true, 1000, 0x40CD, 1, 0x200);
		a = s12(phy_read(pi, 0x6BA));
		b = s12(phy_read(pi, 0x6BB));
		m = a * a + b * b;
		if (m >= 0x20000 && m < 0x40000)
			break;
		gain += m < 0x20000 ? -step : step;
		gain = gain < 0 ? 0 : gain > 9 ? 9 : gain;
		if (!step)
			break;
		step--;
	}
	papd_gains(pi, true, 0, 0, 0, 0, gain, 0, 0, 0);
	delay_us(pi, 1000);
	papd_engine(pi, n, true, 1000, r67c, 0, 0x200);
	btcx_hold(pi, false);

	/* fill the table ends from the valid range, note the result */
	papd_valid_range(pi, &lo, &hi);
	if (hi >= 0 && lo <= hi) {
		v0 = table_read32(pi, 24, lo);
		table_read32(pi, 24, hi);
		for (i = 0; i < (unsigned int)lo; i++)
			table_write32(pi, 24, i, 1, &v0);
		v = table_read32(pi, 24, 1);
		table_write32(pi, 24, 0, 1, &v);
		v = table_read32(pi, 24, 0x3E);
		table_write32(pi, 24, 0x3F, 1, &v);
		table_read32_block(pi, 24, 0, 64, c->papd_tbl);
		for (i = 0; i < 7; i++)
			c->papd_regs[i] = phy_read(pi, papd_regs[i]);
		c->papd = true;
	}
	/* (the vendor also notes 10*log10 of |entry 0x3F|^2) */
	v = table_read32(pi, 24, 0x3F);
	c->papd_index = index;
	c->papd_gain = gain;
	c->papd_mag = isqrt(papd_mag2(v));
	c->papd_runs++;
	phy_and(pi, 0x44C, 0xFFFC);
	papd_loopback(pi, false);
	for (i = 0; i < 19; i++)
		radio_write(pi, lcn40_le16(rr->data + 2 * i), radio[i]);
	radio_write(pi, 0xA0, ra0);
	radio_write(pi, 0x9F, r9f);
	radio_write(pi, 0x38, r38);
	radio_write(pi, 0x27, r27);
	radio_write(pi, 0x34, r34);
	radio_write(pi, 0x21, r21);
	radio_write(pi, 0x72, r72);
	for (i = 0; i < 22; i++)
		phy_write(pi, lcn40_le16(pr->data + 2 * i), phy[i]);
	if (pi->board.chip_id == 0xA886)
		sw_ctrl_table_init(pi);
	for (i = 0; i < 17; i++)
		phy_write(pi, lcn40_le16(fr->data + 2 * i), filt[i]);
	papd_4d7(pi, (r4d7a & 0x8) >> 3, (r4d7b & 0x7000) >> 12);
	papd_enable(pi, true);
	phy_mod(pi, 0x86D, 0x1, r86d & 1);
	bbmult_set(pi, bb);
}

/*
 * PAPD index search: from the current index, in steps of <step>, until
 * |entry 0x3F| crosses <target>; keeps the closer of the last two.
 */
static void papd_index_search(struct lcn40 *pi, u8 *index, s32 target, int step)
{
	s32 t2 = target * target, m, prev;
	bool below;
	int s;

	papd_run(pi, *index, 0x19, 0x47CF);
	m = papd_mag2(table_read32(pi, 24, 0x3F));
	below = m < t2;
	if (below)
		step = -step;
	s = *index + step;
	while (s <= 127 && s >= 0) {
		prev = t2 - m;
		*index = s;
		papd_run(pi, s, 0x19, 0x47CF);
		m = papd_mag2(table_read32(pi, 24, 0x3F));
		if ((below && t2 < m) || (!below && m < t2)) {
			if (abs32(prev) < abs32(t2 - m))
				*index = s - step;
			return;
		}
		s += step;
	}
}

/*
 * PHY 0x682 bits 1-8 (TX scale of the PAPD path): 0x80 before the
 * calibration; after it, scaled down if |entry 0x3F| > 0xC0.
 */
static void papd_scale(struct lcn40 *pi, bool after)
{
	u32 mag, lim = 0xC0;
	u16 v = 0x80;

	if (!after) {
		phy_mod(pi, 0x682, 0x1, 0x1);
	} else {
		mag = isqrt(papd_mag2(table_read32(pi, 24, 0x3F)));
		if (mag <= lim)
			return;		/* 20 MHz: no change */
		v = ((((phy_read(pi, 0x682) & 0x1FE) >> 1) * lim) / mag) * 2;
	}
	phy_mod(pi, 0x682, 0x1FE, v);
}

/* PAPD calibration of the init (mode 2, 2.4 GHz, 20 MHz). */
static void papd_cal(struct lcn40 *pi)
{
	u8 index0 = txpwr_current_index(pi);
	u8 index = DEF_PAPD_INDEX_2G;

	pi->txcal.papd_runs = 0;
	pi->txcal.papd_timeouts = 0;
	papd_scale(pi, false);
	papd_index_search(pi, &index, 0xB3, 3);
	papd_index_search(pi, &index, 0xB3, 1);
	papd_run(pi, index, 0xDB, 0x40CD);
	papd_scale(pi, true);
	tx_pwr_by_index(pi, index0);
	if (pi->txcal.papd_timeouts)
		lcn40_logf(pi, "LCN40: PAPD engine timeout (%u of the runs)", pi->txcal.papd_timeouts);
}

static void txcal_save(struct lcn40 *pi)
{
	struct lcn40_txcal *c = &pi->txcal;

	/* (IQ/LO correction: noted by txiqlo_cal) */
	c->iqlo_645 = phy_read(pi, 0x645) & 0x3FF;
	c->iqlo_646 = phy_read(pi, 0x646) & 0x3FF;
	/* (PAPD table and registers: noted by papd_run) */
	c->valid = true;
}

/*
 * TX calibration in the init (chanspec step 11): deaf mode, PLL update,
 * temperature, IQ/LO calibration, idle TSSI, PA predistortion, and the
 * TSSI to power table again.
 */
static void txcal_init(struct lcn40 *pi)
{
	u16 mode = phy_read(pi, 0x4A4) & 0xE000;

	deaf_mode(pi, true);
	if (pi->hw->pmu_pll)
		pi->hw->pmu_pll(pi->hw->ctx, 0, 0x3FFFFC, 0xC1FF8);
	tempsense(pi);
	txiqlo_cal(pi);
	idle_tssi_est(pi);
	radio_mod(pi, 0x21, 0x3, 0);
	radio_mod(pi, 0x22, 0x3, 0);
	if (pi->board.papd)
		papd_cal(pi);
	else
		papd_enable(pi, false);
	tssi_power_table(pi);
	phy_mod(pi, 0x4A8, 0xFF, 0x10);
	txpwr_ctrl(pi, mode);
	deaf_mode(pi, false);
	txcal_save(pi);
	if (pi->verbose)
		lcn40_logf(pi, "LCN40: TX cal: temp %d C (raw %d), IQ %d/%d, LO 0x%04X, radio LO %d %d %d %d, idle TSSI %u, PAPD index %u gain %u |0x3F| %u (%u runs)",
			   temp_c(pi->temp_raw), pi->temp_raw, s10(pi->txcal.iq_a), s10(pi->txcal.iq_b), pi->txcal.lo,
			   pi->txcal.radio_lo[0], pi->txcal.radio_lo[1], pi->txcal.radio_lo[2],
			   pi->txcal.radio_lo[3], pi->idle_tssi, pi->txcal.papd_index,
			   pi->txcal.papd_gain, pi->txcal.papd_mag, pi->txcal.papd_runs);
}

/* Put the calibration results back (on a channel change, no new cal). */
static void txcal_restore(struct lcn40 *pi)
{
	struct lcn40_txcal *c = &pi->txcal;
	u32 *v = pi->tbuf;
	unsigned int i;

	if (!c->valid)
		return;
	{
		u8 iq[4] = { c->iq_a, c->iq_a >> 8, c->iq_b, c->iq_b >> 8 };

		table_write(pi, 0, 16, 0x50, 2, iq);
	}
	table_write16(pi, 0, 0x55, c->lo);
	/* the IQ correction in each power index entry (bbmult kept) */
	table_read32_block(pi, 7, 0x140, 128, v);
	for (i = 0; i < 128; i++)
		v[i] = (v[i] & 0x0FF00000) | (c->iq_a & 0x3FF) << 10 | (c->iq_b & 0x3FF);
	txpwr_table_write32(pi, 0x140, 128, v);
	for (i = 0; i < 128; i++)
		v[i] = c->lo;
	txpwr_table_write32(pi, 0x1C0, 128, v);
	radio_lo_set(pi, c->radio_lo);
	if (c->papd) {
		table_write32(pi, 24, 0, 64, c->papd_tbl);
		for (i = 0; i < 7; i++)
			phy_write(pi, papd_regs[i], c->papd_regs[i]);
	}
	for (i = 0; i < 6; i++)
		phy_mod(pi, 0x645 + i, 0x3FF, i & 1 ? c->iqlo_646 : c->iqlo_645);
	phy_mod(pi, 0x6D1, 0x4, 0);
	phy_mod(pi, 0x676, 0x80, 0x80);			/* internal PA */
}

/*
 * Chanspec 13: RX gain offset by temperature. A fresh measurement in
 * degrees picks a band (cold, cool, normal, hot; the limits move up 5
 * degrees while the temperature rises) and its offset is added to the
 * base. Outside -75..100 degrees nothing is written.
 */
static void rx_gain_temp_comp(struct lcn40 *pi)
{
	s32 t, h, off;
	u16 v;

	t = temp_c(tempsense(pi)) + DEF_TEMP_OFFSET_2G;
	if (t < -75 || t > 100)
		return;
	h = pi->temp_prev <= t ? 5 : 0;
	if (t < h - 10)
		off = (s8)(DEF_TEMPCALADJ_2G & 0xFF);
	else if (t < h)
		off = (s8)(DEF_TEMPCALADJ_2G >> 8 & 0xFF);
	else if (t <= h + 50)
		off = 0;
	else
		off = (s8)(DEF_TEMPCALADJ_2G >> 16 & 0xFF);
	v = (DEF_NOISE_CAL_PO_2G + off) & 0xFF;
	phy_mod(pi, 0xA53, 0xFF, v);
	phy_mod(pi, 0xA52, 0x1FE0, v << 5);
	pi->temp_prev = t;
}

static void txcal_init(struct lcn40 *pi);

static int chanspec_set(struct lcn40 *pi, unsigned int channel, bool init)
{
	struct chan_info ci;

	if (channel < 1 || channel > 14 || !chan_lookup(pi, channel, &ci)) {
		lcn40_fail(pi, -EINVAL, "LCN40: unsupported channel");
		return -EINVAL;
	}
	/* 2: sample frequency offset */
	phy_mod(pi, 0x657, 0xFFF, div_round(ci.freq * 2, 5));
	phy_mod(pi, 0x658, 0xFFF, div_round(2621440, ci.freq));
	lcn40_list(pi, LCN40_L_SEQ_S);				/* 4 */
	radio_tune(pi, channel, &ci);				/* 5 */
	delay_us(pi, 10);					/* 6 */
	lcn40_list(pi, LCN40_L_SEQ_S);
	radio_write(pi, 0x83, 0x0750);				/* 7: 20 MHz */
	chanspec_tweaks(pi, channel, &ci);			/* 8 */
	afe_clk_setup(pi, &ci);					/* 9 */
	phy_mod(pi, 0x4B0, 0x800, 0);				/* 10: 2.4 GHz */
	/* 11: temperature, then TX calibration (init) or its restore */
	tempsense(pi);
	if (init) {
		txcal_init(pi);
		pi->cal_channel = channel;
	} else {
		txcal_restore(pi);
	}
	rev3_tweaks(pi);					/* 12 */
	rx_gain_temp_comp(pi);					/* 13 */
	/* 14 (noise measurement): not started */
	lcn40_list(pi, LCN40_L_CHAN_END);			/* 15 */
	pi->channel = channel;
	return pi->error;
}

int lcn40_set_channel(struct lcn40 *pi, unsigned int channel)
{
	int err;

	if (pi->replay_only) {
		err = lcn40_replay(pi, LCN40_R_CHANNEL + channel);
		if (!err)
			pi->channel = channel;
		return err;
	}
	err = chanspec_set(pi, channel, false);
	if (!err)
		txpwr_target(pi);
	return err ? err : pi->error;
}

/*
 * TX calibration again (the vendor: from its watchdog, every 120 s or
 * after a channel change). The caller holds the MAC suspended.
 */
int lcn40_txcal(struct lcn40 *pi)
{
	if (pi->replay_only || !pi->channel)
		return 0;
	pi->error = 0;
	txcal_init(pi);
	pi->cal_channel = pi->channel;
	return pi->error;
}

/*
 * Power asked for by the user or the regulatory domain, quarter dBm (the
 * targets never go above it, nor below the floor). The caller holds the
 * MAC suspended.
 */
void lcn40_set_txpower_limit(struct lcn40 *pi, int qdbm)
{
	if (qdbm < 0)
		qdbm = 0;
	if (qdbm > TXPWR_NO_LIMIT)
		qdbm = TXPWR_NO_LIMIT;
	if (qdbm == pi->user_limit)
		return;
	pi->user_limit = qdbm;
	if (!pi->replay_only && pi->txpwr_ready && pi->channel)
		txpwr_target(pi);
}

/**************************************************
 * PHY init (specs/phy-init.md)
 **************************************************/

int lcn40_init(struct lcn40 *pi, unsigned int channel)
{
	unsigned int i;
	u16 base;

	pi->error = 0;
	pi->txpwr_ready = false;
	if (pi->replay_only) {
		/* Diagnosis: the vendor's whole init, measured (channel 1). */
		lcn40_replay(pi, LCN40_R_INIT_ALL);
		pi->channel = 1;
		return pi->error;
	}

	/* 2: partial reset pulse */
	phy_mod(pi, 0x44A, 0x100, 0x100);
	phy_mod(pi, 0x44A, 0x100, 0);

	/* 3: PHY tables, then the computed ones */
	for (i = 0; i < pi->fw->ntables; i++) {
		const struct lcn40_fw_table *t = &pi->fw->tables[i];

		table_write(pi, t->id, t->width, t->offset, t->count, t->values);
	}
	tables_calc(pi);

	/* 4: rev 1/3 register block */
	lcn40_list(pi, LCN40_L_INIT_A);
	radio_write(pi, 0x83, 0x0750);				/* 20 MHz */
	lcn40_list(pi, LCN40_L_INIT_B);
	delay_us(pi, 1000);
	lcn40_list(pi, LCN40_L_INIT_C);
	phy_mod(pi, 0x448, 0x8000, 0x8000);			/* 2.4 GHz */
	phy_mod(pi, 0x448, 0x300, 0x100);

	/* 5: first TX power index */
	tx_pwr_by_index(pi, 40);
	/* 6: band values (a value > 0 would go to PHY 0x550 bits 0-9) */
	phy_mod(pi, 0x472, 0xFF, DEF_NOISE_HIGH_GAIN_2G);
	/* 7: interference mitigation init, BCM43142 values */
	if (pi->board.chip_id == 0xA886)
		aci_init(pi);

	/* 8: radio init */
	for (i = 0; i < pi->fw->radio_def_n; i++)
		radio_write(pi, lcn40_le16(pi->fw->radio_def + 4 * i) & 0x3FFF,
			    lcn40_le16(pi->fw->radio_def + 4 * i + 2));
	radio_mod(pi, 0x3F, 0x7, 4);
	radio_mod(pi, 0x0C, 0x3333, pi->board.chip_rev ? 0x1102 : 0x1103);
	table_write16(pi, 0, 0x55, 0);				/* TX LO correction = 0 */

	/* 9: end of radio power-up (rev 3) */
	radio_mod(pi, 0x0A, 0x8000, 0);

	/* 10: fixed radio settings */
	radio_mod(pi, 0xC9, 0x8000, 0);
	radio_mod(pi, 0xC3, 0x40, 0x40);
	radio_mod(pi, 0x02, 0xF0, radio_trim(pi) << 4);

	rccal(pi);						/* 11 */
	txpwr_ctrl_init(pi);					/* 12 */
	chanspec_set(pi, channel, true);			/* 13 */

	/* 14: reset pulse */
	phy_write(pi, 0x44A, 5);
	phy_write(pi, 0x44A, 0);
	lcn40_list(pi, LCN40_L_INIT_END);			/* 15 */

	/* 16: antenna/coexistence settings for the microcode */
	base = pi->hw->shm_read(pi->hw->ctx, 0x8E) * 2;
	pi->hw->shm_write(pi->hw->ctx, base + 0x5E, DEF_RSSI_IQEST_EN);
	pi->hw->shm_write(pi->hw->ctx, base + 0x72, 1 << DEF_NOISE_LOG_NSAMPS);
	pi->hw->shm_write(pi->hw->ctx, base + 0x70, DEF_NOISE_LOG_NSAMPS);
	pi->hw->shm_write(pi->hw->ctx, base + 0x74, DEF_NOISE_IQEST_EN);
	pi->hw->shm_write(pi->hw->ctx, base + 0x78, 0);

	/* After the init the vendor sets the TX power target (stand-in values) */
	txpwr_target(pi);

	return pi->error;
}
