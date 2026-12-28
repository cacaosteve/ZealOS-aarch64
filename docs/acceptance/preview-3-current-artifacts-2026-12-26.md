# Current Preview 3 candidate artifacts — 2026-12-26

These are fresh local candidate artifacts built from the current dirty
worktree. They are not published release assets and are not built from a clean
release commit.

## Latest current-tree build — 2026-12-26

These new artifacts were rebuilt from the dirty development tree after the
latest complete source-catalog and module-context checks. They are the current
local outputs:

| Artifact | Size | SHA-256 |
| --- | ---: | --- |
| `build/zealos-aarch64-preview3-dev-2026-12-26-latest.iso` | 116 MiB | `7651d1fba436e43f45742ac32fdf658e99207929389aa0bd30fee788bc0ba4c8` |
| `build/zealos-pi4b-preview3-dev-2026-12-26-latest.img` | 1,024 MiB | `f289577141b4e68025759202e2f889beca3a5e3269e19b541a8f1fa26932ca5b` |

The ISO was built with `make iso ISO=build/zealos-aarch64-preview3-dev-2026-12-26-latest.iso`.
The Pi image was built with
`make pi-image PI_FIRMWARE_ROOT=build/pftf-rpi4-v1.53 PI_IMAGE=build/zealos-pi4b-preview3-dev-2026-12-26-latest.img PI_IMAGE_SIZE_MIB=1024`.
The Pi builder verified the data partition, native/recovery ELF identity and
bounds, two-entry boot chain, and 1,097 source modules. The builders did not
flash physical media. The fresh ISO then passed `FW_VARS_IN=build/edk2-vars.fd
make check-iso-installer ISO=build/zealos-aarch64-preview3-dev-2026-12-26.iso`:
live boot, desktop markers, full install-image read-back, installed boot,
Stadium assets, VirtIO sound capture, source save/load, and persistence after a
QEMU reboot all passed using a disposable VirtIO target disk and SCSI CD ISO.
This is automated QEMU acceptance, not a live UTM GUI run. The newly built Pi
image has not had guest runtime acceptance. The ISO test logs are
`build/check-iso-installer-live.log` (`630703b137ab527e28909800f4d293e157b2de6c28f759ead94af966e1c69eff`),
`build/check-iso-installer-disk-boot.log` (`8bfa9c48e609b810e01036c2a0cf1c594eadac9aa072822991e0d84a4c0b4ff2`), and
`build/check-iso-installer-reboot.log` (`b1ec3627cf1042930bca6d15a057dce5ccc6ad8fce7577c2617ff42e3702354c`).

Current component fingerprints:

- `build/kernel.elf`: `aad5d07601bf152034f751a3344bd79f31045fb5aaee35c531ee53e238306337`
- `build/kernel-pi-desktop.elf`: `f634e9dd8d4c1aa514930c75e28991c7a968aea9e7be1ca2f2eba18b5217fd15`
- `build/sources.tar`: `22c080c9c9fbb02ed4f24553c306c3c106a1ea01e647ac265d7f519bdfa8b888`
- Source catalog JSON: `523776d4bea47243b53d5a2564599d9de491aabc37ffff9c25200137957e5c27`
- Source catalog transcript: `530e43db8cb7f92473f0346f4e12d3a9271581aead709e83de7b361439fed924`

`make check-block-device check-redsea-growth-transaction check-pi4-platform`
passed on this worktree. These are host tests; they do not verify the Pi
guest's directory growth or interruption recovery. The latest complete
340-entry source catalog passed with 258 isolated compiles, 16 architecture
exclusions, and 66 isolated-context blockers. Nineteen of those blockers now
have passing parent-context probes. Forty-seven still lack a passing named
context probe; one is `BackB.ZC`, reproduced as depending on the x86-only
`BackFA.ZC` module. The refreshed report is in
[`utm-source-catalog-2026-12-26.md`](utm-source-catalog-2026-12-26.md).

The Pi platform group was rerun on this candidate and passed. Its captured
transcript is `build/check-pi4-platform-preview3-latest.log`, SHA-256
`7cdf52ce19c7e6a0cf99f0eb18d5e4650a654b9ff57f8a6fa516d6aaff535214`.
The aggregate `check-stock-module-context` gate was also rerun after adding
the graphics, DolDoc, and x86 backend context probes as prerequisites.
Storage, DevInfo, the graphics source compiles, and both DolDoc source compiles
passed in their stock parent contexts. `BackA` and `BackC` compiled; `BackB`
stopped at `ICFConvert`, which comes from the x86 assembly-dependent `BackFA`
module. Compiler recovery, runtime, exception, task, math, and window probes
also passed. These compile-context checks do not establish full graphics
runtime parity or the complete stock compiler running on ARM64.

## Source and firmware inputs

- ARM64 repository HEAD: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`
- Pinned upstream ZealOS: `eee210f4379ba3d00b47507f336a158eefb2c993`
- `build/sources.tar`: SHA-256
  `22c080c9c9fbb02ed4f24553c306c3c106a1ea01e647ac265d7f519bdfa8b888`
- pftf/RPi4 UEFI v1.53 archive: SHA-256
  `ca9973e2a7a546b3df871cfb7382e656829114b6dfa424f40dc67cc90a217d88`

The firmware archive was downloaded from the official pftf/RPi4 v1.53 release
and matched the checksum in `docs/releases/third-party-notices.md`. Its
extracted files are under the ignored `build/pftf-rpi4-v1.53/` directory.

## Previous local artifact build

The following entries retain the earlier 2026-12-26 build details for
comparison. They are superseded by the refreshed artifacts above.

## UTM installer ISO

- Artifact `build/zealos-aarch64-preview3-devinfo-2026-12-26.iso`
- Size 116 MiB
- SHA-256 `32fda9a36455c4e91845b894707d59ab98d9f0615b7ee881750ee9e451bea4c1`

Built with `make iso ISO=build/zealos-aarch64-preview3-devinfo-2026-12-26.iso`.
The fresh ISO was then checked in disposable QEMU with a 1 GiB VirtIO target
disk. Live boot, desktop startup, install and full read-back verification,
installed boot, Stadium asset reads, large RedSea file write/read, source save
and reopen, VirtIO sound capture, and source/file persistence after reboot all
passed. The same end-to-end check then passed with the ISO attached as a NEC
USB CD, with a USB keyboard and tablet, installing to another disposable 1 GiB
VirtIO disk. The detailed guest transcripts are in the ignored build directory as
`build/check-iso-installer-devinfo-2026-12-26-{live,disk-boot,reboot}.log`.
The USB-attached run uses the `check-iso-usb-installer-devinfo-2026-12-26-*`
prefix. These are automated QEMU runs, not a live UTM GUI session.

The source disk template round-tripped through the sparse installer packer:
25 extents, 55,337,912 packed bytes from a 134,217,728-byte disk, with a
matching restored SHA-256 of
`8e5de8950428a0dc5ad9a96984387354e10e14349098292f14f1de729605b11c`.

## Raspberry Pi 4B image

- Artifact `build/zealos-pi4b-preview3-devinfo-2026-12-26.img`
- Size 1,024 MiB
- SHA-256 `ad1697ac710c921f6da391118ab1773ab4818ed212df5ba82708985273b5a916`

Built with `make pi-image PI_FIRMWARE_ROOT=build/pftf-rpi4-v1.53
PI_IMAGE_SIZE_MIB=1024 PI_IMAGE=build/zealos-pi4b-preview3-devinfo-2026-12-26.img`.
The image builder and staged payload checks passed: partition layout, native
and recovery ELF identity and bounds, two-entry boot chain, and all 1,094
source modules. The image contains writable RedSea storage and both source
banks. It was not opened as a physical device, flashed, or booted on Pi
hardware.

## Compatibility evidence

- The latest full `make check-program-catalog` source sweep passed with 340
  entries: 258 compiled, five intentional architecture exclusions, and 77
  isolated-context blockers. Both normal-load probes passed. The current
  transcript SHA-256 is
  `553c01bd25f093c7c39a1037bf7d546ec77f5c4a42252845af8b42109b1f1180`.
- `python3 scripts/check-upstream.py`,
  `python3 scripts/check-arm64-source.py`, and `git diff --check` passed.
- `FW_VARS_IN=build/edk2-vars.fd make check-serial` passed with the current
  source, completing 125 upstream and 98 frontend checks. Its guest transcript
  SHA-256 is `a114272f1cc58198fb260ae2469f9ac820a44a553c5fcec73b91cdd6f3fff36b`.
- `make check-pi4-platform` passed the host-side Pi 4B platform tests,
  including PCIe/FDT, DMA, xHCI, FAT32 reads, USB input, framebuffer, block
  partition isolation, and SDHCI helpers, with AddressSanitizer and
  UndefinedBehaviorSanitizer enabled.
- The staged MakeSystem module context passed, including execution of
  `MemPageRep` and checks for the live AArch64 translation-register output.
  Its evidence and scope are recorded in
  [`utm-devinfo-makesystem-2026-12-26.md`](utm-devinfo-makesystem-2026-12-26.md).
- The broader compatibility probes and their limitations are documented in
  [`utm-regression-2026-12-26.md`](utm-regression-2026-12-26.md) and
  [`utm-source-catalog-2026-12-26.md`](utm-source-catalog-2026-12-26.md).

The CPU-0-only scheduler, full stock startup, remaining source-compatibility
gaps, and physical Pi acceptance remain open. Checksums for the fresh local
images are in
[`preview-3-current-artifacts-2026-12-26-SHA256SUMS.txt`](preview-3-current-artifacts-2026-12-26-SHA256SUMS.txt).
No physical media was modified.
