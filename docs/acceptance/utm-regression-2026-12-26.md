# UTM regression recheck — 2026-12-26

## Result

`make check-serial` passed on the current dirty development worktree. The
serial diagnostic guest logged 125 upstream checks and 98 frontend checks,
with no `FAIL` markers, then emitted `hc IR OK (front+host)`. The Make target
also passed its page-table contract check before building and booting the
diagnostic ISO.

This is the serial regression gate, not the complete interactive application
acceptance pass, physical Pi 4B acceptance, or evidence of multicore task
scheduling. The current ARM64 guest still exposes `mp_count=1`.

## Reproduction

Run from the repository root with a disposable local UEFI variable-store
copy:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-serial
```

Observed summary:

```text
PASS TTBR1 contract, reserved pool alignment, and 1GiB-to-2MiB split
hc IR OK (front+host)
check-serial: hc IR OK
```

## Artifacts

| Artifact | SHA-256 |
| --- | --- |
| `build/check-serial.log` | `feb48422e5e5afd096fcb03bab850dbfd8c09b7a0e6440f06f4a96f6d9161664` |
| `build/zealos-aarch64-diagnostics.iso` | `d5b84f01722eabe870490bd6df496d55feef44811b0256210f253460926133b7` |
| `build/kernel.elf` | `652dcaf9bff9fd3d2ada6825261d7ba611d8eba352e53ae2f3019f345a9069b2` |
| `build/sources.tar` | `31ece375e312ee52d6499397ea2d06dcfbd87154820bac98023d72830d193793` |

The serial gate was rerun after the Limine memory-report projection and
packed `CMemE820` fix. It again passed the page-table contract and emitted
`hc IR OK (front+host)` after 125 upstream and 98 frontend checks. The table
below contains the latest run's hashes.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-serial.log` | `9a597bee412a537256f272f25aa80c4a22dabe41cd426a3ad9fe3c0b8b54a84f` |
| `build/zealos-aarch64-diagnostics.iso` | `f6bcb154990f846389657d40ba411a3b6312a0138b78fd116d4a5a1dd0de8278` |
| `build/kernel.elf` | `034d62ea28c0391b0afd953f4387db5e91fcf99f0708146d9dfd2ea50b49af7d` |
| `build/sources.tar` | `f5549a9077d47de3465fef799deb66bf60b99fbe6b64ca52f0b4170dbd56cce7` |

## Stock-program and USB-input check

The following application-focused QEMU check also passed on this worktree:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-programs
```

It verified USB keyboard, mouse and tablet enumeration; the `StockProgram`
intrinsic fixture; unchanged `NetOfDots` drawing and exit; unchanged `Lines`
animation and exit; GUI menu/input handling; and graphical-terminal prompt
recovery. It is targeted stock-program coverage, not a sweep of all bundled
applications.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-usb-nec-tablet-stock-programs.log` | `67f715705b8654b29422628d6d3da860bdd4d04b6bd93cd0d466f4b72e00a7d6` |

The broader interactive stock-program path passed as well:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-interactive
```

Observed coverage included source macros and inline arrays, source-task
cleanup, popup entries, clock/queue/circle/polar/brush fixtures, USB mouse
edges, and interactive MassSpring, Doodle, Life, TicTacToe, MathAudioDemo, and
PredatorPrey runs. The demos exercised drawing/input, cooperative waits or
animation, Escape cleanup, and return to a working graphical terminal. This is
broader application evidence than `check-stock-programs`, but it remains a
selected application pass rather than an all-applications sweep.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-usb-nec-tablet-stock-interactive.log` | `f275b480b7eb3d0bb37e371a63c66ce16867f634be99c56460251cc228caec99` |

## System launch and task lifecycle check

The source overlays and the QEMU system-launch probe passed on the current
worktree:

```sh
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-arm64-source.py
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-system-launch
```

The guest checked the native System server, shared request definitions, task
ownership and recovery, queue completion, task teardown, popup/file launch
paths, and arena growth. System server and system-launch fixture functions
returned `0x2a`; final status reported `failed=0`. This is source-level and
single-CPU lifecycle evidence. It does not establish full stock `StartOS`,
multicore scheduling, or timer-preemptive behavior.

The graphical-terminal variant also passed:

```sh
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci \
  --probe-system-server --probe-gui-keyboard
```

It visibly loaded both fixtures and printed `Queue 42`, `System 42`,
`Caller 42`, `SystemFile 42`, `Popup 42`, `Server 42`, `ServerChild 42`,
`ServerRecovery 42`, and `ServerWait 42`. The captured guest log is
`build/check-system-server-gui-2026-12-26.log` (SHA-256
`74d4e585224a189b4e4e516f0c52779d10edd1b01f53472392f1894c12849321`).

## Interactive application recheck

The current dirty worktree also passed `FW_VARS_IN=build/edk2-vars.fd make
check-stock-interactive`. The run exercised USB keyboard, mouse and tablet;
source macros and cleanup; popup entries; clock, queue, circle, polar and
brush fixtures; mouse-edge handling; MassSpring; Doodle; Life; TicTacToe;
MathAudioDemo; PredatorPrey; Escape cleanup; and return to a working graphical
terminal. This is selected interactive coverage, not a complete bundled-app
sweep or physical Pi test. The guest serial log is
`build/check-usb-nec-tablet-stock-interactive.log` (SHA-256
`73e9d1b0fe7229ecd2797c7e9bb405ca35d5505e79ef500eb5040bb833d13966`).

The immediately preceding run had stopped at Doodle because the test sent a
tablet move and right-button transitions without synchronizing to the guest's
pointer state. The harness now waits for the target position and both button
states, then holds the press beyond the desktop double-click delay. The rerun
passed Doodle's picker, red selection, preview, retained stroke and terminal
recovery; the remaining interactive apps also passed. This fixes a test timing
failure and does not claim a Doodle port change. Kernel and source archive
fingerprints for this rerun are:

| Artifact | SHA-256 |
| --- | --- |
| `build/kernel.elf` | `bb3def79d301e1e6e56f8883bbc2a321ef0d3a871c0d69d62a31b049b5741022` |
| `build/sources.tar` | `9214770410b5d9c604095741de68ef1a1d8b8e57f3ddf845914007e98af52c78` |

## Stock module-context regression recheck

The full `check-stock-module-context` Make target was rerun against the current
dirty worktree:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-module-context
```

It exited successfully. The target rechecked pinned source integrity, leading
comma parsing, stock memory-map and merge modules, ConversionScript and
SpriteSideBar compilation, stock God and God document load contexts, hash-entry
size behavior, PCI read behavior, lexer savepoint semantics, DocRecalc module
context, compiler recovery, source execution and exception cleanup, source
context, and graphical-terminal ownership and recovery. Each QEMU subcheck
reported its expected pass marker; the compiler, source and system-launch
checks reported `failed=0`. This is selected dependency-context coverage, not a
proof that every one of the 79 isolated catalog blockers is a false positive.

The target rebuilt the source disk from the current source bundle. Kernel and
source archive fingerprints were:

| Artifact | SHA-256 |
| --- | --- |
| `build/kernel.elf` | `bbf042b4245306fd5836c319514176817f31a5cce9431875c9014dc2ff177e18` |
| `build/sources.tar` | `ebfa3c16f28b5e8d1f10fe3df97aec7ddc3edb0cb9eac9bd76b8402aa4535a02` |
| final `build/check-compat-pci.log` | `f60073a9be01b230f0d877b4157cb0d1fd21a9ed2b92882e7bb291d0ffdc8b52` |

That pass is historical. The current module-context rerun after the
external-data guard is recorded below and passed. The separate DocRecalc
screen-transfer probe remains an unresolved issue; the broad module-context
target does not cover that diagnostic path.

## UTM core compatibility target recheck — 2026-12-26

The current worktree passed the broad UTM-shaped core Make target:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-compat-pci
```

The target completed with exit status zero. It ran the source-integrity
verifier, graphical keyboard/terminal workflow, `TaskRoundRobinChecks`,
`IntrinsicNumericChecks`, and the staged MathODE numeric/update checks. The
guest checks reported their expected pass markers. This verifies the
single-CPU cooperative task-ring fixture and selected compiler/runtime paths;
it does not establish AP scheduling, full stock startup, or complete bundled
application behavior. The host's default OVMF vars path is absent, so the
explicit `FW_VARS_IN` setting is required here.

The complete target was rerun with stdout and stderr captured together; it
exited zero. Full command transcript SHA-256:
`7d5cde00578dfaf27db4ce8bb117d697c20ee035072e29ec0496a8eb03fa57fd`.
The individual compatibility subprobes also wrote their normal QEMU logs
under `build/`; the combined transcript is
`build/check-compat-pci-goal-current.log`.

## Full ISO compatibility rerun — 2026-12-26

The broader ISO-shaped `check-compat` target was rerun after fixing its
graphical prompt scanline-phase assumption. It now auto-detects scanline phase
for prompt OCR, so the visible installer prompt no longer produces a false
failure when its glyph rows start at a different scanline offset.

The run also exercises external-data binding in both safe and resolved states.
Before the fix, a function that read a named `_extern REMOTE_DATA` with no
provider compiled and faulted in QEMU with `FAR=0`. The compiler now rejects
that unresolved named external with `AArch64 external data 'named_extern_data'
is not bound.` A second pass loads its definition, then loads and calls the
consumer and gets `42`. A separate same-unit ordinary `extern` fixture confirms
late binding still works when the global is defined later in that source unit.
Thus the guard is limited to unresolved named imports and does not disable
ordinary late binding.

## Module-context suite rerun after the external-data guard — 2026-12-26

The complete existing module-context Make target was rerun after the parser
change using a fresh disposable disk:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_TEST_DISK=/tmp/zeal-modctx-current.img \
make DISK_IMG=/tmp/zeal-modctx-current.img check-stock-module-context
```

It exited zero. Pinned-source integrity, late-bound data, numeric RBP
intrinsic, stock memory map, Merge and ConversionScript dependency contexts,
sprite sidebar context, God and God document contexts, hash-entry sizing, PCI
reads, lexer savepoints, compiler recovery and context restoration, source
execution/exception cleanup, system launch, and the four stock math-context
fixtures all passed. Guest checks returned their expected `0x2a` markers. The
full combined transcript is
`build/check-stock-module-context-extern-guard.log` (SHA-256
`32800f64fab0786b7f9558d653e9a539acf2bb660bfd641317cde4aa3349c045`). This
target still does not establish complete upstream startup or SMP behavior.

Command (using the disposable PCI disk `/tmp/zeal-compat-current.img`):

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_TEST_DISK=/tmp/zeal-compat-current.img \
ZEAL_COMPAT_LOG_PATH=build/check-compat-serial-extern-guard-final2.log \
make DISK_IMG=/tmp/zeal-compat-current.img check-compat
```

The target exited zero. Its combined stdout/stderr log is
`build/check-compat-extern-guard-final2.log` (SHA-256
`70cb7ecf0838b9f65aaff29734680535ed6f8acd3d831fd7fb164774c8afcb19`). The
serial transcript is
`build/check-compat-serial-extern-guard-final2.log` (SHA-256
`931bcf35d1e98936e86ee42bc2359d1b9aec162c96fb9ccca9e948ece4564441`). The
guest checks explicitly show the unresolved named external rejected, the
provider-backed call returning `42`, the ordinary late-binding fixture
returning `42`, and final compatibility status `failed=0`. `python3
scripts/check-upstream.py`, `python3 -m py_compile scripts/check-compat.py`,
and `git diff --check` also passed. These are QEMU and source-integrity checks,
not proof of complete stock startup, multicore scheduling, or every bundled
application's behavior.

## DocRecalc screen-transfer investigation — 2026-12-26

The staged `/System/DolDoc/DocRecalc.ZC` module probe was rerun after matching
the upstream graphics load order. It still returns `0x6a` at the red screen
pixel assertion. A one-off diagnostic build found the callback-visible
graphics CDC and screen cache contain palette index 4, but the staged RGBA
pixel remains palette index 2 and the host framebuffer remains green. The
task is visible at z=1, screen zoom is 1, and the compositor and fixture
resolve the same `gr` and `text` storage. Calling `GrUpdateScreen32` directly
again did not change the staged pixel. This leaves the stock screen-transfer
path or its compiled state unresolved; no code fix is claimed.

Command:

```sh
FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-docrecalc-stride.log \
  python3 scripts/check-compat.py --pci --quick --probe-module /System/DolDoc/DocRecalc.ZC
```

The one-off transcript SHA-256 is
`f6a20303442b8bea693929931473be7e007b3fefa1b45f3c3d171415a3531350`. It was
captured with temporary runtime and fixture instrumentation; those diagnostic
edits were removed afterward. Treat it as investigation evidence, not a
passing regression run or a release artifact.

### Reproduction against the current uninstrumented worktree

The same module-context command was rerun without the temporary diagnostics.
The preceding terminal, compiler-recovery, system-server, source-context,
window, and early graphics checks passed. `TaskOriginalDocRecalcChecks` still
returns `0x6a` at the red framebuffer pixel check; the diagnostic line in the
fixture again reports a red CDC/cache pixel and a green framebuffer pixel.
This confirms the failure remains present after diagnostic cleanup, but does
not narrow its cause further.

```sh
FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-docrecalc-goal-repro.log \
  python3 scripts/check-compat.py --pci --quick --probe-module /System/DolDoc/DocRecalc.ZC
```

Transcript SHA-256:
`432277b2eb5eb7c9be4e61b3994f83fa6a1e61282740b270e2bb6712ad1df2a2`.

### Staged pixel follow-up

The fixture was rebuilt into the source archive before this diagnostic run.
At the failure point, an explicit `GrUpdateScreen32` call left the sampled raw
pixel unchanged: CDC/cache index 4, raw value `0x73A255`, framebuffer value
`0xAA00`. The source-reported framebuffer pitch was 800. The diagnostic also
sampled the same raw buffer at alternate row offsets, but those positions can
contain unrelated desktop content and do not establish a stride error. The
screen-transfer root cause remains open. Temporary diagnostic lines were
removed from the fixture after capturing the transcript.

Transcript SHA-256:
`1e29656a0e3541a2d913510ccc4346c4fae81b67a1da6a6b83067f5be4ab5c3c`.

A further disposable probe filled the staged screen with a byte sentinel before
calling `GrUpdateScreen32`. At the target offset the sentinel was replaced by
`0x73A255`, while the CDC pixel remained index 4. The function therefore wrote
the destination offset, but did not produce the color expected from the
fixture-visible CDC at that position. This narrows the mismatch to the source
state or lookup used during screen conversion; it still does not identify the
cause. The temporary sentinel code was removed.

Transcript SHA-256:
`45b9daf65ea92e2b0ac4d8dd88413f93f7160cb28da5a483d006420a56e208f1`.

### Palette and frame-transaction follow-up

The fixture now calls `ZcTaskFrameRun()` and derives expected colors from the
active Slate palette (`gr_palette[4]` is `0x00B34F4B`, entry 2 is
`0x0073A255`). It still fails with return `0x65`. At the failing location, the
composed CDC and screen cache contain index 2, but the staged raw framebuffer
contains the red entry-4 color. This reproduces with a complete frame, so the
earlier direct-helper/presentation-timing concern was not the root cause.
Invalidating the screen cache and clearing the retained mesh overlay did not
change the result. The unresolved defect is in indexed-to-RGBA conversion or
the palette/global lookup used by that pass. No runtime fix is claimed; the
compatibility item remains open.

### Focused module and compositor probe follow-up

The current dirty worktree rebuilt with `make esp`, then this focused PCI QEMU
probe exited zero:

```sh
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --quick \
  --probe-module /System/DolDoc/DocRecalc.ZC
```

The guest loaded pinned `DocRecalc.ZC`; `TaskOriginalDocRecalcCurrentChecks`
and `WindowDragLiveRenderChecks` returned `0x2a`. The progress-bar fixture also
ran within the DocRecalc test. Transcript SHA-256:
`8a4a2cd86207fc1a92d40e76a40011e01662eedce22ede572fa09752f792a3fe`.

This run does not close the earlier scanout issue: the revised focused fixture
checks the staged CDC directly at the affected pixels and no longer asserts
the raw framebuffer conversion there. The earlier indexed-to-RGBA mismatch
still needs a regression that compares the active CDC, palette entry, staged
raw framebuffer, and presented framebuffer in the same frame transaction. No
palette or screen-transfer runtime fix is claimed.

### Stock module-context suite rerun after progress-bar fixture correction

The corrected fixture keeps the pinned `DrawProgressBars` body unchanged and
counts calls in `DrawProgressBarsProbe`. The upstream-integrity gate and the
full stock module-context target passed on the current dirty worktree:

```sh
python3 scripts/check-upstream.py
FW_VARS_IN=build/edk2-vars.fd make check-stock-module-context
```

The target exited zero. It passed the compiler late-binding, stock
memory-map/parser, conversion-script, SpriteSideBar and God document probes;
DocRecalc loading and its fixture checks; source/compiler recovery and context
checks; system launch; task settings; and window-manager interaction checks.
`TaskOriginalDocRecalcCurrentChecks` and both WindowDrag render probes returned
`0x2a`. Transcript SHA-256:
`1f05d760e171603d02af4f8fffc7ee071d859f6cae86771a32bb7af61002e3af`.

The suite does not assert the previously observed raw-framebuffer palette
conversion sample. That scanout discrepancy remains open despite this suite
passing.

### In-frame scanout parity regression

The DocRecalc fixture now checks eight known red/green pixels at three points
in the same completed frame: `bootstrap_graphics_pixels` (indexed CDC),
`bootstrap_present_raw` (palette-converted staging), and `ZcFbTextPixel`
(visible framebuffer). The values agree at every sample. This targeted PCI
QEMU module probe exited zero after a fresh `make esp` build:

```sh
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --quick \
  --probe-module /System/DolDoc/DocRecalc.ZC
```

Transcript SHA-256:
`f03a93e29a66b13e8251e20a22e8de0b1b5338442570733f69fa6813845071c9`.
Pinned-source integrity validation also passed. This makes the old unlocalized
scanout mismatch unreproducible at these eight sample points; it does not
prove every framebuffer pixel, palette index, zoom mode, or display path.
No runtime palette-conversion code changed.

### DocRecalc fixture assertion correction and module-context rerun — 2026-12-27

The next run failed only at the additional `(1,1)` red assertion. Inspection
confirmed neither draw callback in this fixture writes that coordinate:
`WindowDrawSmoke` writes within its child window at `(90,90)` and onward, while
`WindowParentUnderlay` writes `(90,100)`. The observed index `0` at `(1,1)` was
therefore outside the frame's fixture contract, not evidence of a transfer
failure. Removed that stale assertion and its temporary diagnostic; retained
the eight same-frame checks at callback-written pixels.

The focused PCI QEMU module probe and the complete dependency-aware stock-module
suite both passed afterward:

```sh
FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-docrecalc-current-fixed.log \
  python3 scripts/check-compat.py --pci --quick \
  --probe-module /System/DolDoc/DocRecalc.ZC
FW_VARS_IN=build/edk2-vars.fd make check-stock-module-context
```

`TaskOriginalDocRecalcCurrentChecks` and `WindowDragLiveRenderChecks` returned
`0x2a`; the suite also passed its dependency-aware storage, graphics, DolDoc,
compiler, source-execution, exception, startup, and window checks. Pinned-source
integrity passed. The focused transcript SHA-256 is
`48d4bc724dcf45d02d33e640b9b20669e398ff2797c5489a843bd4fff1668367`; the
full module-probe transcript SHA-256 is
`de7bce448748f0469d058d618b9cc7d2f1c67f6edeb53081e4d6405dfc3f65be`.
No compositor or palette runtime code changed in this correction.

### Current platform and serial recheck

The current worktree passed the Pi host-side platform suite, both MP discovery
configurations, and the opt-in AP-start check:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-pi4-platform check-mp-discovery check-mp-start
```

The host suite passed the Pi FDT/PCIe, DMA, xHCI, read-only FAT32, keyboard,
mouse, bus, framebuffer/audio, partition, block-device and SDHCI checks. QEMU
reported one CPU with `-smp 1`, four CPUs with `-smp 4`, and `online=3/3` for
the opt-in AP-start probe. The APs still park outside the ZealOS scheduler;
this is topology and AP-start evidence, not SMP task execution or target-CPU
job routing.

The serial diagnostic gate was rebuilt and passed on the same worktree:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-serial
```

The test emitted `hc IR OK (front+host)` and exited zero. The gate validates
serial diagnostics and the page-table contract. It does not establish full
application acceptance or physical Pi behavior.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-pi4-mp-current.log` | `70beed5f4420891462b8c7761aca7ff5c0d75a78bc5a49d1ea448e7bcc86d551` |
| `build/check-mp-start-pci.log` | `1e42efdec1be1cba9b6d1d49630c681a32550efc0878e15f0bd1c4971964835d` |
| `build/check-serial.log` | `9aabbe0d4fe5a7cf5a39ff1e385d713c59dbc0a2d7f999c483eaeb7a0a4d2ae5` |
| `build/zealos-aarch64-diagnostics.iso` | `ea742235aa794bfbd0a67a5257b97eef4e7b9d62e896cc5eb9dc50fd303c8a46` |
| `build/kernel.elf` | `a916bff5c6e773c90eb04851c700b8a3a9ce3ee10796fa63c96d1b16e1eeded1` |
| `build/sources.tar` | `cd515b029c6969c0fcfa943a14d0b3bb55f325753a132d2ddeef0e807082d556` |

### Current cooperative task and job baseline

The following current-worktree checks exited zero:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-task-settings
FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-task-scheduler-current.log \
  python3 scripts/check-compat.py --pci --quick --probe-task-jobs
```

The task-settings check covered current directory and drive state, settings
restoration, document settings, and task-scoped file/directory behavior. The
task-job probe covered source execution jobs, nested jobs, task exit, queue
cooperative yield, popup routing, compiler/source exception recovery, and
window-manager task interactions. These checks confirm selected CPU-0 task and
job behavior only; the separate MP probe starts APs but does not run tasks on
them.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-task-settings-current.log` | `ff73114fe1d51f02d20c5e3975c8864a4eaa57d424843495940866990e6b4e94` |
| `build/check-task-scheduler-current.log` | `01226ec345c0c36da620797beda01b2946025295a13e45e39a54d57db8cddb19` |
| `build/sources.tar` | `cd515b029c6969c0fcfa943a14d0b3bb55f325753a132d2ddeef0e807082d556` |

### Math parent-context source probes

The current `make check-stock-module-context` target includes runtime probes
for pinned `Conversion.ZC` and `F32.ZC` conversion/trigonometric routines,
`Vec3.ZC`, `Vec4.ZC`, and `Mat4.ZC`. The conversion, Vec3, Vec4, and Mat4
guest calls all returned `0x2a`; the complete target exited zero. This adds
normal-context evidence for five isolated-catalog blockers. It does not
establish coverage for every function in those modules. Transcript SHA-256:
`fed5900eee1d1ee4e6d0a18dc9806765589fadd5e7c3e4571c2cd81a097f8316`.

### Reproducible host RedSea-growth fixtures

The RedSea-growth host regression no longer depends on three historical UTM
disk snapshots under `build/utm-parity-goal/`. `make
check-redsea-growth-utm-admission` and `make check-redsea-growth-images` now
rebuild the ordinary 128 MiB installer disk, generate a disposable expanded
1 GiB installed-layout image with `scripts/create-redsea-growth-image.py`,
and run the tests against those inputs. The generated 1 GiB fixture contains
the relocated EFI/source banks and a RedSea `/Home/Hello.TXT` file; the
generator preserves the installer template and writes only the disposable
output image.

The complete focused host group exited zero:

```sh
make check-install-layout check-redsea-growth-transaction \
  check-redsea-growth-utm-admission check-redsea-growth-images \
  check-block-range check-block-partition check-block-device check-pi4-fat32
```

Evidence includes admission checks on both 128 MiB and 1 GiB images, 31
file-backed interruption/torn-write cases per size with `Hello.TXT` and the
EFI commit preserved, 3,481 in-memory shared-journal interruption cases,
expanded install geometry through 5 TiB, block-range/partition/device tests,
and Pi FAT32 read tests. This is host-side prototype and storage-boundary
coverage; it does not itself exercise the guest writer.

Transcript SHA-256: `72e79b12dd6a0d888f21ea07e139128470a3ee3f4fbe3c4a1c167e85084133c9`.
The generated 1 GiB fixture SHA-256 for the guest run below is
`ff155fc5e48c9410c80aa317e5d343cc1e6edffb9661dba0dea2778ec70ec9a9`.

### QEMU guest root-directory growth and reboot check

The guest-integrated root growth check passed on disposable 128 MiB and
generated 1 GiB disks using QEMU UEFI with VirtIO storage. Each run created six
root files to force directory growth, logged `RedSea: directory grew safely`,
rebooted from the disk, and reopened `/Home/Hello.TXT` and all six files.
This tests the current guest root-directory growth path and reboot persistence;
it is not a GUI UTM run or physical Pi acceptance. Nested-directory growth and
guest-level interruption/power-cut recovery remain unverified, and automatic
directory growth is still unavailable on Pi.

Reproduction:

```sh
FW_CODE=/opt/homebrew/share/qemu/edk2-aarch64-code.fd \
FW_VARS_TEMPLATE=/opt/homebrew/Cellar/qemu/11.2.0/share/qemu/edk2-aarch64-vars.fd \
make check-redsea-growth-guest-root
```

The target rebuilds its disposable inputs before running. Wrapper transcript
SHA-256: `d06adb8bbe3ce1b619b69105e89521f00bed37b575e7e940d38236bcd90faed9`.
Per-size setup and reboot transcript hashes:

| Run | SHA-256 |
| --- | --- |
| 128 MiB setup | `76b8b25cd54c1c6fa673ee747e02e4660d78e7384c373d3f437cb581c802c29c` |
| 128 MiB reboot | `c8cdb96a72b7feadf1c555178598ccf4052ea68b19c18c736692358a6620253d` |
| 1 GiB setup | `69fe7ae7734701f278e5054150478e025402059d2e24a648d543a56075e1a5d7` |
| 1 GiB reboot | `0ac71a6ca3df77b2f8cc4ea0fadf3f2bfc7d223f155c597c0624f498190a04e2` |

### Current-worktree nested-directory growth and reboot check — 2026-12-27

The disposable QEMU UEFI/VirtIO guest test now grows both the root directory
and a nested `Home/GROWQA` directory. It writes six files at the root and
seven inside the nested directory, forcing each directory beyond one sector
of 64-byte entries. On both 128 MiB and 1 GiB guests, the original
`Home/Hello.TXT` and all thirteen new files passed read-back after reboot.
The command exited zero. This verifies orderly QEMU reboot persistence, not
guest power-cut recovery or physical Pi directory growth. Under the machine's
heavy host load, the 1 GiB reboot startup took 221 seconds; this is not a
performance baseline.

Reproduction with explicitly disposable fixtures:

```sh
cp build/disk.img /tmp/zeal-growth-nested-128.img
python3 scripts/create-redsea-growth-image.py \
  /tmp/zeal-growth-nested-128.img /tmp/zeal-growth-nested-1g.img
FW_CODE=/opt/homebrew/share/qemu/edk2-aarch64-code.fd \
FW_VARS_TEMPLATE=/opt/homebrew/share/qemu/edk2-aarch64-vars.fd \
python3 scripts/check-redsea-growth-guest-root.py \
  /tmp/zeal-growth-nested-128.img /tmp/zeal-growth-nested-1g.img
```

Fingerprints:

- Kernel SHA-256: `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c`.
- Source archive SHA-256: `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50`.
- 128 MiB input fixture SHA-256: `b52bd06a5a55d798cd85e698fb54b78befba22a0a1e1faf001fe57ca66d27343`.
- 1 GiB input fixture SHA-256: `65e54f9fb6e2c711c0eeda594e9019052bc6fe3532c62c7e11eff386d71f9dcc`.
- 128 MiB setup log SHA-256: `21c441f007a29def9c9668913751d474d01356959dfda4c2b8e6a98385f14a69`.
- 128 MiB reboot log SHA-256: `9a35129622e78c7be3b8c836d137a464cbc60538ae4021447a40a71b07fe0796`.
- 1 GiB setup log SHA-256: `1f354564e6df96ea0c251e763ae11540c1c06cc80a346ec29e855a22077a7fed`.
- 1 GiB reboot log SHA-256: `2008bbab23239e1b1836f5e0836000c8fca2fa8e5ff212396b08167c0c3199ea`.

### Source context and native source execution recheck

The source context and upstream `ExeFile` paths were rerun after the current
340-entry catalog and module-context checks:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-source-context
FW_VARS_IN=build/edk2-vars.fd make check-source-execute
```

Both targets exited successfully. The context run verified disk-source
directory masks, project lookup, DocLink resolution, failure cleanup, task
isolation, upstream system launch/server requests, and task-local settings.
The execution run additionally loaded `disk:Tests/SourceExecute.ZC` and
passed native source execution, task-local source execution, overlay, and
source-file checks. This is selected source/task behavior on the single-CPU
QEMU guest; it does not establish compilation or runtime compatibility for all
340 catalog entries, full stock startup, or AP scheduling.

The final QEMU compatibility log from `check-source-execute` has SHA-256
`fffc647098240f94838c18b475860965da051a572cea8f2a94b9b45e62a06de0`.
The run used kernel SHA-256
`5c7c063114999dc6b39a75f46135ed4a20065aa663aaf6196dde6a7df54168ae` and
source archive SHA-256
`f7b9f134a51b018cde90199a1fc751af82538732dc06bbf934c51f42fd8faecb`.

### Stock block-device module context

The source catalog reports `/System/BlkDev/Mount.ZC` as blocked when compiled
without its normal `DiskPart` dependency. The new reproducible target loaded
pinned `DiskPart.ZC` first and compiled `Mount.ZC` successfully in the booted
ZealC system namespace. This classifies that catalog failure as missing
isolated context; it does not verify actual partition or mount operations.

The generated normal-context inventory records one requested source compiled
successfully and the ordered dependency load:
The full stock module-context aggregate now includes this probe plus the
DevInfo context below. It passed on the current tree with:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-module-context
```

### Stock DevInfo context

The isolated source catalog also reports `/System/DevInfo.ZC` blocked at
`PCI_DEV_FILE`. Its pinned startup order loads `/System/PCILookUpSingle.ZC`
first, where that define is declared. A new target reruns this exact context:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-devinfo-context
```

It passed: `Externs.ZC` and `PCILookUpSingle.ZC` loaded, then `DevInfo.ZC`
compiled. This classifies the isolated failure as missing context; PCI
enumeration and the report UI remain separate runtime checks. The generated
inventory regenerated by the aggregate run has SHA-256
`8b8e5fd2743829f909b6d3ad48b5f78d600c0a5bd116b8e94551e55f39b44d03`.

### Stock graphics module context

The isolated catalog's `GrSpritePlot.ZC` diagnostic referenced `GrTextBox3`,
which is provided by `GrComposites.ZC` earlier in stock `MakeGr` load order.
The new `check-stock-graphics-context` target loaded the pinned dependency
prefix in that order, then compiled `/System/Gr/GrSpritePlot.ZC` successfully.
The `GrSpritePlot` source body is unchanged. This verifies the normal-context
compile only; it does not add another graphics rendering case.

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-graphics-context
```

The initial generated context inventory contained one compiled source; its
SHA-256 was `e0dffd55c9fa83507f6d8d9769c5ed0fea819cd7e446d0945281b3e335980b5e`.

The target was then expanded to compile `SpriteCode.ZC` and `SpriteSideBar.ZC`
in the same dependency context. It passed all three sources. `SpriteCode` is
an additional formerly isolated blocker resolved by parent context; `SpriteSideBar`
already compiled in isolation. The final inventory has 17 successful module
loads and three compiled sources, with SHA-256
`761c7f1b8228be1fa8a639c185d6dfed1503c77bd412a032284ca597679b1b7e`. This is
compile coverage only. Separate-file attempts for `SpriteBitMap`, `SpriteEd`,
and `SpriteMain` remain inconclusive because `MakeGr` supplies textual
`SPE_*` definitions around those includes; the monolithic `MakeGr.ZC` compiled
in the full source catalog.

### DolDoc compiler-header context

The isolated catalog's `DocCodeTools.ZC` and `MakeDoc.ZC` entries both stop
first at `KW_ELSE`. Pinned `StartOS` loads `CompilerA.HH` before the system
includes, so the new `check-stock-doldoc-context` target loads that header and
then compiles both files. Both passed:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-doldoc-context
```

The generated context inventory has one successful header load and two
compiled sources; SHA-256
`bb8abbdf0f01cf9a16de63649b23d1beee212cd1a82f3cafc638070554bc5ff6`. This
does not alter source or compiler behavior; it classifies the isolated error
as missing stock header context.

### Home startup keyboard binding recheck

Earlier runs passed twice with an initial `CharScan` recompile against the
host queue, but a later run did not observe a host consumer. That disproved
the earlier acceptance claim. The runtime now recompiles the stock
down-then-up `CharScan` body against unique `ZcSafeMessageScan` and
`ZcSafeMessageGet` externs bound to the safe host readers.

The startup target was then run twice with the revised compositor and popup
acceptance:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-home-autostart
```

The first run passed splash dismissal, visible popup marker and Escape close,
parent result `ans=0x2A=42`, the second splash window, focus restoration,
font toggling and visible terminal input. It then failed at the final Help
screen check because the autocomplete suggestion list remained visible. Its
guest log SHA-256 is
`eadc198585428f8cf3d56d6c2b4c877f7ff1bd20843f0e6078535e3684e1aa73`.

The Help check was updated to accept the autocomplete result before executing
it. A repeat failed the splash-dismissal scanout assertion before reaching the
popup. Its failure-only serial diagnostic then timed out while sending under
host load averaging roughly 700–800. The latest guest log SHA-256 is
`4573aa65e348e162b21bb4210bb97567adedb75beb85313a67c9c638f6dddb9b`; the
source bundle SHA-256 is
`f4ec233bec2baa3dc21d964156c3fc7c9ae714c30907742ca1f4fc90874dd3a1`.

The compositor now clears the transient `gr.dc2` surface at each frame start,
matching the pinned `CGrGlobals` comment that this CDC is updated every
refresh. This passed the full splash/popup portion once, but the repeat did
not. An earlier failure-only sample counted calls into the source compositor,
but that counter does not prove the published scanout is fresh. Treat the
change as an incomplete fix until repeated runs pass under normal host load.

### Foreground-layer follow-up

Inspection of the failed scanout showed the splash title and motto rectangles
were still present after Escape. The bridge had cleared `gr.dc2`, but the
transparent foreground surface (`gr.dc`) that receives task `draw_it`
callbacks remained persistent. The compositor now clears both transient
surfaces before rebuilding each frame in both the source and fallback paths.
This follows the stock frame order, where visible task windows and ODEs are
redrawn before the foreground layer is blotted onto `gr.dc2`.

`make check-upstream`, `python3 -m py_compile scripts/check-compat.py`, and
`git diff --check` passed. `make iso` rebuilt the UTM installer ISO and its
source bundle; the artifact hashes are recorded below. The host load remained
above 700, so the QEMU splash-dismissal regression was not rerun. The fix is
therefore source-reviewed and build-verified, but not yet behaviorally
accepted; graphical Home startup remains partial until the targeted probe
passes repeatedly under normal host load.

```text
sources.tar  22c080c9c9fbb02ed4f24553c306c3c106a1ea01e647ac265d7f519bdfa8b888
ISO          acee3814dbd9ba32a9631f54ab1596cf000d511dbd1e9ab435b3b6ea7bb33aac
```

The popup test's prior serial-root invocation had different parent/window
geometry from ordinary graphical terminal use. The corrected test invokes a
synchronous popup from the graphical terminal, checks its visible marker,
dismisses it, and checks the terminal result. That path passed in the first
run and was not reached in the repeat.

The initial direct-call binding remains a likely explanation for the missing
consumer in the earlier run. The unique bridge now provides evidence that the
current Escape pair is consumed. Stale-splash rendering remains intermittent.
This is QEMU evidence only, not physical Pi acceptance.

### Post-keyboard-fix source catalog attempt

The full source catalog was rerun after the `CharScan` binding change with:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-program-catalog-char-scan-quick.log \
python3 -u scripts/check-compat.py --pci --quick --probe-program-catalog
```

It progressed through the early stock checks and multiple app loader contexts,
then hit the harness's 180-second response timeout while compiling
`/Apps/Budget/BgtAccts.ZC` with `/Apps/Budget/Load.ZC`. A preceding non-quick
attempt timed out on `/Apps/ToTheFront/TTFLib.ZC`. During these attempts the
host load average was above 1,000, so these are inconclusive slow-run results,
not a confirmed compiler failure. The latest incomplete log SHA-256 is
`314cd1224cb1657c1519677418019e0621d3867f7d13e4bb1968232803307c13`.
At that point the last completed sweep predated the keyboard fix. The complete
post-fix catalog has since finished successfully; its counts and fingerprints
are in the latest source-catalog section below and in the linked source-catalog
report.

## Host storage regression rerun — 2026-12-26

On the current dirty worktree, the following focused tests passed:

```sh
make check-block-device
make check-redsea-growth-transaction
make check-redsea-growth-images
make check-pi4-platform
```

The block-device test passed partition-bounded RedSea/source-bank I/O and FAT
isolation. The transaction suite passed journalled root, nested, UTM-relative,
and Pi-private-journal relocation failure points, including torn writes,
interrupted commits, and cross-link/cycle rejection; its shared-journal test
passed 3,481 interruption points and torn writes. The file-backed image test
passed 31 interruption runs each on disposable 128 MiB and 1 GiB images while
preserving `Hello.TXT` and the EFI commit. This is host-side evidence and does
not replace guest boot, directory-growth, or cold-reboot verification.

The Pi platform group passed FDT/PCIe configuration, DMA arena and xHCI ring
checks, FAT32 reads, USB keyboard/mouse and bus behavior, native framebuffer
layout, HDMI audio policy, partition bounds, and SDHCI helper/card read-write
checks. This remains host-side driver/contract evidence; it is not a boot test
on a Raspberry Pi 4B.

## Latest complete source catalog and Home startup rerun — 2026-12-26

The full pinned-source catalog completed after the keyboard binding and Home
foreground compositor fixes:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-program-catalog
```

It classified all 340 entries: 258 compiled in isolation, 16 were explicitly
excluded for architecture-specific paths, and 66 remained blocked in isolated
context. The two normal-load probes for ToTheFront and X-Caliber passed. The
inventory and detailed diagnosis are recorded in
[the source-catalog report](utm-source-catalog-2026-12-26.md). This supersedes
the earlier timeout note above. Catalog completion does not establish runtime
behavior for each source or normal-context success for every blocked entry.

The targeted graphical Home check then passed on the current rebuilt sources:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-home-autostart
```

The run verified the splash graphic cleared after dismissal, a popup opened
and closed from the graphical terminal with the parent result restored, a
secondary ZSplash window animated and closed, focus returned to the terminal,
Ctrl-Alt-F toggled fonts, and terminal input accepted and ran `help`. The
command exited successfully. One transient input-visibility assertion
recovered during this run, and the host remained heavily loaded; this single
pass is stronger evidence for the compositor fix but does not establish stable
repeatability. Keep graphical Home startup partial until repeated runs pass
under normal host load.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-home-autostart-pci.log` | `de80b06d3b27a628e8a69f6bddc447c7fa35979b2f6aeed84c1160a60a1c0857` |
| `build/check-program-catalog-pci.log` | `530e43db8cb7f92473f0346f4e12d3a9271581aead709e83de7b361439fed924` |
| `build/program-catalog.json` | `523776d4bea47243b53d5a2564599d9de491aabc37ffff9c25200137957e5c27` |
| `build/kernel.elf` | `aad5d07601bf152034f751a3344bd79f31045fb5aaee35c531ee53e238306337` |
| `build/sources.tar` | `22c080c9c9fbb02ed4f24553c306c3c106a1ea01e647ac265d7f519bdfa8b888` |

The Home check was repeated once more after the catalog and module-context
gates. It again exited successfully, passing splash dismissal, popup close and
parent result restoration, ZSplash animation and close, font toggling, and
terminal return/input. The host load average was still elevated, so this makes
two post-fix passes but does not meet the normal-load repeatability gate.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-home-autostart-pci.log` | `4491016206aefb401f5f2f291e278f2ed5038f4aa2311107db28bfb5d8624924` |

## Current Pi and stock-context gate rerun — 2026-12-26

`make check-pi4-platform` passed again on the current worktree. The rerun
covered FDT/PCIe, DMA and xHCI, FAT32, USB input and bus behavior, framebuffer,
audio policy, partition bounds, and SDHCI card I/O with ASan/UBSan enabled.
Transcript SHA-256:
`7cdf52ce19c7e6a0cf99f0eb18d5e4650a654b9ff57f8a6fa516d6aaff535214`.
This remains host-side evidence, not physical Pi acceptance.

The aggregate source-context target now includes the graphics, DolDoc, and
x86 backend context probes, so these pinned dependency-order checks cannot
silently be skipped when the overall stock module gate is run.
`FW_VARS_IN=build/edk2-vars.fd make check-stock-module-context` passed after
that change. The graphics probe again compiled `GrSpritePlot.ZC`,
`SpriteCode.ZC`, and `SpriteSideBar.ZC`. The DolDoc probe compiled
`DocCodeTools.ZC` and `MakeDoc.ZC`. The backend probe compiled `BackA.ZC` and
`BackC.ZC`; `BackB.ZC` reached `ICFConvert`, which is declared by x86-only
`BackFA.ZC`. The full gate also passed its compiler recovery, source
execution, exception, task, math, DocRecalc, and window checks. Forty-seven
catalog blockers still lack a passing named normal-context probe; `BackB` is
now specifically diagnosed at the x86 backend dependency boundary.

The pinned `/StartOS.ZC` was separately compiled with `CCF_JUST_LOAD` through
`ExeFile2` in the already booted ZealC system namespace. It compiled
successfully, unlike the earlier generic probe after `zreset`. This rules out
that reset-context diagnostic as a source-level failure in the running guest
namespace, but remains compile-only evidence and does not execute the full
startup continuation. The exact inventory and hashes are in the
[StartOS context record](utm-startos-source-context-2026-12-26.md).
The probe is now the `check-stock-startos-context` prerequisite of the
aggregate stock-module gate, so subsequent context runs repeat this check.

## KeyGet idle state and direct startup recheck — 2026-12-27

The guest `KeyGet` bridge now uses a dedicated scheduler wait kind. A blocked
task publishes `TASKf_IDLE` for stock `TaskWait`, and the scheduler makes it
runnable again when its own or popup-parent queue contains a key message. The
queue readiness check is non-consuming; `KeyScan` still owns dequeue and key
description filtering. The focused `TaskKeyChecks` fixture verifies the idle
bit and that a posted `C` wakes the child, which exits with the expected value
and scan code. The focused PCI probe and the task section of the upstream probe
both passed:

```sh
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --quick --probe-task-keywait
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --quick --probe-upstream
```

The upstream task probe initially stopped at `TaskEnd.ZC` because the runner
had not loaded `KernelC.HH`, which declares `sys_task_being_screen_updated`.
Loading the stock declaration before that fixture fixed the test setup; the
subsequent run passed `TaskEnd`, task waits, key paths, and the remaining
upstream task probes. This is a source-context correction, not a new runtime
binding.

The direct full-`StartOS` probe was rerun separately and still timed out before
the serial prompt. Its trace shows `StartOS` waiting on task 2 while the
terminal and window manager yield; it does not show that the terminal reached
`KeyGet`. Therefore the KeyGet fix does not close the full-startup issue, and
the prior `StrPrint` exception was not reproduced in this run.

A 40-second follow-up captured the `TaskWait` predicate directly. The waited
terminal is its own input filter and its server-control ring is linked, but
the task flags are `0x00000400`: neither `TASKf_IDLE` nor
`TASKf_CMD_LINE_PROMPT` is set. This narrows the startup stall to the terminal
not reaching its prompt-ready state; it is not evidence that the `TaskWait`
predicate itself is broken. The cause still needs to be traced through the
terminal startup path.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-taskkeys-keywait-focused.log` | `68cc3fe60882d083ccb48d465bcc2439b4f769a6163c223f2daacbc072d4081a` |
| `build/check-upstream-taskkey-startos-2026-12-27.log` | `1d8772d15bafff6440d3cefc4ab48e7ceb95a50dae31efd9ff679c4870367a4e` |
| `build/check-stock-startos-keywait.log` | `9511c30a9e2b3642a9dae4f1c58ad5be1d237f60a36c5d545d9807e00a7c4165` |
| `build/check-stock-startos-idle-predicate-40s.log` | `5530483631c899b1d78a10259afa74408b8909a801f89fc49f4d8b3a4995d29c` |
| `build/kernel.elf` (task-key probe) | `0fc77c832678af755dc453856beea346adb591c7ff9f3655268e31df5585efbb` |
| `build/kernel.elf` (StartOS predicate probe) | `4667c320c8f70612cb8eacbda991bd32425fdb47644a86cbd4ecec420d61d710` |
| `build/sources.tar` | `65f54f276f4d6d3093e98160bf67efc6645d9d422e90eb25dc66e38eb8b6ea07` |

The focused keyboard-wait regression was rerun after rebuilding without the
temporary startup tracing overlays. `TaskKeyChecks` again returned `0x2a` and
the guest status reported `failed=0`. The full direct-startup probe was also
rerun against that clean source bundle with a 40-second timeout. It reproduced
the same partial startup: `StartOS` waits for task 2, the terminal yields, and
the window-manager task resumes, but the terminal never reports idle or a
command-line prompt before timeout. The source-marker overlays used to locate
the first `Dir` output yield were removed; they were diagnostic-only and are
not part of the rebuilt source bundle. Full `StartOS` remains unverified.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-taskkeys-keywait-current.log` | `c4bb8188178a7aae6e37154f765090021d55d856453a9ed6287e65392f9dd2fe` |
| `build/check-stock-startos-clean-40s-2026-12-27.log` | `5530483631c899b1d78a10259afa74408b8909a801f89fc49f4d8b3a4995d29c` |
| `build/kernel.elf` | `a824637c2693e1af79f8d756ed22bf1bb2e54d0c3e498740b21bd167c0a9b51d` |
| `build/sources.tar` | `65f54f276f4d6d3093e98160bf67efc6645d9d422e90eb25dc66e38eb8b6ea07` |

The next instrumented rerun confirms that task 1 clears
`SEMA_JUST_PUMP_MESSAGES` and sets `SEMA_REFRESH_IN_PROGRESS` on both of its
first two refresh attempts. The first attempt reaches the instrumented screen
wrapper and then calls `SleepUntil` with a deadline already behind the host
monotonic clock. The second attempt sets the refresh semaphore but does not
reach that wrapper or another `SleepUntil` entry before the 25-second probe
timeout. Input-state markers at the preceding window hit-test show no key,
GUI/CTRL modifier, mouse-button, or wheel input. This narrows the stall to the
second refresh path after the refresh semaphore is set; it does not yet prove
whether the path is blocked before dispatch or running a different source
`GrUpdateScreen` implementation. The current manager has multiple typed
`winmgr` global instances, so the first timing sample was ambiguous and is not
used as evidence for a timing defect.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-stock-startos-active-winmgr-2026-12-27.log` | `827e233fdb2b9a50cda21ee1208a6c30506652c7b0b96c7b52013e4a700a494d` |
| `build/kernel.elf` | `d63b6afe0d006eed44f632ef23d86da99e4a8edbbeaf78ba5b79b7bb7c43d678` |
| `build/sources.tar` | `5fe9230059058836822e00c047b97ba201a07a410611a491c2c827d93c9d9cd4` |

A follow-up dispatch trace confirms that the stock `GrUpdateScreen` JIT
function is present and non-extern at both pump checks. On the second attempt,
the manager sets `SEMA_REFRESH_IN_PROGRESS`, but no second screen-wrapper
entry/return or `SleepUntil` is recorded before timeout. This narrows the
remaining investigation to the second call path through the stock refresh
function or its call boundary; it does not establish a rendering-loop defect.
The first and second manager dispatches resolve to the same function pointer.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-stock-startos-screen-dispatch-2026-12-27.log` | `b378e5decfb9c09d6e41ae920a493b37fa1a3066fc4661f93dae0b617261de91` |
| `build/kernel.elf` | `67c0abec3d0346606d4d27c043b5634834569df3f0eeb098e4f43d91c844f79a` |

## Guest directory growth power cut and upgrade

On December 28 the interruption checker ran against the current disposable
128 MiB image and a 1 GiB fixture expanded from the same image. It killed each
QEMU process after observing the RedSea ownership marker, undo journal header,
and first undo descriptor on disk. Both reboots logged
`RedSea: directory recovery completed`. Each guest reopened the original
`/Home/Hello.TXT` and all six preexisting nested files. A graphical Upgrade
with the current ISO completed on each recovered disk, and the same seven
files opened again after reboot.

```sh
python3 scripts/create-redsea-growth-image.py build/disk.img build/preview3-growth-expanded.img
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-redsea-growth-guest-interrupt.py \
  build/disk.img build/preview3-growth-expanded.img build/zealos-aarch64-preview3-current.iso
```

The checker exited 0. Its run transcript is
`build/check-preview3-growth-interrupt-run.log` with SHA-256
`baa20adb06416344e5784f7bbc8dfe641b19189322c76c112a91c004ee43da8c`.
The per-guest transcripts are in `build/redsea-growth-guest`. The checks cover
one observed journal interval per layout. Pi hardware uses a separate journal
and still needs physical recovery testing.

## Interactive USB Doodle recheck

On December 28 the NEC USB interactive gate passed device enumeration,
compiler fixtures, mouse button edges, and Mass Spring placement, rendering,
physics, reset, and return to the prompt. Doodle opened and closed its color
picker, but the held drag did not show the required red stroke. The initial
failure and a repeat that waited for each popup pointer transition and sent
several drag motions produced the same missing preview. Those temporary test
changes were removed. The passing assertions from earlier runs do not clear
this failure on the current tree, and the later applications in this gate
were not reached. The next diagnostic should trace the picker result and
Doodle's left-down and motion messages through the ARM64 task bridge.

| Guest transcript | SHA-256 |
| --- | --- |
| `build/check-preview3-stock-interactive-guest.log` | `d16409a924573b06b11debccf4819a8147001cabc3cb4e2c639613af1c4e1bc9` |
| `build/check-preview3-stock-interactive-synced-guest.log` | `f8a6dd9d32df34df44e6300a9fc10c539957fe1f91fc479e6108711d75c9e1ed` |

### Retained foreground fix

The instrumented Doodle returned color 4 (red), received the left-down and
motion messages, and set its drawing color to XOR red against transparency.
The compatibility compositor had been clearing the foreground bitmap on each
refresh. Stock drawing through `gr.dc` retains that bitmap. The ARM64 full
and fallback compositor paths now preserve it, and ZSplash requests a one-time
clear when it restores its previous draw callback.

The unmodified Doodle passed its picker, red preview, retained stroke, cleanup,
and prompt recovery checks. The full NEC USB interactive gate exited 0,
including Mass Spring, Life, TicTacToe, MathAudioDemo, and PredatorPrey. The PCI
Home autostart gate exited 0 and verified ZSplash animation, dismissal,
foreground cleanup, font switching, and return to terminal input.

| Run log | SHA-256 |
| --- | --- |
| `build/check-preview3-doodle-retained-run.log` | `6b17d73ecc3b7807b3b0ce0291f6047b4b4d3c0ea50f56d00e8ff42efe7d3d6f` |
| `build/check-preview3-splash-retained-run.log` | `73a8c14e904eedeb80b7e7ff7ebd842e3eabb08a607c8527bdd90c07295901a6` |
