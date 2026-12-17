# Porting the LCN40 PHY core to another OS (macOS kext, BSD, ...)

This is a starting point for someone who wants to drive the BCM43142 from another
operating system. It describes what is portable and what is not. **Nobody has
tried a port yet**, and a port needs the actual chip to test on.

## What is portable

`driver/lcn40/` is a PHY/radio core in plain C with no Linux dependencies:

| File | Content |
|---|---|
| `lcn40.h` | Public interface, data structures, keys of the firmware file |
| `lcn40_port.h` | The only compatibility layer: types and a few helpers. It builds inside the Linux kernel and as a normal user-space program |
| `lcn40_core.c` | PHY init, channel change, calibrations, TX power, ACI mitigation, temperature/recalibration |
| `lcn40_fw.c` | Parser of the private data file (`lcn40phy_rev3.fw`) |

The core reaches the hardware only through `struct lcn40_hw` (callbacks you provide):
`phy_read/phy_write`, `radio_read/radio_write`, `shm_read/shm_write` (the microcode's
shared memory), `delay_us`, and optionally `dummy_tx`, `pmu_pll`, `btcx_hold`, `log`.
`driver/phy_lcn40.c` shows how b43 implements them.

Typical use: `lcn40_attach()` with the parsed data file, `lcn40_init(pi, channel)`,
`lcn40_set_channel()` on each channel change, `lcn40_watchdog()` about once a second,
`lcn40_txcal()` and `lcn40_set_txpower_limit()` as needed.

## What is not portable

Everything else in `driver/` is the Linux `b43` driver and depends on mac80211,
`bcma`, the DMA API and the Linux firmware loader. For another OS you have to provide:

1. **Bus and core access**: PCIe enumeration, the BCMA interconnect (selecting the
   d11, ChipCommon and PCIe cores, resets, PMU/PLL setup). See `driver/bus.c` and the
   `bcma` driver in the Linux kernel.
2. **The microcode**: upload `ucode33_lcn40.fw`, the initial values
   (`lcn400initvals33.fw`, `lcn400bsinitvals33.fw`) and start the MAC. See `b43_upload_*`
   and `b43_chip_init()` in `driver/main.c`.
3. **DMA rings** (64-bit descriptors, two slots per TX frame: header and data) and the
   TX/RX status path: `driver/dma.c`, `driver/xmit.c`.
4. **An 802.11 stack.** b43 is a "soft MAC": the host builds frames and handles
   association, security and rate control. On Linux that is mac80211. On macOS you would
   need the equivalent role (an `IO80211` family driver, or the approach of projects
   such as AirportItlwm); this is the hardest part and it is not covered here.
5. **The firmware files**: users extract them with `tools/extract-firmware.sh`; do not
   ship them.

## Documentation

`docs/specs/` (Spanish) describes the chip's programming interface as the project
understood it: register access, PHY init, channel change, calibrations, TX power, HT.
`phy-init.md` and `chanspec.md` are the best entry points, and `diseno-driver.md`
explains the split above.
