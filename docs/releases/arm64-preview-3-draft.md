# ZealOS ARM64 Preview 3 — release notes draft

> Draft only. The current test images were built from commit `7b66f8c`.
> Preview 3 release assets have yet to be published.

## Highlights

- UEFI ARM64 live installer and installed system for UTM on Apple Silicon.
- Writable Raspberry Pi 4B microSD image with a FAT32 boot partition and
  writable RedSea storage on the data partition.
- ARM64 ZealC runtime, source-backed desktop, bundled applications, graphics,
  and VirtIO sound on UTM.
- Pi 4B native desktop startup, USB keyboard/pointer, SD storage, and source
  persistence support.
- Installer and UTM persistence path verified in disposable QEMU; a current
  local candidate image is recorded in
  [`preview-3-current-artifacts-2026-12-27.md`](../acceptance/preview-3-current-artifacts-2026-12-27.md).

## Known differences and limits

- The current task bridge is single-core (`mp_count=1`). Full parity with
  stock per-core scheduling and AP/job-routing is not implemented or verified.
- The active compiler uses Aiwnios's ARM64 backend. Stock x86 compiler backend
  sources that require x86 assembly templates are not a supported ARM64
  compiler path.
- The pinned 340-entry source catalog records 254 successful compile probes,
  four sources covered through their including program, 16 architecture
  exclusions, and 66 blocked compile probes.
  Follow-up probes compiled 24 of the 66 in their normal load context.
  The other 42 still lack a passing named context probe.
- Direct execution of pinned `StartOS.ZC` reached five consecutive desktop
  frames in PCI QEMU. The test dismissed the splash, moved the pointer,
  and submitted `40+2;`, which displayed the stock-formatted answer.
  Sustained operation and broader application coverage through this path
  remain open. See the
  [direct startup result](../acceptance/utm-startos-direct-execution-2026-12-26.md#stock-prompt-and-command-result).
- Pi image host-side checks pass, but the current candidate needs physical
  Pi 4B acceptance. Journaled directory growth and interruption recovery also
  need Pi guest testing.
- Application coverage is broad but does not establish complete behavior
  parity for every upstream program. Graphics, prompts, and sound should be
  described by their specific tested paths.

## Verification status

- The candidate ISO passed automated live boot, install, installed-disk boot,
  sound capture, save/reopen, and reboot persistence in disposable PCI QEMU
  over both SCSI CD and NEC USB CD.
- The interactive NEC USB suite passed Doodle's red preview, retained stroke,
  and cleanup, along with Mass Spring, Life, TicTacToe, MathAudioDemo, and
  PredatorPrey. The PCI Home startup check passed ZSplash dismissal and
  restoration of terminal input.
- The Pi image builder and host platform tests passed. The candidate has not
  been flashed to physical media as part of this build.
- The full source catalog and combined stock module-context gate passed with
  the classifications and limitations above.
- The earlier stock-prompt ISO passed PCI and ISO integration, serial
  diagnostics, and two guided upgrades on each disposable 128 MiB and 1 GiB
  disk. The current timer ISO passed ISO integration and a 128 MiB SCSI
  install with cold-boot editor persistence and VirtIO audio. The PCI
  repeat finished via a separate MathODE rerun. The committed candidate
  passed interactive UTM installation, save persistence after reboot, and
  one upgrade on a disposable 1 GiB VirtIO disk. Physical Pi 4B acceptance
  remains pending. See the
  [current artifact report](../acceptance/preview-3-current-artifacts-2026-12-27.md#preview-3-development-checkpoint).

## Downloads and checksums

No Preview 3 release assets are published yet. Once a clean reviewed candidate
is authorized for publication, attach the UTM installer ISO and Pi 4B image to
the GitHub Preview 3 release and publish matching SHA-256 checksums. The
current local development artifact checksums are in
[`preview-3-current-candidate-SHA256SUMS.txt`](../acceptance/preview-3-current-candidate-SHA256SUMS.txt)
and must not be presented as checksums for a future release build.

## Hardware acceptance checklist

- UTM on Apple Silicon. Boot the ISO with a blank disposable 1 GiB VirtIO disk.
  Install, detach the ISO, and boot from disk. Check keyboard input and mouse
  focus, save a file in Ed, and reopen it after reboot. Run Titanium and verify
  that exiting restores the desktop. In Doodle, choose red and verify the
  stroke stays visible after release and clears on exit. Check sound in
  Psalmody. Reattach the
  ISO, select Upgrade, and check that the file survives two upgrade cycles.
- Raspberry Pi 4B. Boot the image from a disposable microSD card. Check HDMI
  output and USB keyboard and mouse. Save a file in `/Home` without running
  `psdopen`, power off, and reopen it after a cold boot. Follow the separate
  RedSea file and source bank checks in the [Pi storage guide](../PI4-WRITABLE-STORAGE.md).
