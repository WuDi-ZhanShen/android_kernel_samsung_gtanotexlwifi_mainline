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

Do not flash the current BOOT OTA into an unrelated ROM. Its installer checks the exact SYSTEM partition hash. For another ROM, integrate this kernel and the appropriate DTB with that ROM's ramdisk, module loading and vendor configuration, then validate each driver. The loader source comes from alessandro-fontana/android_external_gtaxl-loader commit b6d03feb8e0036a9ed1d0bd5c982d522ee85213b.

p580/modules contains the separate P580 battery monitor source. Board firmware is external and is not embedded here. No KernelSU is included.

## Development status

The Android development device has working S Pen and touch and has completed a signed BOOT update from an exFAT microSD card with the dedicated REC12. This does not certify every hardware feature. CPU/GPU limits and disabled deep idle are present in the tested board configuration. Hardware key backlight remains unavailable. File-based encryption is disabled in the Android adaptation and nonsecure KeyMint/Gatekeeper are used. These Android integration limitations should be addressed or clearly disclosed before a daily-use release.

This source publication is a development snapshot. Full-ROM packaging, a portable production ramdisk and a public Recovery image still need release validation.

## Build validation

On December 17, 2026 the source snapshot was independently built in Ubuntu with clang 18.1.3. Image, the rev02 DTB, in-tree modules and the external battery module completed. This confirms source buildability. The independently built Image and its matching battery module booted REC14 on SM-P580 rev02, installed a signed update from exFAT microSD and returned to Android. This test used the Recovery-specific DTB. The Android rev02 DTS uses nine separate strings for the LIS2HH12 mount matrix so dtc does not interpret a NUL followed by a digit as an octal escape. The default configuration has CONFIG_SERIAL_SAMSUNG_CONSOLE disabled. An empty restart command is handled as normal reboot, matching the NULL-command behavior.
