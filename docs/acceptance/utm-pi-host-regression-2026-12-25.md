# UTM serial and Pi host regressions — 2026-12-25

## UTM serial regression

`FW_VARS_IN=build/edk2-vars.fd make check-serial`
passed. The diagnostic ISO booted in PCI QEMU and emitted the expected
`hc IR OK (front+host)` completion marker. The log contains 225 `Front` or
`Upstream` check result lines and no `hc IR FAIL`, `Upstream ... FAIL`, or
`Front ... FAIL` lines.

- Log: `build/check-serial.log`
- Log SHA-256: `728d7e411ae77d7845cea132ce53957a1c70d9325736ac590b165698d76729b6`
- Diagnostic ISO: `build/zealos-aarch64-diagnostics.iso`
- ISO SHA-256: `4359b049425085126497825c9dd8d188b96851df3151322042969407062e75e3`

The current run includes the Limine ARM64 MP request and revision-12 handoff;
the one-CPU scheduler behavior remains unchanged. See the
[`MP discovery and AP-start acceptance note`](utm-mp-discovery-2026-12-25.md).

This is the serial front-end/upstream diagnostic gate. It is not the entire
interactive desktop or UTM application acceptance suite.

## Pi 4B host-side platform regressions

`FW_VARS_IN=/opt/homebrew/share/qemu/edk2-aarch64-vars.fd make check-pi4-platform`
passed. The target built and ran its host-side sanitizer checks for BCM2711
PCI/FDT and DMA, xHCI, FAT32 reads, keyboard and mouse, USB bus, framebuffer,
HDMI audio policy, partition/block-device support, and SDHCI core/card access.
These unit tests validate bounded code paths; they do not substitute for
booting a Raspberry Pi 4B or testing its physical peripherals.

## Scope limitations

The tests ran on the recovered development snapshot based on ARM64 Git base
`0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`, with uncommitted source changes.
No physical Pi, physical microSD, UTM GUI session, full application sweep, or
release image was tested by these two targets.
