# Preview 3 current-tree artifacts — 2026-12-27

These artifacts were built from the current dirty development worktree. They
are local test candidates, not published release assets and not built from a
reviewed release commit.

## Candidate images

| Artifact | Size | SHA-256 |
| --- | ---: | --- |
| `build/zealos-aarch64-preview3-dev-2026-12-27-resetfix.iso` | 121,489,408 bytes | `ef3e5c05af405b592abde7c31270f19bd15d96d9985c8b8dacb4061c22e90fc4` |
| `build/zealos-pi4b-preview3-dev-2026-12-27-resetfix.img` | 1,073,741,824 bytes | `8f7a4107e0c4b180492c551d0b080bc2bd2f80c96e6f3738265cec1ef1d4c71f` |

Build commands:

```sh
make iso ISO=build/zealos-aarch64-preview3-dev-2026-12-27-resetfix.iso
make pi-image PI_FIRMWARE_ROOT=build/pftf-rpi4-v1.53 \
  PI_IMAGE=build/zealos-pi4b-preview3-dev-2026-12-27-resetfix.img \
  PI_IMAGE_SIZE_MIB=1024
```

The ISO passed `FW_VARS_IN=build/edk2-vars.fd make check-iso-installer` with
that ISO selected. Evidence covers live boot, desktop startup, installer
confirmation, full write/read-back verification to a disposable 1 GiB VirtIO
disk, booting the installed disk, Stadium asset access, generated/captured
VirtIO sound, saving and reopening a source file, and reopening it after a
QEMU reboot. Logs:

| Check | SHA-256 |
| --- | --- |
| `build/check-iso-installer-live.log` | `810ea3c9df09f403cbf130b83fa81ce77e11a040609d7fe631968d8317cb9681` |
| `build/check-iso-installer-disk-boot.log` | `8c0e7eeb730328a096483abdaf34d66220743d612e9e00e2bd26cad221972b63` |
| `build/check-iso-installer-reboot.log` | `c70df12952810fa134f6cc8bac74a9d73594c09ef11fc57587423618681f8e56` |

The Pi image builder passed the partition, native/recovery ELF identity and
bounds, two-entry boot chain, and source-module checks. The image has a FAT32
boot partition and writable RedSea data partition with `/Home`, `/Tmp`, and
two source banks. No physical device was opened or written. These checks do
not verify the newly built image on physical Pi hardware or prove Pi guest
directory-growth recovery.

## Regression evidence

- `make check-stock-module-context` exited successfully. Its x86 compiler
  backend probe remains 2/3: `BackB` depends on x86-only `BackFA`'s
  `ICFConvert` and assembly-template external. The StartOS source-context
  compile passed with the raised 300-second allowance. A separate current
  direct `StartOS.ZC` run also completed five consecutive compositor frames;
  see the latest direct-startup record below. Keyboard/mouse interaction in
  that path and long-running stability remain unverified.
- `make check-pi4-platform` passed the host-side Pi PCIe/FDT, DMA, xHCI,
  FAT32, USB keyboard/mouse/bus, desktop framebuffer, block partition/device,
  and SDHCI tests under AddressSanitizer and UndefinedBehaviorSanitizer.
- `make check-serial` passed its HC IR gate, covering 125 upstream and 98
  frontend cases. Transcript SHA-256:
  `d5e6d2eb9d711c92904090e01f698cc524a0d50fc77607558207a4756633536e`.
- The full source catalog remains 340 entries: 258 isolated compiles, 16
  architecture exclusions, and 66 isolated-context failures. This is compile
  inventory evidence, not runtime acceptance of every application.
- `scripts/check-compat.py --pci --quick --probe-stock-startos
  --stock-startos-timeout 120` exited 0 on the current kernel/source bundle
  after five consecutive full desktop frames (113.7 seconds). The host was
  under extreme load; repeat at normal load for timing confidence. This does
  not test direct-session keyboard/mouse interaction or prolonged uptime.
  Transcript SHA-256: `e6ef5fa852113b22290d36ba98ac9b7653933083b995ba35c65f953223f3eff2`.

This is not a full regression suite, clean release build, interactive UTM GUI
test, or physical Pi acceptance. The UTM image received automated installer
and PCI integration checks in QEMU; no live UTM GUI acceptance has been run on
this candidate.

## Additional host checks — 2026-12-27

The following checks passed on the current dirty worktree:

- `make check-pi4-platform` — Pi host-side platform tests passed under
  AddressSanitizer and UndefinedBehaviorSanitizer.
- `make check-redsea-growth-transaction check-memory-map-compat
  check-aiwn-hash-remove` — journal transaction and torn-write cases passed
  (including 113 root, 116 nested, and 113 UTM-relative interruption points;
  113 Pi-private-journal relocation failure points), memory-map compatibility
  passed, and the Aiwnios hash lookup/removal test passed under sanitizers.

Earlier full `FW_VARS_IN=build/edk2-vars.fd make check-compat-pci` attempts did
not pass. An initial attempt reached the interactive typing scanout assertion,
but its diagnostic queried screen coordinates through the UART after typing;
that query advanced the terminal document and made the measured position
stale. The checker was restored to its non-mutating OCR capture path. A repeat
run then timed out waiting for `SourceExceptionLeakChecks` to return to the
UART prompt; it did not reach the final acceptance assertions. The host was
under extreme load during these attempts, so those results were inconclusive
and did not establish a product regression. The later successful full target
run is recorded below.

To isolate that timeout, the existing focused gate was run separately:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-source-exceptions
```

It exited 0. The guest passed `SourceExceptionChecks`, file and nested throws,
job/task exception checks, eight repetitions of failed-file compilation and
throws, post-exception prompt recovery, and the zero-arena-growth assertions.
This showed that the source-exception checks themselves passed in a separate
PCI guest before the full integration target was rerun with the longer command
wait allowance below. Host load was still above 600 on the 10-core Mac.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-compat-pci.log` (incomplete repeat run) | `4018f32dcddd592160f94e61a5f2a2847708f5a306306a6e3a2baf4e3e8c6027` |
| `build/check-compat-pci.log` (focused source-exception run; target exit 0) | `79542bfe6833084dda00d0921127f6db939522d4b716b60d7ed6d089f895c437` |
| `build/pi4-pcie-fdt-test` | `f38f70b0106ba32f9ebcd6f0061832ec0055a0b6793686a6ec52616480459a22` |
| `build/redsea-growth-transaction-test` | `9e95a7d05ab8e256eaf2cdb37c6a13176fa257998dffb871b2a2209554005c3c` |
| `build/redsea-growth-shared-journal-test` | `146982d1f150666dc5300a5bfc5e64fe8489e7f61ea5b4600def4b69244259a8` |
| `build/memory-map-compat-test` | `ed925bf89e81fc2299f3af28eaa4f175220c3561b02ac0ff4b03c8933633f120` |
| `build/aiwn-hash-remove-test` | `e0cca01568e70beb524ebd781a8eb469cd339104d03c13eebf23870a672e0b25` |

## Full PCI integration gate — 2026-12-27

After restoring the non-mutating wrapped-prompt OCR fallback and increasing
only the wait allowance for the eight-iteration exception-leak assertion,
the full integration target completed successfully:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-compat-pci
```

Exit status: 0. The assertion values were unchanged. Coverage included the
ARM64 source invariants, desktop and system-server startup, system launch and
task settings, source context, file execution, compiler recovery and
no-arena-growth checks, repeated source/file exception recovery, graphical
terminal startup and input visibility, QMP `help`/`zls`/`zvol` keyboard
commands, editor source readability, window-demo stop/recovery and a `40+2;`
prompt command, cooperative round-robin task order, numeric intrinsic cases,
and the staged MathODE module runtime checks.

This full-gate pass resolved two test-harness problems seen in prior attempts:
the source-exception command needed more time under host contention, and
adaptive screenshot OCR let the terminal's bottom border underscores outscore
the visible prompt on the next scanline phase. The latter was fixed by
excluding underscore pixels from the OCR phase score; the captured screen still
had to show the expected prompt and the guest input buffer still had to match
the full command before Return was sent. The successful run is not the complete
regression suite, all-application acceptance, live UTM GUI acceptance, or
physical Pi acceptance.

The post-window-demo prompt capture and OCR transcript fingerprints are:

| Artifact | SHA-256 |
| --- | --- |
| `build/gui-windowdemo-poststop-command.ppm` | `7bf384301c3e61d2e5c018faa0860978bc716bff87231183dd9cfca5894cfdf2` |
| `build/gui-windowdemo-poststop-command.txt` | `766acb58b8786292e3cf37d362ffaf67ee6b2d3fb1869cd5f7924f0e2ccd14a9` |
| Current `build/kernel.elf` | `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c` |
| Current `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |

## Components

| Artifact | SHA-256 |
| --- | --- |
| `build/kernel.elf` | `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c` |
| `build/kernel-pi-desktop.elf` | `b3c8a776b50fc5ffb5729f46955275741227c9f6fb59cc32bd9df2d5ab9cc3d4` |
| `build/zealbooter.elf` | `8f72a32a80f5d3abc36602420882217d041cfcc9b5173844c91be3f24a0d8bc9` |
| `build/zealbooter-pi.elf` | `e303d8275651073acd51119fdc675eb5172c73e2e5788d83bdbaf369991d3f83` |
| `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |


## Preview 3 candidates before the foreground fix

These runs used the UTM installer ISO and 1 GiB writable Pi 4B image named
`preview3-current` in the build directory. The newer candidates are below.

The fresh installer passed both automated QEMU runs:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-iso-installer \
  ISO=build/zealos-aarch64-preview3-current.iso
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-iso-installer.py \
  --usb-cd build/zealos-aarch64-preview3-current.iso
```

Both runs verified the installer payload on a disposable VirtIO disk, booted
its desktop, generated and captured VirtIO PCM, and reopened and ran the saved
fixture after reboot. The SCSI CD transcript is
`build/check-preview3-current-installer-run.log` (SHA-256
`1d70c26c4723f66695fe3109d3b60c79bb440418e816ae70ff45239d49837bf9`). The USB CD
transcript is `build/check-preview3-current-usb-installer-run.log` (SHA-256
`7333651541cb8f38da511067667ed9500381bc171dfecfe3d0880d6349619b79`).

The writable Pi candidate passed the host image checks for the native and
recovery ELF payloads, the two boot entries, and the bundled source modules.
Physical acceptance for these candidates is pending. See the
[hardware checklist](../releases/arm64-preview-3-draft.md#hardware-acceptance-checklist).

The same ISO passed two consecutive graphical upgrades on disposable copies
of the 128 MiB and 1 GiB layouts. Both layouts kept a new source file, an edit
and a deletion of bundled source, and a file added between upgrades. Each
upgraded disk booted and passed the final FAT filesystem check.

```sh
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-installer-repeat-upgrade.py \
  build/zealos-aarch64-preview3-current.iso build/disk.img \
  build/redsea-growth-installed-1g.img --passes 2 --log-id preview3-current
```

Transcript `build/check-preview3-current-repeat-upgrade.log` has SHA-256
`5da3dbe64fe3e59c78550c70db989357499019d9f7eb010dde34d0f0c611c2ff`.

## Retained foreground candidates

The foreground candidate images were `build/zealos-aarch64-preview3-foreground.iso`
and `build/zealos-pi4b-preview3-foreground.img`. The ISO passed disposable QEMU installation over
SCSI CD and NEC USB CD, including VirtIO audio and file persistence after
reboot. The Pi desktop payload passed the host validation for both ELF boot
entries and all 1,100 source modules. Live UTM and physical Pi acceptance are
pending for this revision.

| Run log | SHA-256 |
| --- | --- |
| `build/check-preview3-foreground-installer-retry.log` | `6de519485b97561b2b0f72ecda896d7d845d762cafccf495bee9d53c0e3ad211` |
| `build/check-preview3-foreground-usb-run.log` | `f47c4eddc0abbdee9145988c62b3acb9179f12e8f2e77cbac2d97885f3c30c06` |

The ISO boot compatibility gate exited 0 on the rebuilt ISO. It exercised live
boot, compiler recovery, task and server behavior, and legacy RedSea persistence.
The direct pinned StartOS probe also exited 0 after five consecutive desktop
frames in 35.6 seconds. Direct-session input and prolonged uptime remain open.

| Guest transcript | SHA-256 |
| --- | --- |
| `build/check-preview3-foreground-compat-guest.log` | `bf430614059d812b20d7209ecba27473b6bbf0ddc77e95501c1aabee2e9dfafd` |
| `build/check-preview3-foreground-startos-guest.log` | `102610a336aa16a77a3242c4276179e6938931ec12d3dd9ae1ca363ec9ea97c8` |

The retained-foreground ISO passed two graphical upgrades on each disposable
128 MiB and 1 GiB disk. Both kept the new and edited files, respected the
bundled-file deletion, and kept the file saved between upgrades. Both FAT
checks passed. The diagnostic serial gate also exited 0 and reported
`hc IR OK (front+host)`.

| Run log | SHA-256 |
| --- | --- |
| `build/check-preview3-foreground-repeat-upgrade.log` | `e7aa1d234c71a006d6837302cf90236d998c1e28073b8075f863284a25214e5fd` |
| `build/check-serial.log` | `f206425fcd27a469471850d65e95dfb6ece1a6ee1b124674728be3ecdf2e65db` |

## Startup-fix candidates — 2026-12-28

The startup-fix builds were `build/zealos-aarch64-preview3-startup.iso`
and `build/zealos-pi4b-preview3-startup.img`. These local
candidates include the DolDoc partial-output repair, initial task register
fix, startup splash document initialization, and late-bound installer
entry points. They were built from the development worktree at
`0e734dd9630b9a96ff1ececfb3a633a52b1b4af0` with local changes.

- The full PCI integration target exited 0. It exercised the staged
  desktop, compiler recovery, graphical input, task scheduling, numeric
  intrinsics, and MathODE.
- The ISO compatibility target passed live boot, source execution, exception
  recovery, task and server behavior, and legacy RedSea persistence.
- The SCSI CD ISO passed guided installation to a disposable 1 GiB disk,
  including both cancellation prompts, full read-back verification, boot
  from the installed disk, VirtIO audio, and saving in `Ed(...)` followed
  by reopening after a cold reboot. The test used the raw disk reconstructed
  from this ISO's own installer payload for byte comparisons.
- The Pi image passed host boot-chain and source-module checks. Platform
  sanitizer tests and interrupted RedSea writes passed. Physical Pi and
  live UTM acceptance remain pending.

| Run log | SHA-256 |
| --- | --- |
| `build/preview3-input/pci-run.log` | `80778bdcbbc65f4f72c564a58c8d850fa9b2b319f3cbb1eb3a0c0a24dd69cc11` |
| `build/preview3-input/compat-iso-run.log` | `8dd3e118c986460e6c26bc7010372a7a8792c63339695265a2035b5740a448db` |
| `build/preview3-input/iso-retry-run.log` | `414d4ec9df0c68e90b9d2eb4fb174f6d0ba9813a328bf6c2d7165730e9bdafff` |
| `build/preview3-input/pi-host-run.log` | `f4a7e3036032b47e4b84ddadb425bf57d60896be66b32b01ad39c5e57347c581` |

## Stock prompt candidates — 2026-12-28

The newer [SHA-256 manifest](preview-3-current-candidate-SHA256SUMS.txt)
identifies the ISO and 1 GiB Pi image with the direct startup prompt fix.
The direct PCI QEMU probe verified pointer movement, splash dismissal, and
the stock-formatted answer to a graphical terminal command. The Pi staged
payload passed its host boot-chain and source-module checks. See the
[direct startup result](utm-startos-direct-execution-2026-12-26.md#stock-prompt-and-command-result).

The new ISO passed the ISO compatibility gate and guided SCSI CD installation
to a disposable 1 GiB VirtIO disk. The installer test verified both declines,
read-back, power-off, installed boot, sound capture, source persistence, and
`Ed(...)` saving and reopening after a cold reboot. It also verified all bytes
of a 1 MiB saved file after reboot.

The PCI regression target and serial diagnostics passed. Two guided upgrades
on each disposable disk size (128 MiB and 1 GiB) preserved the added files,
modified source, and deletion marker. Both upgraded disks passed FAT validation.

| Run log | SHA-256 |
| --- | --- |
| `build/preview3-input/prompt-compat-iso-run.log` | `5bbdf385ace6fa56d6d5ce895c1fd8d01bc2cca075aa358b65cf245eafcdca4f` |
| `build/preview3-input/prompt-installer-run.log` | `68ced4b00ea8d569a847fecf9552ef0fe7f5dd291e330ee281338e2c5c26fd6a` |
| `build/preview3-input/prompt-pci-run.log` | `eea3c761842181986a2e389c17561a849764f61de0cbec7851045062acdf8fd8` |
| `build/preview3-input/prompt-serial-run.log` | `b5e2164ec3cf3950a04b40d10c7706a1f91e6301319644e1d780d69e099c05f1` |
| `build/preview3-input/prompt-upgrade-run.log` | `98231e038cf793f8019d6c68261112da433d9a938c3b315fa755de868785c036` |

## Window-manager timer candidates — 2026-12-28

The [current SHA-256 manifest](preview-3-current-candidate-SHA256SUMS.txt)
identifies the ISO and writable 1 GiB Pi image with the direct startup
window-manager timer fix. The Pi image passed host validation of its two
boot entries and source bundle. The SCSI CD ISO installed byte-for-byte to
a disposable 128 MiB disk and passed installed boot, VirtIO audio, and
editor save and reopen after cold reboot. The previous stock-prompt ISO
has the guided 1 GiB installer and repeat-upgrade results above.

The rebuilt PCI guest passed the direct window-manager timing assertion
and ran the stock MessageLoop demo through key delivery, Escape and
command-prompt recovery. The prior image failed the timing assertion.
The ISO integration suite passed, including `TaskSleepUntilChecks`. A
standalone fast PCI run of the original fixture sometimes returned 2.
Tracing one failure showed that the caller resumed at jiffy 15129 for a
deadline of 15128 while the worker was still pending. The stock task ring
skips sleeping tasks but does not sort ready tasks by their former wake
deadline. The corrected fixture checks the caller's wake time and then
joins the worker before checking its final phase. It passed on both the
prior and rebuilt images with the desktop running.

| Run log | SHA-256 |
| --- | --- |
| `build/preview3-demo/timer-installer-run.log` | `86c5b904e173d05ddf53cbe46e4d7dae3b44e0c2776fae2ea4cc3c5824189150` |
| `build/preview3-demo/timer-compat-run.log` | `625260b48167fb95f30b0c1bb8d90fbb7a51a434858a41cfc0db634879011a54` |
| `build/preview3-fast-timer/observed-guest.log` | `d622edd2a559c2f66ffd6d161724812e6564e8cd3d55941390b3159015bc3642` |
| `build/preview3-fast-timer/fixed-repeat-guest.log` | `5377010ea9716f349c881ab8626c440b87f4d31e470101c561dafd71641c4591` |

The targeted PCI program-catalog probe compiled `/System/Gr/MakeGr.ZC`
and confirmed compiler output from its `SpriteBitMap.ZC`, `SpriteEd.ZC`,
and `SpriteMain.ZC` includes. The same three files remain blocked when
compiled in isolation. Their normal-context results bring coverage to
24 of the 66 isolated blockers in the earlier 340-entry sweep.

| Run log | SHA-256 |
| --- | --- |
| `build/preview3-context/sprite-run.log` | `0a6b81857b0e781021bc05c031eccb2592bc3d0ba61f5942cdc262444e9e5464` |
| `build/preview3-context/sprite-guest.log` | `2db24c59b73f240a300db0b7ea4242898a0180dcd38db1b629f172fbf7be9090` |

## Preview 3 development checkpoint

The timer-candidate ISO and writable 1 GiB Pi image both matched the current
SHA-256 manifest. The PCI gate repeat was interrupted during its final
MathODE invocation, after the graphical, round-robin, timed-wakeup, and
numeric checks passed. The final invocation passed when rerun separately,
including all eight D3 math and MathODE assertions. This repeat is recorded
as two runs.

| Run log | SHA-256 |
| --- | --- |
| `build/preview3-fast-timer/pci-suite-run.log` | `caf6da539fb20e8552fc5baaf288a6acb1256e93ebde7832757a2a9ecca0dcce` |
| `build/preview3-context/mathode-run.log` | `16b9a10727320592e5aea7b990bcef207600c23f3745cb65a3bfa333d799b57b` |
| `build/preview3-context/mathode-guest.log` | `8bae56133e164a58a14460ddb8c77ce828cb324615dce9c0c25e7cbb18c2638c` |

The worktree remains on `recovered-worktree-snapshot` at `0e734dd` with
uncommitted changes. To resume release preparation, review the intended
source and documentation changes, build from the reviewed revision, and
complete interactive UTM and physical Pi 4B acceptance using the
[release checklist](../releases/arm64-preview-3-draft.md#hardware-acceptance-checklist).

## Preview 3 interactive UTM acceptance — 2026-12-28

The user installed the ISO built from `7b66f8c` on a disposable 1 GiB
VirtIO disk in UTM on Apple Silicon. The VM booted from the installed disk
after the ISO was ejected, and the user confirmed that `Hello.TXT` retained
its saved text after a reboot.

The initial SCSI CD setup fell back to the UEFI shell. Switching the ISO to
a USB CD reached the installer. Reattaching the same ISO as a USB CD later
reached the Upgrade prompt on the existing 1024 MiB installation. The user
reported that the upgrade check was good. This records one interactive
upgrade cycle.

ISO SHA-256
`b40bc42d0ef1e9d6e86648b54044e3e6eaa9b79cbea4bde504f28146c48a62af`.
