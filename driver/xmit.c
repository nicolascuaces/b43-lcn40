// SPDX-License-Identifier: GPL-2.0-or-later
/*

  Broadcom B43 wireless driver

  Transmission (TX/RX) related functions.

  Copyright (C) 2005 Martin Langer <martin-langer@gmx.de>
  Copyright (C) 2005 Stefano Brivio <stefano.brivio@polimi.it>
  Copyright (C) 2005, 2006 Michael Buesch <m@bues.ch>
  Copyright (C) 2005 Danny van Dyk <kugelfang@gentoo.org>
  Copyright (C) 2005 Andreas Jaggi <andreas.jaggi@waterwave.ch>


*/

#include <linux/bitrev.h>

#include "xmit.h"
#include "main.h"
#include "phy_common.h"
#include "dma.h"
#include "pio.h"

static const struct b43_tx_legacy_rate_phy_ctl_entry b43_tx_legacy_rate_phy_ctl[] = {
	{ B43_CCK_RATE_1MB,	0x0,			0x0 },
	{ B43_CCK_RATE_2MB,	0x0,			0x1 },
	{ B43_CCK_RATE_5MB,	0x0,			0x2 },
	{ B43_CCK_RATE_11MB,	0x0,			0x3 },
	{ B43_OFDM_RATE_6MB,	B43_TXH_PHY1_CRATE_1_2,	B43_TXH_PHY1_MODUL_BPSK },
	{ B43_OFDM_RATE_9MB,	B43_TXH_PHY1_CRATE_3_4,	B43_TXH_PHY1_MODUL_BPSK },
	{ B43_OFDM_RATE_12MB,	B43_TXH_PHY1_CRATE_1_2,	B43_TXH_PHY1_MODUL_QPSK },
	{ B43_OFDM_RATE_18MB,	B43_TXH_PHY1_CRATE_3_4,	B43_TXH_PHY1_MODUL_QPSK },
	{ B43_OFDM_RATE_24MB,	B43_TXH_PHY1_CRATE_1_2,	B43_TXH_PHY1_MODUL_QAM16 },
	{ B43_OFDM_RATE_36MB,	B43_TXH_PHY1_CRATE_3_4,	B43_TXH_PHY1_MODUL_QAM16 },
	{ B43_OFDM_RATE_48MB,	B43_TXH_PHY1_CRATE_2_3,	B43_TXH_PHY1_MODUL_QAM64 },
	{ B43_OFDM_RATE_54MB,	B43_TXH_PHY1_CRATE_3_4,	B43_TXH_PHY1_MODUL_QAM64 },
};

static const struct b43_tx_legacy_rate_phy_ctl_entry *
b43_tx_legacy_rate_phy_ctl_ent(u8 bitrate)
{
	const struct b43_tx_legacy_rate_phy_ctl_entry *e;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(b43_tx_legacy_rate_phy_ctl); i++) {
		e = &(b43_tx_legacy_rate_phy_ctl[i]);
		if (e->bitrate == bitrate)
			return e;
	}

	B43_WARN_ON(1);
	return NULL;
}

/* Extract the bitrate index out of a CCK PLCP header. */
static int b43_plcp_get_bitrate_idx_cck(struct b43_plcp_hdr6 *plcp)
{
	switch (plcp->raw[0]) {
	case 0x0A:
		return 0;
	case 0x14:
		return 1;
	case 0x37:
		return 2;
	case 0x6E:
		return 3;
	}
	return -1;
}

/* Extract the bitrate index out of an OFDM PLCP header. */
static int b43_plcp_get_bitrate_idx_ofdm(struct b43_plcp_hdr6 *plcp, bool ghz5)
{
	/* For 2 GHz band first OFDM rate is at index 4, see main.c */
	int base = ghz5 ? 0 : 4;

	switch (plcp->raw[0] & 0xF) {
	case 0xB:
		return base + 0;
	case 0xF:
		return base + 1;
	case 0xA:
		return base + 2;
	case 0xE:
		return base + 3;
	case 0x9:
		return base + 4;
	case 0xD:
		return base + 5;
	case 0x8:
		return base + 6;
	case 0xC:
		return base + 7;
	}
	return -1;
}

u8 b43_plcp_get_ratecode_cck(const u8 bitrate)
{
	switch (bitrate) {
	case B43_CCK_RATE_1MB:
		return 0x0A;
	case B43_CCK_RATE_2MB:
		return 0x14;
	case B43_CCK_RATE_5MB:
		return 0x37;
	case B43_CCK_RATE_11MB:
		return 0x6E;
	}
	B43_WARN_ON(1);
	return 0;
}

u8 b43_plcp_get_ratecode_ofdm(const u8 bitrate)
{
	switch (bitrate) {
	case B43_OFDM_RATE_6MB:
		return 0xB;
	case B43_OFDM_RATE_9MB:
		return 0xF;
	case B43_OFDM_RATE_12MB:
		return 0xA;
	case B43_OFDM_RATE_18MB:
		return 0xE;
	case B43_OFDM_RATE_24MB:
		return 0x9;
	case B43_OFDM_RATE_36MB:
		return 0xD;
	case B43_OFDM_RATE_48MB:
		return 0x8;
	case B43_OFDM_RATE_54MB:
		return 0xC;
	}
	B43_WARN_ON(1);
	return 0;
}

void b43_generate_plcp_hdr(struct b43_plcp_hdr4 *plcp,
			   const u16 octets, const u8 bitrate)
{
	__u8 *raw = plcp->raw;

	if (b43_is_ofdm_rate(bitrate)) {
		u32 d;

		d = b43_plcp_get_ratecode_ofdm(bitrate);
		B43_WARN_ON(octets & 0xF000);
		d |= (octets << 5);
		plcp->data = cpu_to_le32(d);
	} else {
		u32 plen;

		plen = octets * 16 / bitrate;
		if ((octets * 16 % bitrate) > 0) {
			plen++;
			if ((bitrate == B43_CCK_RATE_11MB)
			    && ((octets * 8 % 11) < 4)) {
				raw[1] = 0x84;
			} else
				raw[1] = 0x04;
		} else
			raw[1] = 0x04;
		plcp->data |= cpu_to_le32(plen << 16);
		raw[0] = b43_plcp_get_ratecode_cck(bitrate);
	}
}

/*
 * 802.11n (HT) with one spatial stream at 20 MHz, MCS 0-7, the only HT
 * rates b43_setup_bands() announces (LCN40). Per MCS: coding rate and
 * modulation in the PHY control word 1 encoding, data bits per OFDM symbol
 * (N_DBPS) and the non-HT reference rate (100 kbps) that selects the rate
 * of the ACK, all from IEEE 802.11-2020 tables 19-27 and 10-10.
 */
static const struct {
	u16 phy_ctl1;
	u16 ndbps;
	u16 ref_rate;
} b43_ht_mcs[8] = {
	{ B43_TXH_PHY1_CRATE_1_2 | B43_TXH_PHY1_MODUL_BPSK,   26,  60 },
	{ B43_TXH_PHY1_CRATE_1_2 | B43_TXH_PHY1_MODUL_QPSK,   52, 120 },
	{ B43_TXH_PHY1_CRATE_3_4 | B43_TXH_PHY1_MODUL_QPSK,   78, 180 },
	{ B43_TXH_PHY1_CRATE_1_2 | B43_TXH_PHY1_MODUL_QAM16, 104, 240 },
	{ B43_TXH_PHY1_CRATE_3_4 | B43_TXH_PHY1_MODUL_QAM16, 156, 360 },
	{ B43_TXH_PHY1_CRATE_2_3 | B43_TXH_PHY1_MODUL_QAM64, 208, 480 },
	{ B43_TXH_PHY1_CRATE_3_4 | B43_TXH_PHY1_MODUL_QAM64, 234, 540 },
	{ B43_TXH_PHY1_CRATE_5_6 | B43_TXH_PHY1_MODUL_QAM64, 260, 540 },
};

/* HT-SIG bits in the 6-byte PLCP field (byte 0: MCS and CBW; bytes 1-2:
 * HT length; byte 3: smoothing, not sounding, reserved, aggregation,
 * STBC, FEC coding, short GI). The PHY appends the CRC. */
#define B43_HTSIG1_CBW40		0x80
#define B43_HTSIG2_BASE			0x07 /* smoothing, not sounding, reserved=1 */
#define B43_HTSIG2_SHORT_GI		0x80
#define B43_HTSIG2_AGGREGATION		0x08

/*
 * Rate of the ACK or CTS that answers a frame sent at @bitrate (100 kbps):
 * the highest basic rate not above it with the same modulation (OFDM or
 * CCK); without one, the highest mandatory rate of that modulation not above
 * it (OFDM 6, 12 or 24 Mbit/s; every CCK rate is mandatory). These are the
 * IEEE 802.11 control response rules; brcmsmac builds its table the same way
 * and wl's map in the traces matches. mac80211's ieee80211_get_response_rate
 * mixes CCK and OFDM: with only CCK basic rates (common in b/g/n networks)
 * OFDM frames would get a CCK answer.
 */
struct ieee80211_rate *b43_response_rate(struct ieee80211_supported_band *sband,
					 u32 basic_rates, int bitrate, bool ofdm)
{
	struct ieee80211_rate *basic = NULL, *mandatory = NULL;
	int i;

	for (i = 0; i < sband->n_bitrates; i++) {
		struct ieee80211_rate *r = &sband->bitrates[i];

		if (!!b43_is_ofdm_rate(r->hw_value) != ofdm ||
		    r->bitrate > bitrate)
			continue;
		if (basic_rates & BIT(i) && (!basic || r->bitrate > basic->bitrate))
			basic = r;
		if ((!ofdm || r->bitrate == 60 || r->bitrate == 120 ||
		     r->bitrate == 240) &&
		    (!mandatory || r->bitrate > mandatory->bitrate))
			mandatory = r;
	}
	if (basic)
		return basic;
	return mandatory ? mandatory : &sband->bitrates[0];
}

/* Length on air of an MPDU: frame, FCS and the ICV the hardware appends. */
unsigned int b43_tx_mpdu_len(struct sk_buff *skb)
{
	struct ieee80211_tx_info *info = IEEE80211_SKB_CB(skb);
	unsigned int len = skb->len + FCS_LEN;

	if (info->control.hw_key)
		len += info->control.hw_key->icv_len;
	return len;
}

/* MCS index of a rate from mac80211, or -1 if it is a legacy rate. */
int b43_tx_mcs(const struct ieee80211_tx_rate *r)
{
	if (!(r->flags & IEEE80211_TX_RC_MCS))
		return -1;
	if (WARN_ON_ONCE(r->idx < 0 || r->idx >= ARRAY_SIZE(b43_ht_mcs)))
		return 0;
	return r->idx;
}

static void b43_generate_plcp_hdr_ht(struct b43_plcp_hdr6 *plcp,
				     u16 octets, int mcs, bool sgi)
{
	memset(plcp, 0, sizeof(*plcp));
	plcp->raw[0] = mcs;
	plcp->raw[1] = octets & 0xFF;
	plcp->raw[2] = octets >> 8;
	plcp->raw[3] = B43_HTSIG2_BASE | (sgi ? B43_HTSIG2_SHORT_GI : 0);
}

/*
 * L-SIG length of an HT mixed-format frame of @octets bytes, so that legacy
 * stations defer for the whole frame: 3 * (S + 4) - 3, with 4 = HT-SIG (2
 * symbols) + HT-STF + one HT-LTF, and S the data symbols in 4 us units,
 * counted at the data rate: 1000 * N_DBPS per 4 us, or with short GI the
 * rate 10/9 higher, rounded up in kbps. This is how the vendor driver (and
 * brcmsmac) computes it; with short GI it can come out 3 bytes below the
 * standard's ceil(0.9 * N_SYM), which rounds per symbol.
 */
static u16 b43_ht_lsig_len(u16 octets, int mcs, bool sgi);

/*
 * A-MPDU limits at @mcs: @min_bytes is the shortest MPDU (plus delimiters)
 * that keeps the peer's minimum spacing (@density, the 3-bit HT code: 0, 1/4,
 * 1/2, 1, 2, 4, 8 or 16 us); @max_bytes keeps the L-SIG length within its 12
 * bits (at most 1360 data symbols, about 5.4 ms; brcmsmac limits it by a
 * table in the same way).
 */
void b43_ampdu_limits(int mcs, bool sgi, u8 density, unsigned int *min_bytes,
		      unsigned int *max_bytes)
{
	unsigned int ndbps = b43_ht_mcs[mcs].ndbps;
	unsigned int quarter_us = density ? 1 << (density - 1) : 0;

	/* ndbps bits per 4 us (3.6 us with short GI) = ndbps / 128 bytes
	 * per quarter us */
	*min_bytes = sgi ? DIV_ROUND_UP(quarter_us * ndbps * 10, 128 * 9) :
			   DIV_ROUND_UP(quarter_us * ndbps, 128);
	*max_bytes = (1360 * ndbps - 22) / 8;
}

/* Sequence number of the frame @skb. */
u16 b43_tx_seq(struct sk_buff *skb)
{
	struct ieee80211_hdr *hdr = (struct ieee80211_hdr *)skb->data;

	return IEEE80211_SEQ_TO_SN(le16_to_cpu(hdr->seq_ctrl));
}

/*
 * Whether the block ack bitmap in @status marks the frame @skb. Two
 * alignments: bit n = sequence @ref + n (brcmsmac, microcode 610), or, with
 * @from_top, bit 63 - n = sequence @ref - n. wl's traces with microcode 832
 * show the second: single-frame A-MPDUs of sequence fc3, fc4, ... fca were
 * answered with bits 63; 63-62; ... 63-56 (the older frames still in the
 * recipient's window).
 */
bool b43_ba_acked(const struct b43_txstatus *status, struct sk_buff *skb,
		  bool from_top, u16 ref)
{
	u16 seq = b43_tx_seq(skb);
	unsigned int n;

	if (!status->ba)
		return false;
	n = (from_top ? ref - seq : seq - ref) & (IEEE80211_SN_MODULO - 1);
	if (n >= 64)
		return false;
	if (from_top)
		n = 63 - n;
	return status->ba_bitmap[n / 8] & BIT(n % 8);
}

static u16 b43_ht_lsig_len(u16 octets, int mcs, bool sgi)
{
	unsigned int k = b43_ht_mcs[mcs].ndbps * 1000;
	unsigned int s;

	if (sgi)
		k = 4 * DIV_ROUND_UP(b43_ht_mcs[mcs].ndbps * 2500, 9);
	s = DIV_ROUND_UP((16 + 8 * octets + 6) * 1000, k);
	return 3 * (s + 4) - 3;
}

/*
 * Duration field of a unicast frame (no more fragments): SIFS plus the ACK,
 * or with @block_ack the compressed block ack (32 bytes instead of 14), at
 * its response rate (b43_response_rate()); @ofdm is the modulation of the
 * frame (HT frames answer like OFDM at their non-HT reference rate).
 * mac80211 leaves it to the device (0) for HT rates, and the microcode sends
 * the header as given.
 */
static __le16 b43_ack_duration(struct b43_wldev *dev,
			       struct ieee80211_tx_info *info, int bitrate,
			       bool ofdm, bool block_ack)
{
	struct ieee80211_hw *hw = dev->wl->hw;
	struct ieee80211_vif *vif = info->control.vif;
	struct ieee80211_rate *ack;

	ack = b43_response_rate(hw->wiphy->bands[info->band],
				vif ? vif->bss_conf.basic_rates : 0,
				bitrate, ofdm);
	/* mac80211's length leaves out the FCS: 10 for the 14-byte ACK */
	return ieee80211_generic_frame_duration(hw, vif, info->band,
						block_ack ? 28 : 10, ack);
}

static u16 b43_generate_tx_phy_ctl1_ht(int mcs)
{
	return B43_TXH_PHY1_BW_20 | B43_TXH_PHY1_MODE_SISO |
	       b43_ht_mcs[mcs].phy_ctl1;
}

/* TODO: verify if needed for SSLPN or LCN  */
static u16 b43_generate_tx_phy_ctl1(struct b43_wldev *dev, u8 bitrate)
{
	const struct b43_phy *phy = &dev->phy;
	const struct b43_tx_legacy_rate_phy_ctl_entry *e;
	u16 control = 0;
	u16 bw;

	if (phy->type == B43_PHYTYPE_LP)
		bw = B43_TXH_PHY1_BW_20;
	else /* FIXME */
		bw = B43_TXH_PHY1_BW_20;

	if (0) { /* FIXME: MIMO */
	} else if (b43_is_cck_rate(bitrate) && phy->type != B43_PHYTYPE_LP) {
		control = bw;
	} else {
		control = bw;
		e = b43_tx_legacy_rate_phy_ctl_ent(bitrate);
		if (e) {
			control |= e->coding_rate;
			control |= e->modulation;
		}
		control |= B43_TXH_PHY1_MODE_SISO;
	}

	return control;
}

static u8 b43_calc_fallback_rate(u8 bitrate, int gmode)
{
	switch (bitrate) {
	case B43_CCK_RATE_1MB:
		return B43_CCK_RATE_1MB;
	case B43_CCK_RATE_2MB:
		return B43_CCK_RATE_1MB;
	case B43_CCK_RATE_5MB:
		return B43_CCK_RATE_2MB;
	case B43_CCK_RATE_11MB:
		return B43_CCK_RATE_5MB;
	/*
	 * Don't just fallback to CCK; it may be in 5GHz operation
	 * and falling back to CCK won't work out very well.
	 */
	case B43_OFDM_RATE_6MB:
		if (gmode)
			return B43_CCK_RATE_5MB;
		else
			return B43_OFDM_RATE_6MB;
	case B43_OFDM_RATE_9MB:
		return B43_OFDM_RATE_6MB;
	case B43_OFDM_RATE_12MB:
		return B43_OFDM_RATE_9MB;
	case B43_OFDM_RATE_18MB:
		return B43_OFDM_RATE_12MB;
	case B43_OFDM_RATE_24MB:
		return B43_OFDM_RATE_18MB;
	case B43_OFDM_RATE_36MB:
		return B43_OFDM_RATE_24MB;
	case B43_OFDM_RATE_48MB:
		return B43_OFDM_RATE_36MB;
	case B43_OFDM_RATE_54MB:
		return B43_OFDM_RATE_48MB;
	}
	B43_WARN_ON(1);
	return 0;
}

/* Generate a TX data header. */
int b43_generate_txhdr(struct b43_wldev *dev,
		       u8 *_txhdr,
		       struct sk_buff *skb_frag,
		       struct ieee80211_tx_info *info,
		       u16 cookie, const struct b43_ampdu_pos *ap)
{
	const unsigned char *fragment_data = skb_frag->data;
	unsigned int fragment_len = skb_frag->len;
	struct b43_txhdr *txhdr = (struct b43_txhdr *)_txhdr;
	const struct b43_phy *phy = &dev->phy;
	const struct ieee80211_hdr *wlhdr =
	    (const struct ieee80211_hdr *)fragment_data;
	int use_encryption = !!info->control.hw_key;
	__le16 fctl = wlhdr->frame_control;
	struct ieee80211_rate *fbrate;
	u8 rate, rate_fb;
	int rate_ofdm, rate_fb_ofdm;
	unsigned int plcp_fragment_len;
	u32 mac_ctl = 0;
	u16 phy_ctl = 0;
	bool fill_phy_ctl1 = (phy->type == B43_PHYTYPE_LP ||
			      phy->type == B43_PHYTYPE_N ||
			      phy->type == B43_PHYTYPE_HT ||
			      phy->type == B43_PHYTYPE_LCN40);
	u8 extra_ft = 0;
	struct ieee80211_rate *txrate = NULL;
	struct ieee80211_tx_rate *rates;
	/* HT: MCS index of the main and fallback rates, or -1 if legacy */
	int mcs, mcs_fb;
	bool sgi, sgi_fb;
	bool unicast_dur;

	memset(txhdr, 0, sizeof(*txhdr));

	rates = info->control.rates;
	mcs = b43_tx_mcs(&rates[0]);
	sgi = mcs >= 0 && (rates[0].flags & IEEE80211_TX_RC_SHORT_GI);
	if (rates[1].idx >= 0) {
		mcs_fb = b43_tx_mcs(&rates[1]);
		sgi_fb = mcs_fb >= 0 &&
			 (rates[1].flags & IEEE80211_TX_RC_SHORT_GI);
	} else {
		mcs_fb = mcs;
		sgi_fb = sgi;
	}

	rate = 0;
	if (mcs < 0) {
		txrate = ieee80211_get_tx_rate(dev->wl->hw, info);
		rate = txrate ? txrate->hw_value : B43_CCK_RATE_1MB;
	}
	rate_ofdm = mcs < 0 && b43_is_ofdm_rate(rate);
	fbrate = NULL;
	rate_fb = 0;
	if (mcs_fb < 0) {
		fbrate = ieee80211_get_alt_retry_rate(dev->wl->hw, info, 0) ? : txrate;
		rate_fb = fbrate->hw_value;
	}
	rate_fb_ofdm = mcs_fb < 0 && b43_is_ofdm_rate(rate_fb);

	if (mcs >= 0)
		txhdr->phy_rate = mcs; /* first byte of HT-SIG, as brcmsmac */
	else if (rate_ofdm)
		txhdr->phy_rate = b43_plcp_get_ratecode_ofdm(rate);
	else
		txhdr->phy_rate = b43_plcp_get_ratecode_cck(rate);
	txhdr->mac_frame_ctl = wlhdr->frame_control;
	memcpy(txhdr->tx_receiver, wlhdr->addr1, ETH_ALEN);

	/* HT main rate: mac80211 left the duration to us (see
	 * b43_ack_duration). Fragments of HT frames keep mac80211's value. */
	unicast_dur = !is_multicast_ether_addr(wlhdr->addr1) &&
		      !ieee80211_is_pspoll(fctl) &&
		      !ieee80211_has_morefrags(fctl);
	if (mcs >= 0 && unicast_dur && wlhdr->duration_id == 0)
		((struct ieee80211_hdr *)fragment_data)->duration_id =
			b43_ack_duration(dev, info, b43_ht_mcs[mcs].ref_rate,
					 true, ap);

	/* Calculate duration for fallback rate */
	if ((mcs >= 0 || mcs_fb >= 0) && unicast_dur) {
		txhdr->dur_fb = mcs_fb >= 0 ?
			b43_ack_duration(dev, info,
					 b43_ht_mcs[mcs_fb].ref_rate, true, ap) :
			b43_ack_duration(dev, info, fbrate->bitrate,
					 b43_is_ofdm_rate(fbrate->hw_value),
					 ap);
	} else if (mcs >= 0 || mcs_fb >= 0) {
		txhdr->dur_fb = wlhdr->duration_id;
	} else if ((rate_fb == rate) ||
	    (wlhdr->duration_id & cpu_to_le16(0x8000)) ||
	    (wlhdr->duration_id == cpu_to_le16(0))) {
		/* If the fallback rate equals the normal rate or the
		 * dur_id field contains an AID, CFP magic or 0,
		 * use the original dur_id field. */
		txhdr->dur_fb = wlhdr->duration_id;
	} else {
		txhdr->dur_fb = ieee80211_generic_frame_duration(
			dev->wl->hw, info->control.vif, info->band,
			fragment_len, fbrate);
	}

	plcp_fragment_len = fragment_len + FCS_LEN;
	if (use_encryption) {
		u8 key_idx = info->control.hw_key->hw_key_idx;
		struct b43_key *key;
		int wlhdr_len;
		size_t iv_len;

		B43_WARN_ON(key_idx >= ARRAY_SIZE(dev->key));
		key = &(dev->key[key_idx]);

		if (unlikely(!key->keyconf)) {
			/* This key is invalid. This might only happen
			 * in a short timeframe after machine resume before
			 * we were able to reconfigure keys.
			 * Drop this packet completely. Do not transmit it
			 * unencrypted to avoid leaking information. */
			return -ENOKEY;
		}

		/* Hardware appends ICV. */
		plcp_fragment_len += info->control.hw_key->icv_len;

		key_idx = b43_kidx_to_fw(dev, key_idx);
		mac_ctl |= (key_idx << B43_TXH_MAC_KEYIDX_SHIFT) &
			   B43_TXH_MAC_KEYIDX;
		mac_ctl |= (key->algorithm << B43_TXH_MAC_KEYALG_SHIFT) &
			   B43_TXH_MAC_KEYALG;
		wlhdr_len = ieee80211_hdrlen(fctl);
		if (key->algorithm == B43_SEC_ALGO_TKIP) {
			u16 phase1key[5];
			int i;
			/* we give the phase1key and iv16 here, the key is stored in
			 * shm. With that the hardware can do phase 2 and encryption.
			 */
			ieee80211_get_tkip_p1k(info->control.hw_key, skb_frag, phase1key);
			/* phase1key is in host endian. Copy to little-endian txhdr->iv. */
			for (i = 0; i < 5; i++) {
				txhdr->iv[i * 2 + 0] = phase1key[i];
				txhdr->iv[i * 2 + 1] = phase1key[i] >> 8;
			}
			/* iv16 */
			memcpy(txhdr->iv + 10, ((u8 *) wlhdr) + wlhdr_len, 3);
		} else {
			iv_len = min_t(size_t, info->control.hw_key->iv_len,
				     ARRAY_SIZE(txhdr->iv));
			memcpy(txhdr->iv, ((u8 *) wlhdr) + wlhdr_len, iv_len);
		}
	}
	switch (dev->fw.hdr_format) {
	case B43_FW_HDR_598:
		if (mcs >= 0)
			b43_generate_plcp_hdr_ht(&txhdr->format_598.plcp,
						 plcp_fragment_len, mcs, sgi);
		else
			b43_generate_plcp_hdr((struct b43_plcp_hdr4 *)(&txhdr->format_598.plcp),
					      plcp_fragment_len, rate);
		break;
	case B43_FW_HDR_351:
		b43_generate_plcp_hdr((struct b43_plcp_hdr4 *)(&txhdr->format_351.plcp),
				      plcp_fragment_len, rate);
		break;
	case B43_FW_HDR_410:
		b43_generate_plcp_hdr((struct b43_plcp_hdr4 *)(&txhdr->format_410.plcp),
				      plcp_fragment_len, rate);
		break;
	}
	if (mcs_fb >= 0)
		b43_generate_plcp_hdr_ht(&txhdr->plcp_fb, plcp_fragment_len,
					 mcs_fb, sgi_fb);
	else
		b43_generate_plcp_hdr((struct b43_plcp_hdr4 *)(&txhdr->plcp_fb),
				      plcp_fragment_len, rate_fb);

	/* HT mixed format: L-SIG length for legacy stations (brcmsmac fills
	 * the same two fields) */
	if (mcs >= 0)
		txhdr->mimo_modelen = cpu_to_le16(
			b43_ht_lsig_len(plcp_fragment_len, mcs, sgi));
	if (mcs_fb >= 0)
		txhdr->mimo_ratelen_fb = cpu_to_le16(
			b43_ht_lsig_len(plcp_fragment_len, mcs_fb, sgi_fb));

	/* Extra Frame Types */
	if (mcs_fb >= 0)
		extra_ft |= B43_TXH_EFT_FB_HT;
	else if (rate_fb_ofdm)
		extra_ft |= B43_TXH_EFT_FB_OFDM;
	else
		extra_ft |= B43_TXH_EFT_FB_CCK;

	/* Set channel radio code. Note that the micrcode ORs 0x100 to
	 * this value before comparing it to the value in SHM, if this
	 * is a 5Ghz packet.
	 */
	txhdr->chan_radio_code = phy->channel;

	/* PHY TX Control word */
	if (mcs >= 0)
		phy_ctl |= B43_TXH_PHY_ENC_HT; /* mixed format: no short flag */
	else if (rate_ofdm)
		phy_ctl |= B43_TXH_PHY_ENC_OFDM;
	else
		phy_ctl |= B43_TXH_PHY_ENC_CCK;
	if (mcs < 0 &&
	    info->control.rates[0].flags & IEEE80211_TX_RC_USE_SHORT_PREAMBLE)
		phy_ctl |= B43_TXH_PHY_SHORTPRMBL;

	switch (b43_ieee80211_antenna_sanitize(dev, 0)) {
	case 0: /* Default */
		phy_ctl |= B43_TXH_PHY_ANT01AUTO;
		break;
	case 1: /* Antenna 0 */
		phy_ctl |= B43_TXH_PHY_ANT0;
		break;
	case 2: /* Antenna 1 */
		phy_ctl |= B43_TXH_PHY_ANT1;
		break;
	case 3: /* Antenna 2 */
		phy_ctl |= B43_TXH_PHY_ANT2;
		break;
	case 4: /* Antenna 3 */
		phy_ctl |= B43_TXH_PHY_ANT3;
		break;
	default:
		B43_WARN_ON(1);
	}
	if (phy->type == B43_PHYTYPE_LCN40) {
		phy_ctl &= ~B43_TXH_PHY_ANT;
		phy_ctl |= B43_TXH_PHY_LCN40_CORE0;
	}

	/* MAC control */
	if (!(info->flags & IEEE80211_TX_CTL_NO_ACK))
		mac_ctl |= B43_TXH_MAC_ACK;
	/* use hardware sequence counter as the non-TID counter */
	if (info->flags & IEEE80211_TX_CTL_ASSIGN_SEQ)
		mac_ctl |= B43_TXH_MAC_HWSEQ;
	if (info->flags & IEEE80211_TX_CTL_FIRST_FRAGMENT)
		mac_ctl |= B43_TXH_MAC_STMSDU;
	if (!phy->gmode)
		mac_ctl |= B43_TXH_MAC_5GHZ;

	/* Overwrite rates[0].count to make the retry calculation
	 * in the tx status easier. need the actual retry limit to
	 * detect whether the fallback rate was used.
	 */
	if ((rates[0].flags & IEEE80211_TX_RC_USE_RTS_CTS) ||
	    (rates[0].count <= dev->wl->hw->conf.long_frame_max_tx_count)) {
		rates[0].count = dev->wl->hw->conf.long_frame_max_tx_count;
		mac_ctl |= B43_TXH_MAC_LONGFRAME;
	} else {
		rates[0].count = dev->wl->hw->conf.short_frame_max_tx_count;
	}

	/* Generate the RTS or CTS-to-self frame */
	if ((rates[0].flags & IEEE80211_TX_RC_USE_RTS_CTS) ||
	    (rates[0].flags & IEEE80211_TX_RC_USE_CTS_PROTECT)) {
		unsigned int len;
		struct ieee80211_hdr *hdr;
		int rts_rate, rts_rate_fb;
		int rts_rate_ofdm, rts_rate_fb_ofdm;
		struct b43_plcp_hdr6 *plcp;
		struct ieee80211_rate *rts_cts_rate;

		rts_cts_rate = ieee80211_get_rts_cts_rate(dev->wl->hw, info);

		rts_rate = rts_cts_rate ? rts_cts_rate->hw_value : B43_CCK_RATE_1MB;
		rts_rate_ofdm = b43_is_ofdm_rate(rts_rate);
		rts_rate_fb = b43_calc_fallback_rate(rts_rate, phy->gmode);
		rts_rate_fb_ofdm = b43_is_ofdm_rate(rts_rate_fb);

		if (rates[0].flags & IEEE80211_TX_RC_USE_CTS_PROTECT) {
			struct ieee80211_cts *cts;

			switch (dev->fw.hdr_format) {
			case B43_FW_HDR_598:
				cts = (struct ieee80211_cts *)
					(txhdr->format_598.rts_frame);
				break;
			case B43_FW_HDR_351:
				cts = (struct ieee80211_cts *)
					(txhdr->format_351.rts_frame);
				break;
			case B43_FW_HDR_410:
				cts = (struct ieee80211_cts *)
					(txhdr->format_410.rts_frame);
				break;
			}
			ieee80211_ctstoself_get(dev->wl->hw, info->control.vif,
						fragment_data, fragment_len,
						info, cts);
			mac_ctl |= B43_TXH_MAC_SENDCTS;
			len = sizeof(struct ieee80211_cts);
		} else {
			struct ieee80211_rts *rts;

			switch (dev->fw.hdr_format) {
			case B43_FW_HDR_598:
				rts = (struct ieee80211_rts *)
					(txhdr->format_598.rts_frame);
				break;
			case B43_FW_HDR_351:
				rts = (struct ieee80211_rts *)
					(txhdr->format_351.rts_frame);
				break;
			case B43_FW_HDR_410:
				rts = (struct ieee80211_rts *)
					(txhdr->format_410.rts_frame);
				break;
			}
			ieee80211_rts_get(dev->wl->hw, info->control.vif,
					  fragment_data, fragment_len,
					  info, rts);
			mac_ctl |= B43_TXH_MAC_SENDRTS;
			len = sizeof(struct ieee80211_rts);
		}
		len += FCS_LEN;

		/* Generate the PLCP headers for the RTS/CTS frame */
		switch (dev->fw.hdr_format) {
		case B43_FW_HDR_598:
			plcp = &txhdr->format_598.rts_plcp;
			break;
		case B43_FW_HDR_351:
			plcp = &txhdr->format_351.rts_plcp;
			break;
		case B43_FW_HDR_410:
			plcp = &txhdr->format_410.rts_plcp;
			break;
		}
		b43_generate_plcp_hdr((struct b43_plcp_hdr4 *)plcp,
				      len, rts_rate);
		plcp = &txhdr->rts_plcp_fb;
		b43_generate_plcp_hdr((struct b43_plcp_hdr4 *)plcp,
				      len, rts_rate_fb);

		switch (dev->fw.hdr_format) {
		case B43_FW_HDR_598:
			hdr = (struct ieee80211_hdr *)
				(&txhdr->format_598.rts_frame);
			break;
		case B43_FW_HDR_351:
			hdr = (struct ieee80211_hdr *)
				(&txhdr->format_351.rts_frame);
			break;
		case B43_FW_HDR_410:
			hdr = (struct ieee80211_hdr *)
				(&txhdr->format_410.rts_frame);
			break;
		}
		txhdr->rts_dur_fb = hdr->duration_id;

		if (rts_rate_ofdm) {
			extra_ft |= B43_TXH_EFT_RTS_OFDM;
			txhdr->phy_rate_rts =
			    b43_plcp_get_ratecode_ofdm(rts_rate);
		} else {
			extra_ft |= B43_TXH_EFT_RTS_CCK;
			txhdr->phy_rate_rts =
			    b43_plcp_get_ratecode_cck(rts_rate);
		}
		if (rts_rate_fb_ofdm)
			extra_ft |= B43_TXH_EFT_RTSFB_OFDM;
		else
			extra_ft |= B43_TXH_EFT_RTSFB_CCK;

		if (rates[0].flags & IEEE80211_TX_RC_USE_RTS_CTS &&
		    fill_phy_ctl1) {
			txhdr->phy_ctl1_rts = cpu_to_le16(
				b43_generate_tx_phy_ctl1(dev, rts_rate));
			txhdr->phy_ctl1_rts_fb = cpu_to_le16(
				b43_generate_tx_phy_ctl1(dev, rts_rate_fb));
		}
	}

	/* Magic cookie */
	switch (dev->fw.hdr_format) {
	case B43_FW_HDR_598:
		txhdr->format_598.cookie = cpu_to_le16(cookie);
		break;
	case B43_FW_HDR_351:
		txhdr->format_351.cookie = cpu_to_le16(cookie);
		break;
	case B43_FW_HDR_410:
		txhdr->format_410.cookie = cpu_to_le16(cookie);
		break;
	}

	if (fill_phy_ctl1) {
		txhdr->phy_ctl1 = cpu_to_le16(mcs >= 0 ?
			b43_generate_tx_phy_ctl1_ht(mcs) :
			b43_generate_tx_phy_ctl1(dev, rate));
		txhdr->phy_ctl1_fb = cpu_to_le16(mcs_fb >= 0 ?
			b43_generate_tx_phy_ctl1_ht(mcs_fb) :
			b43_generate_tx_phy_ctl1(dev, rate_fb));
	}

	/*
	 * Part of an A-MPDU, marked as brcmsmac does (ampdu.c): position in
	 * the MAC control word; null delimiters after the frame in the last
	 * byte of the RTS fallback PLCP; and in the frame that opens it, the
	 * PLCP and L-SIG lengths of the whole A-MPDU and the HT-SIG
	 * aggregation bit. Only the opening frame may start an MSDU burst or
	 * carry RTS/CTS.
	 */
	if (ap && mcs >= 0 && dev->fw.hdr_format == B43_FW_HDR_598) {
		/* wl fills these in every frame of an A-MPDU, also when it
		 * builds the A-MPDU itself; with them at 0 the microcode
		 * ended in PHY TX errors (Pavilion, 2026-12-12). The frame
		 * count goes in both bytes; no fallback byte limit for a
		 * legacy fallback rate. */
		txhdr->format_598.ampdu_seq_ctl = wlhdr->seq_ctrl;
		txhdr->format_598.max_n_mpdus =
			cpu_to_le16(ap->max_frames << 8 | ap->max_frames);
		txhdr->format_598.max_a_bytes_mrt = cpu_to_le16(ap->max_bytes);
		txhdr->format_598.max_a_bytes_fbr =
			cpu_to_le16(mcs_fb >= 0 ? ap->max_bytes_fb : 0);
		mac_ctl &= ~B43_TXH_MAC_AMPDU;
		mac_ctl |= (u32)ap->pos << 9;
		if (!ap->start)
			mac_ctl &= ~(B43_TXH_MAC_STMSDU | B43_TXH_MAC_SENDRTS |
				     B43_TXH_MAC_SENDCTS);
		txhdr->rts_plcp_fb.raw[5] = ap->pos == B43_AMPDU_POS_LAST ?
					    0 : ap->ndelim;
		if (ap->start) {
			txhdr->format_598.preload_size = cpu_to_le16(ap->preload);
			b43_generate_plcp_hdr_ht(&txhdr->format_598.plcp,
						 ap->len, mcs, sgi);
			txhdr->format_598.plcp.raw[3] |= B43_HTSIG2_AGGREGATION;
			txhdr->mimo_modelen = cpu_to_le16(
				b43_ht_lsig_len(ap->len, mcs, sgi));
			if (mcs_fb >= 0)
				txhdr->mimo_ratelen_fb = cpu_to_le16(
					b43_ht_lsig_len(ap->len, mcs_fb,
							sgi_fb));
		}
	}

	/* Apply the bitfields */
	txhdr->mac_ctl = cpu_to_le32(mac_ctl);
	txhdr->phy_ctl = cpu_to_le16(phy_ctl);
	txhdr->extra_ft = extra_ft;

	return 0;
}

static s8 b43_rssi_postprocess(struct b43_wldev *dev,
			       u8 in_rssi, int ofdm,
			       int adjust_2053, int adjust_2050)
{
	struct b43_phy *phy = &dev->phy;
	struct b43_phy_g *gphy = phy->g;
	s32 tmp;

	switch (phy->radio_ver) {
	case 0x2050:
		if (ofdm) {
			tmp = in_rssi;
			if (tmp > 127)
				tmp -= 256;
			tmp *= 73;
			tmp /= 64;
			if (adjust_2050)
				tmp += 25;
			else
				tmp -= 3;
		} else {
			if (dev->dev->bus_sprom->
			    boardflags_lo & B43_BFL_RSSI) {
				if (in_rssi > 63)
					in_rssi = 63;
				B43_WARN_ON(phy->type != B43_PHYTYPE_G);
				tmp = gphy->nrssi_lt[in_rssi];
				tmp = 31 - tmp;
				tmp *= -131;
				tmp /= 128;
				tmp -= 57;
			} else {
				tmp = in_rssi;
				tmp = 31 - tmp;
				tmp *= -149;
				tmp /= 128;
				tmp -= 68;
			}
			if (phy->type == B43_PHYTYPE_G && adjust_2050)
				tmp += 25;
		}
		break;
	case 0x2060:
		if (in_rssi > 127)
			tmp = in_rssi - 256;
		else
			tmp = in_rssi;
		break;
	default:
		tmp = in_rssi;
		tmp -= 11;
		tmp *= 103;
		tmp /= 64;
		if (adjust_2053)
			tmp -= 109;
		else
			tmp -= 83;
	}

	return (s8) tmp;
}

/* Length of the PSDU in the PLCP header @plcp of a received frame. */
static unsigned int b43_rx_psdu_len(const u8 *plcp, u16 phystat0)
{
	switch (phystat0 & B43_RX_PHYST0_FTYPE) {
	case B43_RX_PHYST0_CCK:
		/* microseconds at a rate in 100 kbit/s; the length extension
		 * bit took a byte off at 11 Mbit/s */
		return get_unaligned_le16(plcp + 2) * (plcp[0] / 5) / 16 -
		       !!(plcp[1] & 0x80);
	case B43_RX_PHYST0_OFDM:
		return (get_unaligned_le32(plcp) >> 5) & 0xFFF;
	case B43_RX_PHYST0_PRE_N:
		return get_unaligned_le16(plcp + 1);
	}
	return 0;
}

/*
 * Received A-MSDUs, LCN40. The microcode hands an A-MSDU over in pieces, each
 * with the A-MSDU bit and its place in the aggregation type bits: the first
 * one with the PLCP, the 802.11 (and security) header and the first
 * subframe, then one per subframe, the last one with the MIC and the FCS.
 * Each piece may carry padding of its own, and only the last one the
 * status of the whole frame. Handed to mac80211 one by one, a piece looked
 * like a frame whose CCMP PN was random, and every later frame of its TID
 * was dropped as a replay: in the Wi-Fi 6 test router, which
 * aggregates TCP in A-MSDUs, no TCP data ever arrived while pings did.
 * They are put together here into the frame that was sent, under the last
 * piece's receive header, if as long as the first one's PLCP header says.
 * As b43-next does (github.com/aleferri/b43-next, b43_rx_amsdu(), GPL),
 * rewritten for this tree. Returns the frame, or NULL while incomplete or
 * dropped; *rxhdr may then point to a copy kept in @dev.
 */
static unsigned int b43_rx_amsdu_len(struct b43_wldev *dev,
				     const struct sk_buff *head)
{
	const struct b43_rxhdr_fw4 *first =
		(const struct b43_rxhdr_fw4 *)dev->rx_amsdu_hdr;
	unsigned int pad = (le32_to_cpu(first->format_598.mac_status) &
			    B43_RX_MAC_PADDING) ? 2 : 0;
	unsigned int len = 0;

	if (head->len >= pad + sizeof(struct b43_plcp_hdr6))
		len = b43_rx_psdu_len(head->data + pad,
				      le16_to_cpu(first->phy_status0));
	if (!len || len > IEEE80211_MAX_MPDU_LEN_HT_7935)
		return 0;
	return pad + sizeof(struct b43_plcp_hdr6) + len;
}

static struct sk_buff *b43_rx_amsdu(struct b43_wldev *dev,
				    struct sk_buff *skb, const void **rxhdr)
{
	struct b43_rxhdr_fw4 *keep = (struct b43_rxhdr_fw4 *)dev->rx_amsdu_hdr;
	u32 macstat = le32_to_cpu(((const struct b43_rxhdr_fw4 *)*rxhdr)->
				  format_598.mac_status);
	unsigned int type = (macstat & B43_RX_MAC_AGGTYPE) >> 17;
	struct sk_buff *head = dev->rx_amsdu;
	u32 pad;
	int need;

	BUILD_BUG_ON(sizeof(*keep) > sizeof(dev->rx_amsdu_hdr));
	if (type == B43_RX_AGG_FIRST || type == B43_RX_AGG_SINGLE) {
		if (head)
			dev_kfree_skb_any(head);
		dev->rx_amsdu = NULL;
		memcpy(keep, *rxhdr, sizeof(*keep));
		keep->format_598.mac_status =
			cpu_to_le32(macstat & ~(B43_RX_MAC_AMSDU |
						B43_RX_MAC_AGGTYPE));
		*rxhdr = keep;
		if (type == B43_RX_AGG_SINGLE)
			return skb;
		dev->rx_amsdu = skb;
		return NULL;
	}
	if (!head) {
		dev_kfree_skb_any(skb);
		return NULL;
	}
	if (macstat & B43_RX_MAC_PADDING) {
		if (skb->len < 2)
			goto drop;
		skb_pull(skb, 2);
	}
	if (head->len + skb->len > b43_rx_amsdu_len(dev, head))
		goto drop;
	need = skb->len - skb_tailroom(head);
	if (need > 0 && pskb_expand_head(head, 0, need, GFP_ATOMIC))
		goto drop;
	skb_put_data(head, skb->data, skb->len);
	dev_kfree_skb_any(skb);
	if (type != B43_RX_AGG_LAST)
		return NULL;

	dev->rx_amsdu = NULL;
	if (head->len != b43_rx_amsdu_len(dev, head))
		goto drop_head;
	/* the last piece's status, the first one's padding */
	pad = le32_to_cpu(keep->format_598.mac_status) & B43_RX_MAC_PADDING;
	memcpy(keep, *rxhdr, sizeof(*keep));
	keep->format_598.mac_status =
		cpu_to_le32((macstat & ~(B43_RX_MAC_AMSDU | B43_RX_MAC_AGGTYPE |
					 B43_RX_MAC_PADDING)) | pad);
	*rxhdr = keep;
	return head;

drop:
	dev_kfree_skb_any(skb);
	head = dev->rx_amsdu;
drop_head:
	b43dbg(dev->wl, "RX: dropping an incomplete A-MSDU\n");
	if (head)
		dev_kfree_skb_any(head);
	dev->rx_amsdu = NULL;
	return NULL;
}

void b43_rx_amsdu_free(struct b43_wldev *dev)
{
	if (dev->rx_amsdu)
		dev_kfree_skb_any(dev->rx_amsdu);
	dev->rx_amsdu = NULL;
}

/*
 * CRC of an HT-SIG (IEEE 802.11-2020, 19.3.9.4.4): CRC-8 with generator
 * x^8 + x^2 + x + 1 over bits 0-33 (HT-SIG1, then HT-SIG2 bits 0-9), the
 * register starting at all ones, sent complemented with c7 first in
 * HT-SIG2 bits 10-17. The PLCP bytes hold the bits least significant first.
 */
static bool b43_htsig_crc_ok(const u8 *htsig)
{
	u8 crc = 0xFF, sent;
	unsigned int i;

	for (i = 0; i < 34; i++) {
		u8 bit = (htsig[i / 8] >> (i % 8)) & 1;
		bool fb = ((crc >> 7) ^ bit) & 1;

		crc <<= 1;
		if (fb)
			crc ^= 0x07;
	}
	/* bits 34-41: c7 in the lowest one */
	sent = (htsig[4] >> 2) | (htsig[5] << 6);
	return bitrev8(~crc) == sent;
}

/*
 * The HT-SIG that describes an HT frame received by the LCN40 PHY, or NULL
 * if it is not valid. This PHY sets PLCPFV in PHY RX status 0 on HT frames
 * that are intact (good FCS, acknowledged by the microcode), so that bit
 * says nothing here and the HT-SIG's own CRC decides; brcmsmac does not look
 * at PLCPFV at all. b43 dropped them as PLCP failures, and mac80211 drops
 * those silently: nearly no HT frame got through. The MPDUs after the first
 * one of an A-MPDU come with the PLCP zeroed; they take the last good one.
 * Found in b43-next (github.com/aleferri/b43-next, xmit.c, GPL), which
 * judges the HT-SIG of LCN and LCN40 frames by its CRC; written anew here.
 */
static const u8 *b43_rx_lcn40_htsig(struct b43_wldev *dev, const u8 *plcp)
{
	if (!memchr_inv(plcp, 0, 6))
		return dev->rx_htsig_valid ? dev->rx_htsig : NULL;
	if (!b43_htsig_crc_ok(plcp))
		return NULL;
	memcpy(dev->rx_htsig, plcp, sizeof(dev->rx_htsig));
	dev->rx_htsig_valid = true;
	return plcp;
}

void b43_rx(struct b43_wldev *dev, struct sk_buff *skb, const void *_rxhdr)
{
	struct ieee80211_rx_status status;
	struct b43_plcp_hdr6 *plcp;
	struct ieee80211_hdr *wlhdr;
	const struct b43_rxhdr_fw4 *rxhdr = _rxhdr;
	__le16 fctl;
	u16 phystat0, phystat3;
	u16 chanstat, mactime;
	u32 macstat;
	u16 chanid;
	u8 phytype;
	int padding, rate_idx;

	memset(&status, 0, sizeof(status));

	if (dev->phy.type == B43_PHYTYPE_LCN40 &&
	    dev->fw.hdr_format == B43_FW_HDR_598 &&
	    (le32_to_cpu(rxhdr->format_598.mac_status) & B43_RX_MAC_AMSDU)) {
		skb = b43_rx_amsdu(dev, skb, &_rxhdr);
		if (!skb)
			return;
		rxhdr = _rxhdr;
	}

	/* Get metadata about the frame from the header. */
	phystat0 = le16_to_cpu(rxhdr->phy_status0);
	phystat3 = le16_to_cpu(rxhdr->phy_status3);
	switch (dev->fw.hdr_format) {
	case B43_FW_HDR_598:
		macstat = le32_to_cpu(rxhdr->format_598.mac_status);
		mactime = le16_to_cpu(rxhdr->format_598.mac_time);
		chanstat = le16_to_cpu(rxhdr->format_598.channel);
		break;
	case B43_FW_HDR_410:
	case B43_FW_HDR_351:
		macstat = le32_to_cpu(rxhdr->format_351.mac_status);
		mactime = le16_to_cpu(rxhdr->format_351.mac_time);
		chanstat = le16_to_cpu(rxhdr->format_351.channel);
		break;
	}

	if (unlikely(macstat & B43_RX_MAC_FCSERR)) {
		dev->wl->ieee_stats.dot11FCSErrorCount++;
		status.flag |= RX_FLAG_FAILED_FCS_CRC;
	}
	if (unlikely(phystat0 & (B43_RX_PHYST0_PLCPHCF | B43_RX_PHYST0_PLCPFV)))
		status.flag |= RX_FLAG_FAILED_PLCP_CRC;
	if (phystat0 & B43_RX_PHYST0_SHORTPRMBL)
		status.enc_flags |= RX_ENC_FLAG_SHORTPRE;
	if (macstat & B43_RX_MAC_DECERR) {
		/* Decryption with the given key failed.
		 * Drop the packet. We also won't be able to decrypt it with
		 * the key in software. */
		goto drop;
	}

	/* Skip PLCP and padding */
	padding = (macstat & B43_RX_MAC_PADDING) ? 2 : 0;
	if (unlikely(skb->len < (sizeof(struct b43_plcp_hdr6) + padding))) {
		b43dbg(dev->wl, "RX: Packet size underrun (1)\n");
		goto drop;
	}
	plcp = (struct b43_plcp_hdr6 *)(skb->data + padding);
	skb_pull(skb, sizeof(struct b43_plcp_hdr6) + padding);
	/* The skb contains the Wireless Header + payload data now */
	if (unlikely(skb->len < (2 + 2 + 6 /*minimum hdr */  + FCS_LEN))) {
		b43dbg(dev->wl, "RX: Packet size underrun (2)\n");
		goto drop;
	}
	wlhdr = (struct ieee80211_hdr *)(skb->data);
	fctl = wlhdr->frame_control;

	if (macstat & B43_RX_MAC_DEC) {
		unsigned int keyidx;
		int wlhdr_len;

		keyidx = ((macstat & B43_RX_MAC_KEYIDX)
			  >> B43_RX_MAC_KEYIDX_SHIFT);
		/* We must adjust the key index here. We want the "physical"
		 * key index, but the ucode passed it slightly different.
		 */
		keyidx = b43_kidx_to_raw(dev, keyidx);
		if (B43_WARN_ON(keyidx >= ARRAY_SIZE(dev->key)))
			goto drop;

		if (dev->key[keyidx].algorithm != B43_SEC_ALGO_NONE) {
			wlhdr_len = ieee80211_hdrlen(fctl);
			if (unlikely(skb->len < (wlhdr_len + 3))) {
				b43dbg(dev->wl,
				       "RX: Packet size underrun (3)\n");
				goto drop;
			}
			status.flag |= RX_FLAG_DECRYPTED;
		}
	}

	/* The 3-bit PHY type of the channel status cannot express LCN40 (0x0A). */
	if (dev->phy.type == B43_PHYTYPE_LCN40)
		phytype = B43_PHYTYPE_LCN40;
	else
		phytype = chanstat & B43_RX_CHAN_PHYTYPE;

	/* Link quality statistics */
	switch (phytype) {
	case B43_PHYTYPE_LCN40:
		/* Like the LCN family: the JSSI byte holds the signal in dBm. */
		status.signal = (s8)rxhdr->jssi;
		break;
	case B43_PHYTYPE_HT:
		/* TODO: is max the right choice? */
		status.signal = max_t(__s8,
			max(rxhdr->phy_ht_power0, rxhdr->phy_ht_power1),
			rxhdr->phy_ht_power2);
		break;
	case B43_PHYTYPE_N:
		/* Broadcom has code for min and avg, but always uses max */
		if (rxhdr->power0 == 16 || rxhdr->power0 == 32)
			status.signal = max(rxhdr->power1, rxhdr->power2);
		else
			status.signal = max(rxhdr->power0, rxhdr->power1);
		break;
	case B43_PHYTYPE_B:
	case B43_PHYTYPE_G:
	case B43_PHYTYPE_LP:
		status.signal = b43_rssi_postprocess(dev, rxhdr->jssi,
						  (phystat0 & B43_RX_PHYST0_OFDM),
						  (phystat0 & B43_RX_PHYST0_GAINCTL),
						  (phystat3 & B43_RX_PHYST3_TRSTATE));
		break;
	}

	if (phytype == B43_PHYTYPE_LCN40 &&
	    (phystat0 & B43_RX_PHYST0_FTYPE) == B43_RX_PHYST0_PRE_N) {
		/* HT: the PLCP field holds HT-SIG (see b43_generate_plcp_hdr_ht).
		 * The vendor driver reads type 2 as HT and 3 as VHT, which
		 * this PHY never receives: that one stays an invalid PLCP. */
		const u8 *htsig = b43_rx_lcn40_htsig(dev, plcp->raw);

		if (htsig && !(phystat0 & B43_RX_PHYST0_PLCPHCF))
			status.flag &= ~RX_FLAG_FAILED_PLCP_CRC;
		else
			htsig = plcp->raw;
		rate_idx = htsig[0] & 0x7F;
		status.encoding = RX_ENC_HT;
		if (htsig[0] & B43_HTSIG1_CBW40)
			status.bw = RATE_INFO_BW_40;
		if (htsig[3] & B43_HTSIG2_SHORT_GI)
			status.enc_flags |= RX_ENC_FLAG_SHORT_GI;
		if (rate_idx > 76) {
			/* not an MCS: treat it as a corrupted PLCP below */
			status.encoding = RX_ENC_LEGACY;
			rate_idx = -1;
		}
	} else if (phytype == B43_PHYTYPE_LCN40 &&
		   (phystat0 & B43_RX_PHYST0_FTYPE) == B43_RX_PHYST0_STD_N) {
		rate_idx = -1;
	} else if (phystat0 & B43_RX_PHYST0_OFDM)
		rate_idx = b43_plcp_get_bitrate_idx_ofdm(plcp,
					!!(chanstat & B43_RX_CHAN_5GHZ));
	else
		rate_idx = b43_plcp_get_bitrate_idx_cck(plcp);
	if (unlikely(rate_idx == -1)) {
		/* PLCP seems to be corrupted.
		 * Drop the frame, if we are not interested in corrupted frames. */
		if (!(dev->wl->filter_flags & FIF_PLCPFAIL))
			goto drop;
	}
	status.rate_idx = rate_idx;
	status.antenna = !!(phystat0 & B43_RX_PHYST0_ANT);

	/*
	 * All frames on monitor interfaces and beacons always need a full
	 * 64-bit timestamp. Monitor interfaces need it for diagnostic
	 * purposes and beacons for IBSS merging.
	 * This code assumes we get to process the packet within 16 bits
	 * of timestamp, i.e. about 65 milliseconds after the PHY received
	 * the first symbol.
	 */
	if (ieee80211_is_beacon(fctl) &&
	    ether_addr_equal_unaligned(wlhdr->addr3, dev->wl->bssid))
		WRITE_ONCE(dev->last_bss_beacon, jiffies);
	if (ieee80211_is_beacon(fctl) || dev->wl->radiotap_enabled) {
		u16 low_mactime_now;

		b43_tsf_read(dev, &status.mactime);
		low_mactime_now = status.mactime;
		status.mactime = status.mactime & ~0xFFFFULL;
		status.mactime += mactime;
		if (low_mactime_now <= mactime)
			status.mactime -= 0x10000;
		status.flag |= RX_FLAG_MACTIME_START;
	}

	chanid = (chanstat & B43_RX_CHAN_ID) >> B43_RX_CHAN_ID_SHIFT;
	switch (phytype) {
	case B43_PHYTYPE_G:
		status.band = NL80211_BAND_2GHZ;
		/* Somewhere between 478.104 and 508.1084 firmware for G-PHY
		 * has been modified to be compatible with N-PHY and others.
		 */
		if (dev->fw.rev >= 508)
			status.freq = ieee80211_channel_to_frequency(chanid, status.band);
		else
			status.freq = chanid + 2400;
		break;
	case B43_PHYTYPE_N:
	case B43_PHYTYPE_LP:
	case B43_PHYTYPE_HT:
	case B43_PHYTYPE_LCN40:
		/* chanid is the SHM channel cookie. Which is the plain
		 * channel number in b43. */
		if (chanstat & B43_RX_CHAN_5GHZ)
			status.band = NL80211_BAND_5GHZ;
		else
			status.band = NL80211_BAND_2GHZ;
		status.freq =
			ieee80211_channel_to_frequency(chanid, status.band);
		break;
	default:
		B43_WARN_ON(1);
		goto drop;
	}

	memcpy(IEEE80211_SKB_RXCB(skb), &status, sizeof(status));
	ieee80211_rx_ni(dev->wl->hw, skb);

#if B43_DEBUG
	dev->rx_count++;
#endif
	return;
drop:
	dev_kfree_skb_any(skb);
}

void b43_handle_txstatus(struct b43_wldev *dev,
			 const struct b43_txstatus *status)
{
	b43_debugfs_log_txstat(dev, status);

	/*
	 * LCN40 A-MPDU TX: any status of an A-MPDU completes it, intermediate
	 * ones too, as b43-next does (b43_handle_txstatus()); the frames not
	 * in a block ack are sent again. After a PHY TX error microcode 832
	 * gives only an intermediate status with suppression reason 3, and
	 * waiting for a final one stopped TX until the restart a second
	 * later (22 restarts in one test). A final status that still comes
	 * for an A-MPDU already completed matches no frame and is dropped.
	 */
	if (status->intermediate &&
	    !(status->for_ampdu &&
	      ieee80211_hw_check(dev->wl->hw, AMPDU_AGGREGATION)))
		return;
	if (status->for_ampdu && status->supp_reason == B43_TXST_SUPP_PREV &&
	    ieee80211_hw_check(dev->wl->hw, AMPDU_AGGREGATION))
		b43_ampdu_tx_suppressed(dev);
	/* A-MPDU second packages are read with the first one (see
	 * handle_irq_transmit_status); without lcn40_ampdu_tx none come. */
	if (status->for_ampdu &&
	    !ieee80211_hw_check(dev->wl->hw, AMPDU_AGGREGATION))
		return;
	if (!status->acked)
		dev->wl->ieee_stats.dot11ACKFailureCount++;
	if (status->rts_count) {
		if (status->rts_count == 0xF)	//FIXME
			dev->wl->ieee_stats.dot11RTSFailureCount++;
		else
			dev->wl->ieee_stats.dot11RTSSuccessCount++;
	}

	if (b43_using_pio_transfers(dev))
		b43_pio_handle_txstatus(dev, status);
	else
		b43_dma_handle_txstatus(dev, status);

	b43_phy_txpower_check(dev, 0);
}

/* Fill out the mac80211 TXstatus report based on the b43-specific
 * txstatus report data. This returns a boolean whether the frame was
 * successfully transmitted. */
bool b43_fill_txstatus_report(struct b43_wldev *dev,
			      struct ieee80211_tx_info *report,
			      const struct b43_txstatus *status)
{
	bool frame_success = true;
	int retry_limit;

	/* preserve the confiured retry limit before clearing the status
	 * The xmit function has overwritten the rc's value with the actual
	 * retry limit done by the hardware */
	retry_limit = report->status.rates[0].count;
	ieee80211_tx_info_clear_status(report);

	if (status->acked) {
		/* The frame was ACKed. */
		report->flags |= IEEE80211_TX_STAT_ACK;
	} else {
		/* The frame was not ACKed... */
		if (!(report->flags & IEEE80211_TX_CTL_NO_ACK)) {
			/* ...but we expected an ACK. */
			frame_success = false;
		}
	}
	if (status->frame_count == 0) {
		/* The frame was not transmitted at all. */
		report->status.rates[0].count = 0;
	} else if (status->rts_count > dev->wl->hw->conf.short_frame_max_tx_count) {
		/*
		 * If the short retries (RTS, not data frame) have exceeded
		 * the limit, the hw will not have tried the selected rate,
		 * but will have used the fallback rate instead.
		 * Don't let the rate control count attempts for the selected
		 * rate in this case, otherwise the statistics will be off.
		 */
		report->status.rates[0].count = 0;
		report->status.rates[1].count = status->frame_count;
	} else {
		if (status->frame_count > retry_limit) {
			report->status.rates[0].count = retry_limit;
			report->status.rates[1].count = status->frame_count -
					retry_limit;

		} else {
			report->status.rates[0].count = status->frame_count;
			report->status.rates[1].idx = -1;
		}
	}

	return frame_success;
}

/* Stop any TX operation on the device (suspend the hardware queues) */
void b43_tx_suspend(struct b43_wldev *dev)
{
	if (b43_using_pio_transfers(dev))
		b43_pio_tx_suspend(dev);
	else
		b43_dma_tx_suspend(dev);
}

/* Resume any TX operation on the device (resume the hardware queues) */
void b43_tx_resume(struct b43_wldev *dev)
{
	if (b43_using_pio_transfers(dev))
		b43_pio_tx_resume(dev);
	else
		b43_dma_tx_resume(dev);
}
