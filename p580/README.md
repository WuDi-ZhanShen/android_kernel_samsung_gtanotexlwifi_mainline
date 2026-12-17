# SM-P580 mainline Linux

Development snapshot for Samsung SM-P580 rev02, gtanotexlwifi, based on Linux 7.3.8.

## Source provenance

The starting snapshot is alessandro-fontana/linux-exynos7870 commit 405038d55f42f9389d614bd2060851ac3561141e. This repository contains the complete modified source tree. Upstream copyright notices and licenses are preserved. The root COPYING file describes the kernel license.

## Build

Use Ubuntu 24.04 or a compatible Linux environment. The tested toolchain is Ubuntu clang 18.1.3. Install dependencies with the following command.

```sh
sudo apt-get install clang lld llvm make gcc gcc-aarch64-linux-gnu bc bison flex libssl-dev libelf-dev dwarves device-tree-compiler rsync python3
bash p580/build.sh
```

OUT selects the output directory. JOBS controls parallelism. P580_DEBUG=1 enables the Samsung serial console through p580/configs/debug.fragment. The default kernel configuration disables this console. A bootloader must also supply a suitable console= parameter to use it.

The configuration is arch/arm64/configs/p580_mainline_defconfig. The rev02 board description is arch/arm64/boot/dts/exynos/exynos7870-gtanotexlwifi-rev02.dts. It is a flattened snapshot of the tested boot-time device tree with personal radio addresses, boot arguments and serial number removed. The smaller inherited P580 board descriptions remain available for development.

## Android integration

Image, DTB and modules are build outputs. Samsung S-BOOT needs the existing gtaxl loader and an appropriate Android boot image. An Android ROM additionally needs compatible vendor HALs, firmware, SELinux policy and init configuration. The kernel by itself does not provide those components.

Do not flash the current BOOT OTA into an unrelated ROM. Its installer checks the SYSTEM base hash (the exact LP image length for the dev107 base). For another ROM, integrate this kernel and the appropriate DTB with that ROM's ramdisk, module loading and vendor configuration, then validate each driver. The loader source comes from alessandro-fontana/android_external_gtaxl-loader commit b6d03feb8e0036a9ed1d0bd5c982d522ee85213b.

p580/modules contains the separate P580 battery monitor source. Board firmware is external and is not embedded here. No KernelSU is included.

## Development status

The Android development device has working S Pen and touch and has completed a signed BOOT update from an exFAT microSD card with the dedicated REC12. This does not certify every hardware feature. CPU/GPU limits and disabled deep idle are present in the tested board configuration. Hardware key backlight remains unavailable. File-based encryption is disabled in the Android adaptation and nonsecure KeyMint/Gatekeeper are used. These Android integration limitations should be addressed or clearly disclosed before a daily-use release.

This source publication is a development snapshot. The REC14 full-package installer passed the matching-base path on the development device. First installation on a different base and a portable production ramdisk still need validation.

## Build validation

On December 17, 2026 the source snapshot was independently built in Ubuntu with clang 18.1.3. Image, the rev02 DTB, in-tree modules and the external battery module completed. This confirms source buildability. The independently built Image and its matching battery module booted REC14 on SM-P580 rev02, installed a signed update from exFAT microSD and returned to Android. This test used the Recovery-specific DTB. The Android rev02 DTS uses nine separate strings for the LIS2HH12 mount matrix so dtc does not interpret a NUL followed by a digit as an octal escape. The default configuration has CONFIG_SERIAL_SAMSUNG_CONSOLE disabled. An empty restart command is handled as normal reboot, matching the NULL-command behavior.

## Optional Android media modules

After `bash p580/build.sh`, use the same OUT and toolchain with `bash p580/android-media/build.sh` (requires patch, kmod and llvm-strip). The script patches copies inside the output directory, not the kernel source. It builds these replacement modules:

- `$OUT/p580-android-media/mfc/s5p-mfc.ko`: MFC v10 standalone H.264 PPS handling across early STREAMOFF.
- `$OUT/p580-android-media/vcm/dw9807-vcm.ko`: request the P580 lens module VDDIO and VDD supplies together. Check the regulator wiring before using this on another board.

For the Android dev107 configuration, put these files in the ramdisk in place of the matching in-tree modules; do not load both versions. If using a modules tree, replace the files before running depmod for the exact kernel release. Handle module signing according to your ROM policy. The script does not install modules, change the base kernel or supply firmware. It is optional for Recovery.

Both rebuilt modules have the same vermagic and code sections as the ones packaged for Android dev107. The module files matched after excluding BTF metadata and the GNU build ID. The development DT and voltage tables are only tested on one 16 GB rev02 unit, not other revisions or chip bins.

## dev108 power integration

See [the optional per-chip ASV loader helper](loader/) for pre-kernel voltage selection. The battery module reports health from valid temperature/voltage measurements, uses the vendor hot/cold hysteresis thresholds and refreshes after resume. On battery the regular sampling interval is five seconds; external power retains two seconds. This monitor does not program the charger or change any current or voltage limits. The Android parent process also stops polling once startup pipes close. System suspend-to-idle and CPU core power-down are distinct: the latter remains disabled because of reported load lockups in the Exynos7870 DTS.

## dev109 read-only charger status

The external `p580-battery` module looks up the existing SM5703 MFD on the board by its shared `monitored-battery` phandle. It reads VBUS status, charger state and the programmed VBUS input limit. It does not claim the charger GPIO or interrupts, read interrupt latches, or change charge settings. Do not add the active `sm5703-charger` driver solely to get this telemetry. The programmed input limit (`input_current_limit` in µA on the online source) is **not** a negotiated port rating, a measurement of net battery current, or proof of thermal cut-off. An unavailable register read falls back to the previous gauge-based estimate. Temperature notifications now accumulate slow changes since the last notification.

Run `python3 p580/modules/test_battery.py` at the kernel root on Linux with a host C compiler and ASan/UBSan. The test substitutes register samples, not physical hardware. It covers simultaneous charging and battery discharge under load, unplug, VBUS faults, completion, input limit bounds, polling fallback and battery temperature hysteresis.

For suspend measurements, disconnect the USB data host. On this board an enabled USB ADB function holds `p580_usb_debug` to avoid losing the debug link during system suspend; disconnect or USB bus suspend releases it. The display being off does not establish system suspend. Compare Android elapsed and uptime deltas across an unplugged test. CPU power-down is still disabled.

On one SM-P580 rev02 running dev109, a PC USB connection reported a 450000 µA programmed input limit. The battery gauge briefly showed negative net current under boot load and positive current after settling, while the charger reported charging. Wall adapters, charge completion and thermal faults have not been verified on hardware. The first boot following a BOOT-only OTA restarted once with a persisted checkpoint-commit failure; the subsequent Android boot completed. This is not a release build.
