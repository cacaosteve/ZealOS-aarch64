# ARM64 Preview 3 compatibility checklist

Status snapshot: 2026-12-28. This checklist summarizes the current dirty
development tree; it is not a release certification. Follow the linked test
records for exact source revisions, build hashes, commands, and limits.

The latest source-catalog and direct-startup evidence is summarized in the
[2026-12-27 compatibility baseline](compatibility-baseline-2026-12-27.md).

Baseline revisions for this snapshot:

- ARM64 checkout: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0` on local branch
  `recovered-worktree-snapshot`; the working tree contains uncommitted changes.
- ZealOS source: `eee210f4379ba3d00b47507f336a158eefb2c993`.
- Aiwnios compiler import: `e155e87a4a4ddae4cd7f25685d9db8869fd45a40`.

## Verified

- [x] UTM/QEMU ARM64 boot, installer, installed-disk boot, saving and cold
  reboot persistence, including both virtual SCSI CD and USB CD install paths.
  These are disposable QEMU checks, not a live UTM GUI run. See the
  [current candidate artifact report](preview-3-current-artifacts-2026-12-27.md).
- [x] The full 340-entry pinned upstream source catalog completed after the
  `CharScan` binding and Home foreground-layer fixes: 258 isolated compiles,
  sixteen documented architecture exclusions, and 66 isolated-context
  blockers. `/StartOS.ZC` compiled in the catalog; this does not prove the full
  startup sequence. Both ToTheFront and X-Caliber normal-load probes passed.
  See the
  [catalog report](utm-source-catalog-2026-12-26.md).
- [x] The latest full catalog rerun accounted for all 340 paths. It recorded
  254 successful compile probes, four sources covered through their including
  program, 16 architecture exclusions, and 66 blocked compile probes.
  ToTheFront and X-Caliber passed normal loading. See the
  [completed catalog rerun](utm-source-catalog-2026-12-26.md#full-catalog-rerun--2026-12-28).
- [x] The startup-header fixture verifies stock `HashTablePurge`,
  `StrCompare`/`StrNCompare`, the ARM64 `PUSHFD`/`POPFD`/`CLI`/`PAUSE`
  compatibility macros, and repeated compiler reset followed by loading the
  KernelA/CompilerA/KernelB/KernelC/CompilerB header sequence. `zreset` now
  clears the cached CPU-structure pointer and size before rebuilding allocator
  arenas, preventing a stale 14-byte allocation from being reused as a 128-row
  CCPU array. `make check-stock-startup-headers` passed on 2026-12-27. This
  does not prove full StartOS execution; see the latest
  [baseline update](compatibility-baseline-2026-12-27.md#startup-header-reset-regression--2026-12-27).
- [x] The current direct pinned `StartOS.ZC` PCI QEMU probe completed five
  consecutive full desktop compositor frames on the current kernel/source
  bundle. The later direct probe also observed pointer movement and both
  terminals reaching their prompt wait, with `StartOS.ZC` returning success.
  After splash dismissal, typing `40+2;` displayed `ans=0x0000002A=42`.
  See the [direct startup result](utm-startos-direct-execution-2026-12-26.md#stock-prompt-and-command-result).
- [x] ARM64 compiler/backend late binding resolves a global defined after its
  use, both later in the same source unit and in a later source unit. A named
  `_extern REMOTE_DATA` that has no provider is now rejected with a clear
  compile-time diagnostic instead of emitting a null access. The guest test
  then loads the provider and reads back `42`; a separate same-unit late-bind
  fixture also returns `42`. See the
  [regression record](utm-regression-2026-12-26.md#full-iso-compatibility-rerun--2026-12-26).
- [x] A focused PCI QEMU module probe loaded pinned
  `System/DolDoc/DocRecalc.ZC`; `TaskOriginalDocRecalcCurrentChecks` and
  `WindowDragLiveRenderChecks` returned `0x2a`. This verifies those fixture
  checks against the staged CDC and window compositor, not the raw-framebuffer
  color-conversion path. See the [regression record](utm-regression-2026-12-26.md).
- [x] Pinned stock numeric `IC_RBP_GET` declarations reach the existing ARM64
  frame-pointer intrinsic implementation. A guest call through opcode `0x71`
  returns a non-null frame pointer. This lets the catalog compile
  `System/Debug.ZC`. See the [catalog report](utm-source-catalog-2026-12-26.md).
- [x] Selected current-worktree serial, packed-sprite, System launch/server,
  stock module-context, and interactive application checks pass. See
  [current regression evidence](utm-regression-2026-12-26.md),
  [Pi host tests](utm-pi-host-regression-2026-12-25.md), and the
  [packed raster record](packed-sprite-raster-2026-11-18.md).
- [x] With the retained foreground fix, the NEC USB interactive gate passed
  Doodle, Mass Spring, Life, TicTacToe, MathAudioDemo, and PredatorPrey. The
  PCI Home startup gate also passed ZSplash animation, dismissal and cleanup,
  font switching, and terminal input recovery. See the
  [foreground regression results](utm-regression-2026-12-26.md#retained-foreground-fix).
- [x] A focused PCI QEMU check verifies that a spawned task blocked in stock
  `KeyGet` publishes `TASKf_IDLE`, then wakes and consumes a queued key.
  `TaskKeyChecks` returned `0x2a`; the `GUEST_WAIT_KEY` readiness check keeps
  the blocked task parked until a key message is present. See the
  [2026-12-27 regression record](utm-regression-2026-12-26.md#keyget-idle-state-and-direct-startup-recheck--2026-12-27).
- [x] Mesh per-pixel diagnostic bookkeeping is disabled by default and remains
  available to explicit probes. The default-off fixture and enabled live
  GrModels, KeepAway, and Titanium checks pass in disposable PCI QEMU. See the
  [mesh diagnostic acceptance record](utm-mesh-diagnostics-2026-12-26.md).
- [ ] Graphical Home startup remains partial. Two fresh QEMU runs after the
  `CharScan` keyboard binding and both transient compositor-layer clears passed
  splash dismissal, popup display/close, ZSplash animation/close, terminal focus
  restoration, font toggling, and return to terminal input. An earlier run
  under heavy host load failed splash dismissal, and these two passes also ran
  under elevated host load. Repeat under normal host load before changing this
  status. See the
  [regression recheck](utm-regression-2026-12-26.md#home-startup-keyboard-binding-recheck).
- [x] `make check-pi4-platform` passes on the current dirty worktree for
  FDT/PCIe, DMA/xHCI, FAT32 reads, USB keyboard/mouse/bus, framebuffer and
  audio policy, partition bounds, and SDHCI helpers/card I/O. This is host-side
  testing, not a physical Pi boot or hardware acceptance. See the
  [regression record](utm-regression-2026-12-26.md#host-storage-regression-rerun--2026-12-26)
  and the latest [platform and journal rerun](compatibility-baseline-2026-12-27.md#host-side-pi-platform-and-redsea-transaction-rerun--2026-12-27).

## Partial

- [ ] ZealC compatibility: the 66 non-excluded isolated-context blockers have not all been
  reproduced with their normal parent-module context. Some are missing
  declarations, some are x86-only assembly, and some may be genuine compiler
  or runtime gaps. The current module-context suite confirms eleven catalog
  blockers compile when their stock parent context is loaded: `Merge`,
  `ConversionScript`, `GodDoodle`, `GodSong`, `HolySpirit`, `MakeGod`,
  `Conversion`, `F32`, `Vec3`, `Vec4`, and `Mat4`. The aggregate target also
  compiles `System/BlkDev/Mount.ZC` after `DiskPart.ZC` and
  `System/DevInfo.ZC` after `Externs.ZC` and `PCILookUpSingle.ZC`. A separate
  DolDoc context check loads `CompilerA.HH` and compiles `DocCodeTools.ZC` and
  `MakeDoc.ZC`, resolving their isolated `KW_ELSE` diagnostics as missing
  parent-header context. The graphics context check compiles `GrSpritePlot.ZC`
  and `SpriteCode.ZC` with their pinned `MakeGr` dependency prefix loaded;
  `SpriteSideBar.ZC` also passes there, though it already compiled in
  isolation. The compiler-backend context probe also compiles `BackA.ZC` and
  `BackC.ZC` after the pinned compiler declarations, optimizer helpers, and
  `BackLib` are loaded. `BackB.ZC` still references `ICFConvert` from
  `BackFA.ZC`; loading that module is blocked because its x86 assembly template
  externals are not bound in the ARM64 guest. The named passing context targets
  now cover 24 of the isolated blockers, including `HomeWrappers.ZC` and
  `HomeKeyPlugIns.ZC` after their MakeHome dependencies. The targeted catalog
  run confirmed that `SpriteBitMap.ZC`, `SpriteEd.ZC`, and `SpriteMain.ZC`
  compile through the complete `MakeGr.ZC` include chain. This covers
  compilation in context. Runtime sprite-editor coverage is tracked separately.
  Forty-two entries still lack a passing named context result. One of them,
  `BackB.ZC`, remains blocked on the x86-only `BackFA.ZC` assembly dependency.
  The separate staged `MakeSystem` evidence is recorded independently.
  The four math probes
  also check representative conversion/trig, vector, and matrix results at runtime; see
  the current run hash in the [source-catalog report](utm-source-catalog-2026-12-26.md).
- [ ] Kernel task behavior: cooperative CPU-0 round-robin, task lifecycle,
  queues, waits, and selected server paths are tested. The upstream per-core
  scheduler and SMP job routing are not implemented. The latest disposable
  one-/four-CPU discovery and AP start-and-park probes passed; they do not
  establish task execution on APs. See the [multicore scheduler evidence](utm-multicore-scheduler-gap-2026-12-26.md#current-worktree-topology-and-ap-entry-rerun--2026-12-27).
- [ ] Startup: direct pinned `StartOS.ZC` executes an interactive command
  through the ARM64 bridges. Sustained operation and application coverage
  through the direct path remain open. See the
  [direct input probe](utm-startos-direct-execution-2026-12-26.md#stock-prompt-and-command-result).
  See the [latest baseline](compatibility-baseline-2026-12-27.md#current-source-catalog-and-direct-startup-gate--2026-12-27),
  [StartOS context probes](utm-startos-source-context-2026-12-26.md), and the
  [direct execution history](utm-startos-direct-execution-2026-12-26.md).
- [ ] Filesystem: tested RedSea/source persistence and selected growth and
  recovery paths do not establish complete stock metadata, namespace, or
  interruption behavior on every UTM and Pi storage path.
  Host-side evidence covers 128 MiB legacy and generated 1 GiB expanded
  RedSea fixtures, including 31 interruption/torn-write cases per size and
  read-only EFI journal admission. A QEMU UEFI/VirtIO guest test grew the
  root and a nested `Home/GROWQA` directory on both sizes, then reopened the
  original file, six root files, and seven nested files after reboot. This
  also has a separate power-cut check. Both layouts recovered after QEMU was
  killed during a nested-directory journal write, then kept the original
  seven files through a graphical upgrade and reboot. See the
  [guest interruption results](utm-regression-2026-12-26.md#guest-directory-growth-power-cut-and-upgrade).
  New raw Pi images and fresh in-guest installs
  reserve a marked journal before the source banks; host tests verify
  reservation, rediscovery, invalid-marker rejection, and rollback before
  writers are enabled. The Pi guest growth path is connected and builds, and
  the shared relocation test covers 113 Pi-private-journal failure points with
  torn writes. Booted Pi growth and interruption testing remain unverified.
  Physical Pi 4B testing confirms automatic startup binding and file
  persistence after a cold reboot, but does not establish directory growth or
  interruption recovery. UTM and Pi use different journal layouts and need
  separate runtime evidence. See
  [the 2026-12-26 storage regression record](utm-regression-2026-12-26.md#reproducible-host-redsea-growth-fixtures).
  Pi journaled-growth implementation and host-test evidence are summarized in
  [the Pi growth acceptance record](pi4-journaled-growth-implementation-2026-12-26.md).
- [ ] Graphics and applications: stock-derived raster comparisons and
  selected interactive demos pass. This is not a full application sweep or
  proof of parity for every transform, depth, callback, brush, or mesh-lighting
  case.
- [ ] Self-hosting: the ARM64 development environment uses the pinned Aiwnios
  ZealC compiler/runtime integration. It does not establish that the complete
  upstream x86 compiler and kernel sources build and run unchanged on ARM64.

## Missing

- [ ] Per-core ZealOS scheduler, task execution on APs, and target-CPU job
  routing. The guest currently reports `mp_count=1`. See the
  [multicore scheduler gap audit](utm-multicore-scheduler-gap-2026-12-26.md)
  for the pinned stock contract and the observed ARM64 boundary.
- [ ] Broader interactive acceptance of the direct pinned `StartOS` path.
  QEMU verifies keyboard, pointer, clock synchronization, and a stock
  `MessageLoop` session through exit and prompt recovery. Broader app
  coverage and current-build UTM GUI and Pi checks are still open. See the
  [direct session record](utm-startos-direct-execution-2026-12-26.md#stock-window-manager-clock-and-messageloop).
- [ ] Full source and bundled-application compatibility, with all blockers
  classified in normal module context and runtime behavior checked where
  applicable.
- [ ] Screen-transfer parity is only sampled. The latest full-frame DocRecalc
  fixture compares indexed CDC, palette-converted staging, and visible
  framebuffer at eight red/green pixels, and all match. This does not cover
  the full screen or every palette/index/zoom path; the earlier unlocalized
  scanout diagnostic has not been reproduced at those samples. See the dated
  [regression record](utm-regression-2026-12-26.md).

## Intentionally different

- [x] The current task bridge remains single-CPU; it does not advertise APs as
  runnable ZealOS CPUs while per-core scheduler state is absent.
- [x] Legacy x86-only boot and NIC drivers are excluded from ARM64 paths;
  UTM uses VirtIO and Pi uses its ARM64 platform drivers.
- [x] Bounded raster, storage, and recovery behavior is retained where stock
  behavior can exhaust traversal or damage data. Each behavioral difference
  must remain tied to a regression and documented limit.

## Untested

- [ ] Physical acceptance of the fresh 1 GiB
  Pi candidate listed in the [current artifact record](preview-3-current-artifacts-2026-12-27.md). Its Pi payload structure
  passed host checks and no card was flashed. A QEMU `raspi4b` trial of an
  earlier candidate produced no serial output in 90 seconds; it is
  inconclusive and did not boot this fresh image. Earlier user tests of other
  Pi images do not prove this candidate. See the
  [current artifact record](preview-3-current-artifacts-2026-12-27.md#stock-prompt-candidates--2026-12-28).
- [ ] Exhaustive stock parity across all bundled applications, storage
  combinations, and graphics inputs.
- [x] The current `FW_VARS_IN=build/edk2-vars.fd make check-compat-pci`
  integration gate exited 0. It passed the compiler/source exception recovery
  suite, graphical keyboard/caret/pointer input, post-window-demo prompt
  visibility and command execution, cooperative task round-robin, and the
  staged MathODE module probe. This is a PCI QEMU gate, not full stock
  application coverage or UTM GUI/physical Pi acceptance. See the
  [current artifact report](preview-3-current-artifacts-2026-12-27.md#stock-prompt-candidates--2026-12-28).
- [ ] Full SMP, multicore contention, and all stock timer/interrupt modes.

Update this checklist when a test changes a status, and keep the exact evidence
in the linked dated acceptance records.
