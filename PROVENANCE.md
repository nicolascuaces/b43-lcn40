# Provenance

This file says where each part of this repository comes from, what is deliberately
**not** in it, and how the work was done. It is meant to let you judge the legal and
technical status of the code before you reuse it.

## 1. Origin of each part

| Part | Origin | License |
|---|---|---|
| `driver/` (everything except the rows below) | The Linux kernel's `b43` driver (`drivers/net/wireless/broadcom/b43`), copied and modified. Copyright of the original authors (Martin Langer, Stefano Brivio, Michael Buesch, Gábor Stefanik, Rafał Miłecki and others) is kept in the file headers. | Per file: SPDX tag in each file (`GPL-2.0` or `GPL-2.0-or-later`) |
| `driver/lcn40/`, `driver/phy_lcn40.[ch]` | Original work of this project: a portable LCN40-PHY core and its glue to b43. | GPL-2.0-or-later |
| LCN40 additions in `driver/main.c`, `dma.c`, `xmit.c`, `b43.h`, ... | Original work of this project (HT, A-MPDU/A-MSDU, TX power, recalibration, stability fixes), written on top of the files above. Behaviour taken from the projects in section 2. | Same as the file they are in |
| `tools/` | Original scripts. They contain addresses and file formats of one specific Broadcom binary, but none of its data. | GPL-2.0-or-later |
| `docs/specs/` | Original prose specifications of the chip's programming interface (Spanish), the input from which the PHY core was written. | GPL-2.0-or-later |

Because the in-tree `b43` header files carry `GPL-2.0` (not "or later") tags, the
**combined module is GPL-2.0**. Files written for this project can be reused under
GPL-2.0-or-later. `MODULE_LICENSE("GPL")` is set. The license text is in `COPYING`.

## 2. Other open-source projects used

- **b43-next** (<https://github.com/aleferri/b43-next>), GPL-2.0-or-later. Copyright
  (c) 2026 Alessio Ferri, Andreas Wendleder, Erik Conijn, Ville Takio, plus the
  original b43 authors. Its design and code were consulted and, in places, adapted:
  receiving frames that span several DMA buffers (`dma_rx_frame_slots()` and
  `dma_rx_frame_complete()` in `driver/dma.c`), A-MSDU reception in pieces, the
  "aggregate everything" A-MPDU TX approach with bounded retries and intermediate
  status handling, and the write of the maximum RX frame length (SHM 0x20). Where code
  was adapted, the commit that did it names b43-next, and its copyright notice
  applies.
- **brcmsmac** (Linux, `drivers/net/wireless/broadcom/brcm80211/brcmsmac`), ISC
  license, Copyright (c) Broadcom Corporation. Read as a reference for how the same
  family of hardware is driven (for example the A-MPDU preload and underflow
  handling). We believe no source text was copied; the behaviour was reimplemented.
  If you find a passage that was, the ISC notice must be added, and ISC is compatible
  with the GPL.
- **b43-fwcutter** (GPL): the model for `tools/`.

## 3. What is NOT in this repository

- No Broadcom firmware, microcode, initial values, register lists, PHY tables, radio
  tables, regulatory (CLM) data or any other binary data from Broadcom.
- No copy of `wl`/`wlc_hybrid.o_shipped`, no disassembly, no decompiled code, no
  symbol dumps and no hardware traces.

All of that is read **at run time** from firmware files that each user extracts from
their own copy of Broadcom's driver with `tools/extract-firmware.sh`
(`ucode33_lcn40.fw`, `lcn400initvals33.fw`, `lcn400bsinitvals33.fw`,
`lcn40phy_rev3.fw`). Those files are Broadcom's data: use them with your own
hardware and do not redistribute them. The extractor checks the MD5 of the input file
(`6889dbd24abf8006de5cc6eddd138518`, `broadcom-wl-dkms` 6.30.223.271) and stops if it
does not match (override with `FORCE=1`, at your own risk).

The extractor names a handful of symbols of that binary (for example
`d11ucode33_lcn40`) and uses offsets into it, as b43-fwcutter does. The file
`tools/catalogo-listas-wl-6.30.223.271.tsv` lists only numeric locations (section,
offset, length) of register lists in that binary.

## 4. How the work was done

- The chip's behaviour was learned by (a) tracing the register accesses of Broadcom's
  `wl` driver on the author's laptop (Linux `mmiotrace`), (b) static analysis of the
  `wl` binary, and (c) the open-source drivers above.
- What was learned was written down as prose specifications (`docs/specs/`), and the
  PHY core (`driver/lcn40/`) was written from those specifications. The core was
  verified offline against the traces (same register writes as `wl` after init and
  after each channel change) and then on hardware.
- **This is not a strict two-party clean room.** The same person analysed the vendor
  binary and wrote the implementation; the separation is by artifact (the
  specifications are the interface), not by people. The register sequences in
  `driver/lcn40/lcn40_core.c` are facts about the hardware's programming interface,
  as in every open driver for undocumented hardware. If your use needs a stricter
  guarantee, have the code reviewed first.
- Large parts of the code, the specifications and the stability work were developed
  with the assistance of an AI model (Claude, by Anthropic), directed and checked by
  the author with tests on real hardware. The commit history of the development
  repository records this.

## 5. Known gaps in this provenance

- The vendor's per-channel regulatory transmit power limits are not included, so the
  driver cannot reproduce them (see README, Limitations).
- Only one binary version of `wl` is supported.
- Nothing here has been reviewed by a lawyer.

Broadcom, BCM43142 and HP are trademarks of their owners. This project is not
affiliated with them.
