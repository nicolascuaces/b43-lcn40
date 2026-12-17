// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * LCN40-PHY portable core: parser of the private data file
 * (b43/lcn40phy_rev3.fw, format defined by scripts/extraer_phy_lcn40.py).
 * The parsed structure points into the caller's buffer, which must stay
 * alive while the core is used.
 */
#include "lcn40.h"

#define HDR_LEN		8	/* magic, u16 version, u16 entries */
#define ENTRY_HDR_LEN	8	/* u16 type, u16 id, u32 length */

int lcn40_fw_parse(struct lcn40_fw *fw, const u8 *data, unsigned int len)
{
	unsigned int pos, n, i;

	memset(fw, 0, sizeof(*fw));
	if (len < HDR_LEN || memcmp(data, LCN40_FW_MAGIC, 4))
		return -EINVAL;
	if (lcn40_le16(data + 4) != LCN40_FW_VERSION)
		return -EINVAL;
	n = lcn40_le16(data + 6);
	pos = HDR_LEN;

	for (i = 0; i < n; i++) {
		unsigned int type, dlen;
		const u8 *d;

		if (len - pos < ENTRY_HDR_LEN)
			return -EINVAL;
		type = lcn40_le16(data + pos);
		dlen = lcn40_le32(data + pos + 4);
		d = data + pos + ENTRY_HDR_LEN;
		if (dlen > len - pos - ENTRY_HDR_LEN)
			return -EINVAL;

		switch (type) {
		case LCN40_FW_LIST:
			if (dlen < 4 || (dlen & 1) || fw->nlists >= LCN40_FW_MAX_LISTS)
				return -EINVAL;
			fw->lists[fw->nlists].key = lcn40_le32(d);
			fw->lists[fw->nlists].words = d + 4;
			fw->lists[fw->nlists].nwords = (dlen - 4) / 2;
			fw->nlists++;
			break;
		case LCN40_FW_TABLE: {
			struct lcn40_fw_table *t;

			if (dlen < 12 || fw->ntables >= LCN40_FW_MAX_TABLES)
				return -EINVAL;
			t = &fw->tables[fw->ntables];
			t->id = lcn40_le16(d);
			t->width = lcn40_le16(d + 2);
			t->offset = lcn40_le32(d + 4);
			t->count = lcn40_le32(d + 8);
			t->values = d + 12;
			if ((t->width != 8 && t->width != 16 && t->width != 32) ||
			    t->count > (dlen - 12) / (t->width / 8))
				return -EINVAL;
			fw->ntables++;
			break;
		}
		case LCN40_FW_RADIO_DEF:
			if (dlen & 3)
				return -EINVAL;
			fw->radio_def = d;
			fw->radio_def_n = dlen / 4;
			break;
		case LCN40_FW_CHANNELS:
			if (dlen % 12)
				return -EINVAL;
			fw->channels = d;
			fw->nchannels = dlen / 12;
			break;
		case LCN40_FW_BYTES:
			if (dlen < 4 || fw->nblobs >= LCN40_FW_MAX_BLOBS)
				return -EINVAL;
			fw->blobs[fw->nblobs].key = lcn40_le32(d);
			fw->blobs[fw->nblobs].data = d + 4;
			fw->blobs[fw->nblobs].len = dlen - 4;
			fw->nblobs++;
			break;
		case LCN40_FW_REPLAY:
			if (dlen < 4 || (dlen & 3) ||
			    fw->nreplays >= LCN40_FW_MAX_REPLAYS)
				return -EINVAL;
			fw->replays[fw->nreplays].key = lcn40_le32(d);
			fw->replays[fw->nreplays].data = d + 4;
			fw->replays[fw->nreplays].len = (dlen - 4) / 4;
			fw->nreplays++;
			break;
		default:
			/* Unknown entries are skipped (newer extractor). */
			break;
		}
		pos += ENTRY_HDR_LEN + ((dlen + 3) & ~3u);
		if (pos > len)
			return -EINVAL;
	}
	if (!fw->radio_def || !fw->channels || !fw->ntables)
		return -EINVAL;
	return 0;
}
