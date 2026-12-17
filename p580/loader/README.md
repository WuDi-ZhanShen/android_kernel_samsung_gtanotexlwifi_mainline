# P580 rev02 ASV loader helper

`p580-asv.c` is a boot loader input, **not** a Linux kernel module or a voltage table for other devices. Based on LineageOS `alessandro-fontana/android_external_gtaxl-loader` at `b6d03feb8e0036a9ed1d0bd5c982d522ee85213b` (`asv.c`, GPL-2.0-only). Use its `loader.h`, libc and SMC conventions together with Linux libfdt. This does not replace S-BOOT. No raw fuse words are exported in the tree.

For a compatible P580 loader, build as an additional freestanding ARM64 source with `-mstrict-align -mgeneral-regs-only`. Call `int p580_asv(void *fdt)` once after enabling the MMU and opening a writable rev02 DT, before packing or jumping to Linux. The ECT must still be present at its reserved location. A negative result means **reject this boot** and return to the known working Recovery, not a fallback to a different tablet's voltage table. The positive result is the common BUCK2 target in microvolts. dev108 conveys it as `androidboot.p580_asv_uv` and checks actual regulator voltage against it before userspace handoff. Never substitute a constant for this result. The generic kernel build does not run this step.

The helper expects the exact rev02 OPP layout. It computes per-cluster votes, keeps a common CPU ceiling and one GPU/MIF/INT/DISP voltage, retains existing lower bounds and rejects out-of-range results. It does not raise clock limits. Physical testing so far is one 16 GB rev02 tablet only (BUCK2 775000 uV). Other chip bins, PMICs and firmware variants have **not** been verified on hardware. The helper is not part of REC14.

Run the synthetic test from the kernel root after building, with Python 3, a host C compiler and `libfdt-dev`:

```sh
python3 p580/loader/test_asv.py "${OUT:-$PWD/out/p580}/arch/arm64/boot/dts/exynos/exynos7870-gtanotexlwifi-rev02.dtb"
```

This simulates fuse reads and ECT contents and tests the real parser against the compiled tree. It exercises unequal cluster requests, a higher MIF floor, a higher GPU request and six rejection cases. It does not emulate the PMIC or certify electrical limits.
