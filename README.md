# b43-lcn40: Broadcom BCM43142 (LCN40-PHY) support for the Linux b43 driver

An out-of-tree version of the Linux `b43` driver that adds the **BCM43142** Wi-Fi chip
(d11 core rev 33, LCN40-PHY rev 3, radio 2065, 2.4 GHz, 1x1). Until now this chip only
worked with Broadcom's proprietary `wl` driver.

> **Status: experimental.** It has been developed and tested on one machine only
> (HP Pavilion 14-al001la, Arch Linux, kernel 7.3.x, one 2.4 GHz router). Expect
> rough edges, and read [Limitations](#limitations) before using it.

## What works

- Scan, association and WPA2 on 2.4 GHz.
- 802.11n HT20, MCS 0-7, short guard interval.
- A-MPDU in both directions and A-MSDU reception.
- Transmit power control (own implementation) and periodic recalibration.
- About 35 Mbit/s down and 28 Mbit/s up (TCP, one router, 20 MHz). The chip's
  ceiling is 72 Mbit/s PHY rate.

## Limitations

- **Tested on a single laptop and a single router.** Other boards, other routers and
  other kernel versions are untested.
- 2.4 GHz only (the chip has no 5 GHz radio). No 40 MHz channels.
- **Power save, suspend/resume, Bluetooth coexistence and AP/monitor modes are
  untested.** Expect higher power use than with `wl`.
- **Transmit power limits.** Broadcom's per-channel regulatory limits (CLM data) are
  not available to this project, so the driver limits transmit power only with the
  board's SPROM values and the regulatory domain Linux gives it. On the test board
  the vendor limits were 2-4 dB below the SPROM ones. You are responsible for
  operating the radio within your local regulations.
- **Not verified on hardware:** the exact data file this README tells you to generate
  (without the vendor's per-channel limits and the diagnostic replays) was checked
  to be identical to the one used in testing apart from those two items, but it was
  not itself run on the laptop, and the final module with A-MPDU TX enabled by default
  was tested only with that option set by hand (same code).
- A port to other operating systems (for example a macOS kext) has not been started;
  see `docs/PORTING.md`.
- It replaces the in-tree `b43` module. This tree keeps every other PHY the stock
  driver supports, but only the BCM43142 has been tested.

## What you need

- Kernel headers for your running kernel, a C toolchain, `make`.
- Python 3 and binutils (`readelf`).
- **Broadcom's `wl` binary**, which this project cannot distribute: the file
  `wlc_hybrid.o_shipped` from `broadcom-wl-dkms` 6.30.223.271 (Arch Linux: the
  `broadcom-wl-dkms` package, `src/lib/wlc_hybrid.o_shipped`). It must have this MD5:
  `6889dbd24abf8006de5cc6eddd138518`.

## Install

```sh
# 1. Build and install the module (replaces the in-tree b43; originals are not touched)
make
sudo make install

# 2. Extract the firmware and PHY data from your own copy of Broadcom's file.
#    The result is Broadcom's data: use it for your own hardware, do not share it.
tools/extract-firmware.sh /path/to/wlc_hybrid.o_shipped firmware
sudo install -d /usr/lib/firmware/b43
sudo install -m 644 firmware/b43/* /usr/lib/firmware/b43/

# 3. Switch drivers (wl must not be loaded)
sudo modprobe -r wl b43
sudo modprobe b43
dmesg | grep -i b43      # expect: "Loading firmware version 832.127"
```

To use DKMS instead of step 1 (rebuilds on kernel updates):
`sudo cp -r . /usr/src/b43-lcn40-0.1 && sudo dkms install b43-lcn40/0.1` (see `dkms.conf`).
To go back to the stock driver: `sudo make uninstall`.

## Module parameters

| Parameter | Default | Meaning |
|---|---|---|
| `lcn40_ht` | 2 | 0 = no 802.11n, 1 = HT20, 2 = HT20 with short guard interval |
| `lcn40_ampdu_rx` | 1 | Accept A-MPDUs (block ack in the microcode) |
| `lcn40_ampdu_tx` | 1 | Send A-MPDUs. Set to 0 if you see "A-MPDU TX" restarts in `dmesg` |
| `lcn40_ampdu_pld_pct` | 50 | A-MPDU TX preload as % of the aggregate (see `docs/`) |
| `lcn40_ampdu_kick` | 1 | Null frame on VO when an A-MPDU status is overdue |
| `lcn40_recal` | 120 | Seconds between periodic recalibrations |
| `lcn40_rxstat` | 0 | Log the microcode's RX counters every second (debugging) |

## Layout

- `driver/`: the b43 source tree. The LCN40 code is in `driver/lcn40/` (portable PHY
  core, no Linux dependencies) and `driver/phy_lcn40.c` (glue to b43).
- `tools/`: scripts that extract firmware and PHY data from your copy of `wl`.
- `docs/specs/`: the specifications the PHY code was written from (in Spanish).
- `PROVENANCE.md`: where every part comes from, what is *not* included, and how the
  work was done. **Read it before reusing any of this code.**

## License

GPL-2.0, see `COPYING` and `PROVENANCE.md`. New code: Copyright (c) 2026 nicolascuaces
and contributors; the rest keeps the copyright of its original authors. This project is not affiliated with or
endorsed by Broadcom or HP. All trademarks belong to their owners. The software
transmits radio signals; it comes with no warranty.
