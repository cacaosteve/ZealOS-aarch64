# Preview 3 artifact build verification — 2026-12-25

## Inputs

Artifacts were rebuilt from ARM64 Git base
`0e734dd9630b9a96ff1ececfb3a633a52b1b4af0` with the recovered worktree
changes present. This is not a clean release revision. Pinned upstream ZealOS
is `eee210f4379ba3d00b47507f336a158eefb2c993`. The current source archive
SHA-256 is `74cad9019831fb44798428c9995178e5c0dd934bf44b40e006fe06604bc5642a`;
the desktop kernel SHA-256 is
`fac7a4a5b97343aabc132f4e0f898a14c06fe2bf66ac4c00ccb0f57f93359907`.
The Pi desktop kernel SHA-256 is
`4cef7bfd092496561b2ab09f03a57cf156c579844d417aeb7c0d0b67a75f15bb`; its
staged source archive matches the ISO and `build/sources.tar` byte-for-byte.

## UTM installer ISO

Built `build/zealos-aarch64-preview-3.iso`. `make check-iso-installer
ISO=build/zealos-aarch64-preview-3.iso` passed: live boot and desktop markers,
installer confirmation, complete disposable VirtIO disk read-back, installed
boot, Stadium generation, sound PCM capture, source save and reopen, reboot,
and reopening the saved source after reboot. ISO SHA-256:
`7bfed00d043a22e7b2eea3302d18e61f37d20ed791e6b05e3edbc9329cb77e98`.

This is automated QEMU acceptance evidence. It is not a fresh interactive UTM
GUI session.

## Raspberry Pi 4B image

Built `build/zealos-aarch64-pi4b-preview-3.img` as an 8192 MiB image using the
PFTF RPi4 UEFI v1.53 firmware bundle. The builder passed its image checks for
the partition map, boot payload, native/recovery ELF identity and bounds, boot
chain, and 1,081 source modules. The layout has a 512 MiB FAT32 boot partition
and a writable ZealOS data partition with RedSea `/Home` and `/Tmp` plus both
source banks. Image SHA-256:
`42ac25c5abf026c157564974262ea9cc7da502d9bf328f2d17158b192577cebb`.

The firmware archive was `RPi4_UEFI_Firmware_v1.53.zip`, SHA-256
`ca9973e2a7a546b3df871cfb7382e656829114b6dfa424f40dc67cc90a217d88`. The
builder did not open or write any physical disk or microSD card. Physical Pi
boot, SD write/flush, cold-reboot persistence, and application acceptance
remain hardware checks.

## Regression evidence

- `make check-serial` passed, including the 223 frontend/upstream checks.
- `make check-compat` passed in the disposable no-persistent-disk guest.
- `make check-compat-pci` passed in the disposable PCI/GPT guest, including
  GUI keyboard input, persistent source save/reload, and the MathODE module
  probe.
- The full 340-entry source catalog completed: 248 compiled, six explicitly
  skipped, and 86 blocked. This is compile-only evidence, not runtime parity;
  see [the catalog report](utm-source-catalog-2026-12-25.md) and its JSON.
- The serial and host-side Pi platform regression reports are linked from
  [COMPATIBILITY.md](../../COMPATIBILITY.md). No physical Pi acceptance is
  claimed here.

## Reproducibility and scope

The image builder regenerated the Pi artifact at the canonical filename; the
previous local Pi image was retained as
`build/zealos-aarch64-pi4b-preview-3-pre-refresh.img`. Checksums for the ISO
and Pi image are in
[`preview-3-SHA256SUMS.txt`](preview-3-SHA256SUMS.txt).

These are local test artifacts, not published release assets. The source
catalog and guest tests establish broad coverage but do not prove full stock
behavior. In particular, the native task bridge is single-CPU (`mp_count=1`)
while pinned stock ZealOS contains per-core scheduling and AP/job-routing
paths. The compatibility checklist records that SMP gap and the remaining
blocked source set. Fresh physical Pi acceptance and a clean, reviewed source
revision are still required before claiming a stable release.
