# ARM64 compatibility baseline — 2026-12-27

This is a reproducible snapshot of the current development worktree, not a
release certification. The checkout contains uncommitted changes, so the Git
base alone does not identify the exact source tree used for the tests.

## Source revisions

- ZealOS: `eee210f4379ba3d00b47507f336a158eefb2c993`
- Aiwnios compiler import: `e155e87a4a4ddae4cd7f25685d9db8869fd45a40`
- ARM64 repository base: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`
- Branch: `recovered-worktree-snapshot`
- Worktree: dirty (151 status entries); the base commit is not a complete
  identifier for the tested source.

## Checks completed

`python3 scripts/check-upstream.py` passes as a prerequisite in both the
startup-header test and the full catalog target. It verifies the pinned
Aiwnios originals and documented port patch, unchanged pinned ZealOS files,
and the listed upstream body-preservation fixtures.

The complete source inventory was rerun in disposable PCI QEMU:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-program-catalog
```

All 340 entries were accounted for: 258 compile in their tested contexts, 16
are explicitly excluded as architecture-specific, and 66 fail the isolated
compile probe. `/Apps/ToTheFront/Load.ZC` and `/Apps/X-Caliber/Load.ZC` both
pass normal-load probes. The 66 isolated failures are not 66 established
compiler defects: several need their stock parent-module context, while others
depend on x86 compiler or hardware facilities. Compilation is not runtime
acceptance for each application or proof of complete stock startup.
The latest repeat completed on this worktree with the same 258/16/66 split and
the same catalog JSON hash recorded below.

`make check-stock-startup-headers` passes. The guest fixture returns `0x2a`
after checking the pinned header order, `Fs`/`Gs` context, `Cd(__DIR__)`,
stock hash purge behavior, ARM64 interrupt-state macros, and case-sensitive
`StrCompare`/`StrNCompare` behavior.

Direct execution of pinned `StartOS.ZC` remains **partial and failing**. The
disposable PCI QEMU probe now seeds the KMain `sys_task = Fs` prerequisite and
advances through the stock header sequence, `Cd(__DIR__)`, `Training.ZC`,
`Memory.ZC`, `Math.ZC`, `MathODE.ZC`, and into `GrInitA.ZC`. Reaching those
modules required repairing the address used to identify the `sys_task` slot,
providing the stock `HashTablePurge` semantics, binding string/math/scheduler
imports at the nested KernelC include boundary, and publishing the ARM64
single-core definitions of `PUSHFD`, `POPFD`, `CLI`, and `PAUSE` before
`Memory.ZC` is compiled.

After the `DefineListLoad` blocker was bridged, the latest direct run compiled
through `GrInitB.ZC` and `GrMath.ZC`, then stopped while compiling
`GrScreen.ZC:33` with `Expected ':' after label candidate 'TextBorder'`. Stock
`MakeGr.ZC` includes `GrTextBase.ZC` before `GrScreen.ZC`, so this points to a
remaining source-visibility/context issue in the direct startup path. It is
not yet evidence that the upstream function body is incompatible. The full
startup and desktop continuation remain unverified. See the
[direct startup trace](utm-startos-direct-execution-2026-12-26.md). A fresh
2026-12-27 direct-probe rerun reproduced the same boundary after temporary
diagnostics were removed; this confirms the failure is not an artifact of the
instrumentation.

These results use the PCI QEMU path. They are not a fresh UTM GUI acceptance
run or physical Pi 4B verification of these changes.

## Artifact fingerprints

SHA-256 hashes of the generated build-local evidence:

| Artifact | SHA-256 |
| --- | --- |
| `build/check-program-catalog-pci.log` | `3c619c1ceceecd7b5b1bfa84a4d6ef8b7bd09023095e6944f071953d325163ac` |
| `build/program-catalog.json` | `523776d4bea47243b53d5a2564599d9de491aabc37ffff9c25200137957e5c27` |
| `build/kernel.elf` | `bc0372bcdbe57cccb6a903d8db7133a4363a187960004fe1fa813fa92619d13a` |
| `build/sources.tar` | `faa286850139bb8615549dd2b08eeb5a66fd360f05f9620df61d5a88a0f8ca00` |
| `build/check-stock-startup-headers.log` | `979646a9cc393cead699e941896619d74d9619a341a8e910bac83f6c8022475e` |
| `build/check-stock-startos-kmain-prereq.log` | `a15576f6950b9d3282a36195e3ede87015ef376c1b35a65c2243beca27abb657` |
| `build/check-stock-startos-visibility-trace.log` | `8e44713cff83fd601c85dea8cb37c39613482fabf5d1a5d06454273e528372e2` |
| `build/check-stock-startos-current.log` | `e3db082ebf5f8a782e5638056e2f260e061410bdfc928baad838cecb909f3ccd` |

These hashes identify local test outputs; they are not release artifact
checksums.

## Later 2026-12-27 source and startup recheck

The full program catalog was rerun from the current dirty worktree with
`--pci --probe-program-catalog`. The generated JSON remained byte-for-byte
identical to the complete catalog above (SHA-256
`523776d4bea47243b53d5a2564599d9de491aabc37ffff9c25200137957e5c27`), and the
guest passed the desktop startup markers and both normal-load checks. This is
compile inventory evidence only.

The direct pinned `StartOS.ZC` execution probe was advanced further. Its
temporary bootstrap setup now publishes the host `ZcDefineMirror` and FIFO
services before TaskBridge compiles, loads pinned `KeyDev.ZC`, and calls the
same `KeyDevInit` prerequisite used by KMain. It passed the former unresolved
`ZcDefineMirror`, `FifoU8New`, and `KeyDevAdd` boundaries, then faulted in
stock `CtrlsUpdate` during `MakeSystem` with a synchronous data abort at
`FAR=0`. The root task's control-list sentinel was valid at the earlier
preflight, so the exact task/list state at the later call is not yet
established. Full StartOS execution therefore remains unverified and failing;
the next step is to trace the `TaskDerivedValsUpdate` call and its task
argument.

For this recheck, `make esp` rebuilt the disposable PCI guest. The direct
probe command was:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-stock-startos-direct.log \
python3 scripts/check-compat.py --pci --probe-stock-startos
```

`python3 scripts/check-arm64-source.py` and `git diff --check` passed. The
guest `StrCopyBasicChecks` passed with `0x2a`, covering ordinary copy, empty
string, null source, and null destination. Its serial evidence log has SHA-256
`fc5a42201f4faef9cbeffa53675b14bc06a4d305bf351977e9d3730a602600ae`. The
source catalog JSON hash stayed the same. Current local evidence hashes are:

| Artifact | SHA-256 |
| --- | --- |
| `build/kernel.elf` | `cba3c4011ce95e5ab297b144ae67713672076b02776bc1a977b76777521f2056` |
| `build/check-stock-startos-direct.log` | `5219181db5bacf041bc095271dc136a7332d779368d9497fc969e5a2be1867d8` |
| `build/program-catalog.json` | `523776d4bea47243b53d5a2564599d9de491aabc37ffff9c25200137957e5c27` |

These are local test evidence hashes, not release artifact checksums. The run
used PCI QEMU, not UTM GUI or a Pi.

## Current source catalog and direct startup gate — 2026-12-27

The complete catalog was rerun after fixing the early `TaskBridge.ZC` mouse
declaration needed by `WinInside`:

```sh
FW_VARS_IN=build/edk2-vars.fd make check-program-catalog
```

The generated catalog contains all 340 entries: 258 compile in the tested
isolated contexts, 16 are explicitly documented architecture exclusions, and
66 fail the isolated-context compile. These are probe categories, not proof
that all 66 are compiler defects. The two normal-load probes for
`/Apps/ToTheFront/Load.ZC` and `/Apps/X-Caliber/Load.ZC` passed. The exact
catalog JSON and transcript hashes are listed below.

The direct stock startup probe now waits for five successful full compositor
frames rather than the first frame alone:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-stock-startos-five-frames-2026-12-27.log \
python3 scripts/check-compat.py --pci --quick --probe-stock-startos \
  --stock-startos-timeout 60
```

It completed five frames in 20.9 seconds. This proves the pinned `StartOS.ZC`
path reaches and repeats full desktop composition in disposable PCI QEMU. It
does not yet verify keyboard or mouse interaction in that direct-startup
session, long-running stability, UTM GUI behavior, or physical Pi behavior.
Earlier statements in this file that direct startup stops at a compile,
formatter, or first-frame boundary are historical and superseded by this
result. The separate desktop and application checks remain their own evidence.

The `make esp` rebuild and `python3 scripts/check-upstream.py` passed. The
source invariant checker initially failed because it required the compositor
text-update statements to be adjacent; the startup trace marker intentionally
sits between them. The invariant was corrected to verify ordering, then
`python3 scripts/check-arm64-source.py` passed. Python syntax checks passed
for `arm64_source.py`, `build-source-bundle.py`, and `check-compat.py`.

| Artifact | SHA-256 |
| --- | --- |
| Catalog JSON `build/program-catalog.json` | `e7709e2b191c78d20fe1ed4c7461ad9f6b2c0175d579995f535eb01d74f24ac4` |
| Catalog transcript `build/check-program-catalog-pci.log` | `17207f76e68ac1731657483430f07e58899be0bb58617be452255a250fce88fc` |
| Catalog kernel `build/kernel.elf` | `db5d6a7db62912dc26d1d0b0a7c9142700be3cc25d88cb09473f67d023bd8a84` |
| Catalog source archive `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |
| Five-frame startup transcript `build/check-stock-startos-five-frames-2026-12-27.log` | Recorded after the five-frame run; see current fingerprint table below. |

These are local development evidence artifacts, not Preview 3 release
checksums. They were produced with PCI QEMU and do not establish UTM GUI or
physical Pi acceptance.


## Current worktree recheck — 2026-12-27

The ARM64 checkout remains the dirty `recovered-worktree-snapshot` based on
`0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`; pinned ZealOS is
`eee210f4379ba3d00b47507f336a158eefb2c993`, and pinned Aiwnios is
`e155e87a4a4ddae4cd7f25685d9db8869fd45a40`.

`FW_VARS_IN=build/edk2-vars.fd make check-program-catalog` completed again.
The generated inventory has 340 entries: 258 compiled in the tested contexts,
16 explicitly classified architecture exclusions, and 66 isolated-context
blockers. The two established normal-load probes, ToTheFront and X-Caliber,
passed. This remains a compile inventory, not runtime acceptance. Evidence:
`build/program-catalog.json` SHA-256
`523776d4bea47243b53d5a2564599d9de491aabc37ffff9c25200137957e5c27` and
`build/check-program-catalog-pci.log` SHA-256
`498154b1e68dce804a0551de5a6cce27b4d396e12e3daad8f632664185b1de42`.

The direct pinned `StartOS.ZC` QEMU probe still fails and must not be called
startup acceptance. The probe now supplies the KMain define-list prerequisite,
loads the pinned declaration and string/date units needed before StartOS, and
refreshes the `throw` binding at the nested `KernelC.HH` boundary. It advances
through `MakeSystem` and the loaded system modules, then reports an uncaught
stock `StrPrint` exception during the later wallpaper/startup phase. The next
startup investigation should identify the exact formatter call and exception
condition instead of treating the old `TextBorder` compile error as current.
Evidence log SHA-256: `e6d04b4cf9c9e3711cfc772ec9d0c62c9773579bc3e90f098231b36add7c060c`.

The embedded DolDoc link-string regression includes top-level `$TR` and `$ID`
records and passes `DolDocQuotedLinkStringChecks` with `0x2a` in disposable
PCI QEMU. Its log SHA-256 is `90d100a7ddf7a3974c4cb68b664e99f6e90ae919dae0d0c36a891684ea0563d6`. The production
lexer now skips top-level DolDoc source records while preserving `$$` as the
class-layout token, and handles quoted arguments inside `$LK` records embedded
in a quoted string. `python3 scripts/check-upstream.py` passes after the
`lex.c` section of `third_party/aiwnios/PORT.patch` was regenerated from the
pinned Aiwnios source; the pinned originals and documented patch hashes verify.
`python3 scripts/check-arm64-source.py` and `git diff --check` also pass.

`make esp` succeeds. It emits five existing C warnings in `runtime.c` about
const/sign/pointer mismatches. Current build fingerprints:

| Artifact | SHA-256 |
| --- | --- |
| `build/kernel.elf` | `72fcc92c44dfed733308adfd51839c715e034b8b55f158c224e566727e0100c9` |
| `build/sources.tar` | `e8b445a8c361110defeb9b6482bff1039a1a37f4b5a5c90f7860997ff274dd01` |

These local checks do not establish the full regression suite, fresh release
images, UTM GUI acceptance, or physical Pi acceptance.

## Compiler hash and checkpoint recheck — 2026-12-27

The Aiwnios native hash lookup now treats a null query/table as a miss and
skips anonymous entries whose `str` field is null. The native ASan/UBSan
regression `make check-aiwn-hash-remove` passes for both `HashFind` and
`HashSingleTableFind`; `python3 scripts/check-upstream.py` validates the
documented Aiwnios patch, and `python3 scripts/check-arm64-source.py` passes.

The guest startup-header regression was rerun after that change and does not
currently pass. It proceeds beyond the earlier null-string lookup fault, then
reports `allocator block chain invalid during compiler checkpoint` while
loading the header fixture; the requested guest assertions do not execute.
A minimal fixture containing the pinned `KernelA.HH`, `CompilerA.HH`, and
`KernelB.HH` sequence also reproduces the checkpoint failure when it reaches
the following function declaration. The allocator corruption source is not
yet identified. Temporary tracing was removed from the working source after
the investigation.

`make esp` succeeds with the existing six `runtime.c` warnings. The complete
340-entry catalog was rerun after the hash patch: 258 compile in the tested
contexts, 16 are documented architecture exclusions, and 66 fail the isolated
probe. ToTheFront and X-Caliber normal-load probes passed. The focused startup
header check is separate and remains failed as described above. The full
regression suite and release image builds are still outstanding.

| Artifact | SHA-256 |
| --- | --- |
| Current `build/kernel.elf` | `39d3200e1c28341cad307fbe9cc38d9ded1249c5367392d0e08ebee3a8c70c79` |
| Current `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |
| Last completed catalog JSON | `e7709e2b191c78d20fe1ed4c7461ad9f6b2c0175d579995f535eb01d74f24ac4` |
| Current catalog transcript | `47c01ff36c163e31d95fadd6fc80bb1a01d203b7cdf70e3b8a95df5f2382d091` |

## Direct startup clock follow-up — 2026-12-27

The direct pinned `StartOS.ZC` probe advanced past the prior
`StrPrint`/`Pow10I64` fault. ARM64 now emulates the stock CMOS data/index
ports from Limine's boot timestamp plus the generic counter, including
`TimeSet` writes. A guest regression checked `Now()`/`Date2Struct`, wrote
2024-02-29 12:34:30 using stock `TimeSet`, and read it back successfully in
both stock binary and BCD CMOS modes.
Pinned `StrA.ZC` was not compiled by this direct probe because it contains an
unconditional x86 assembly block; the probe binds the portable stock
`StrOcc` behavior instead.

The direct probe now loads the pinned DocCompiler adapter after `MakeDoc`, as
the existing ARM64 source reader requires. This lets it parse the inline
`$IB` sprite records and gets past wallpaper initialization. It next stops on
an unresolved indirect call from `DrawStdMouse+0x538`; the current fault trace
does not resolve that target to a hash symbol. Full direct startup is still
unverified. The source sweep still has 340 catalogued entries with the
previously reported 258/16/66 split; it was not rerun for this clock change.

Evidence hashes:

| Artifact | SHA-256 |
| --- | --- |
| `build/check-stock-startos-current25.log` | `5fa2ef1729cca0d8118844bfbf143a1f15d69ec0796c4531b6f60135ce95dff2` |
| `build/kernel.elf` | `2a335d8c7e834a70e3d5a727946ea5acfc28725478fb939dbdceccd98ec2de9e` |
| `build/sources.tar` | `e8b445a8c361110defeb9b6482bff1039a1a37f4b5a5c90f7860997ff274dd01` |
| `build/check-startos-boot-context.log` | `366b9dab33eb58c043741ac66d8f245fe3e054ccf517e6949573efa4e24fb1ef` |

## Focused source-context recheck — 2026-12-27

After the baseline above, the following focused checks were run against the
current source and rebuilt guest:

- `make check-doldoc-lexer` passed. It booted the desktop, compiled the
  embedded quoted-link fixture, and `DolDocQuotedLinkStringChecks` returned
  `0x2a`. The saved log is `build/check-doldoc-quoted-string.log`, SHA-256
  `bbb755485da4ee56927f89543ede46d93eea29f46905db87c2a1ed55d4852f0c`.
- `make check-stock-startos-context` passed its source-context check:
  `/StartOS.ZC` compiled in the already booted ZealC namespace. The target
  also observed desktop startup and the source volume. Its saved log is
  `build/check-startos-boot-context.log`, SHA-256
  `a99754df16fed74bfd0d2ed477a4e076969194c2c92ddf08bbd52e85df54cc79`.
- `make esp` completed with the five existing `runtime.c` compiler warnings.
  The rebuilt `build/kernel.elf` SHA-256 is
  `26190c5bbe4f5cc6af38b8f76c17ecb76fddaa859c501a734efa5e88ff5f8194`;
  `build/sources.tar` remains
  `e8b445a8c361110defeb9b6482bff1039a1a37f4b5a5c90f7860997ff274dd01`.

The latest direct startup probe passes the binary and BCD `KDate.ZC` clock
regressions, installs the normal DolDoc source reader after `MakeDoc`, and
advances past wallpaper and mouse source compilation. It then stops with an
unresolved indirect call from `DrawStdMouse+0x538`; the fault trace does not
identify the target symbol. `make check-stock-startos-context` passed in the
booted desktop and compiled `/StartOS.ZC`. The `StrPrint` and missing
`Sprite3`-argument results described earlier are historical and superseded.
Full direct startup remains an open verification item; transcript SHA-256 is
`5fa2ef1729cca0d8118844bfbf143a1f15d69ec0796c4531b6f60135ce95dff2`.

## Direct-startup follow-up — 2026-12-27

The narrow pinned `Dir` routine is now bundled separately from
`DiskDirB.ZC`, and direct `StartOS.ZC` reaches past `HomeSys.ZC`'s `Dir()`
call. Early `TaskBridge` bindings also resolve the startup-context
`KbdMessagesQueue` and `TaskMessage` calls. The latest direct run then stayed
active in the desktop/task path rather than returning to the serial shell; it
was interrupted before its 180-second harness timeout. Treat this as progress
through those source callsites, not a verified full-startup pass.

`make esp`, `python3 scripts/check-arm64-source.py`,
`python3 scripts/check-upstream.py`, and `git diff --check` passed. Latest
transcript SHA-256:
`7f815435cbce42bc6acdfa01402bae52d332cd47c41e654a90d02d4e1330c714`.
Latest local build hashes are `build/kernel.elf`
`c07c614c9cc55a501d8e344037e82cc65daa6e2a44ec734e3c7b376d61ce5999` and
`build/sources.tar`
`a82643b5eeff52f75b08a46e2df05a0a50b1d1b3f8918fd0381e16c4764ff5ea`.

## Startup-header reset regression — 2026-12-27

The previously failing `make check-stock-startup-headers` gate is now passing.
The failure was a stale native `guest_cpu_structs` pointer and cached CCPU
size surviving `zreset` while the data/code allocator arenas were rebuilt.
KernelB then reused that address for a 14-byte allocation but treated it as a
128-entry array of 256-byte CCPU records, overwriting the next allocator
header. `zc_init` now clears both cached fields before arena reinitialization.

The existing startup-header test runs with `--probe-source-reset`, reloads
KernelA, CompilerA, KernelB, KernelC, and CompilerB, and executes
`StockStartupHeaderOrderChecks`, which returns `0x2a`. This verifies the
reset/header sequence and its included hash, string, task/CPU, and interrupt
compatibility assertions. It does not establish a complete direct StartOS
boot.

Verification completed:

- `make check-stock-startup-headers` — passed.
- `python3 scripts/check-upstream.py` — passed.
- `python3 scripts/check-arm64-source.py` — passed.
- `make check-aiwn-hash-remove` — passed under AddressSanitizer and
  UndefinedBehaviorSanitizer.
- `git diff --check` — passed.
- `make esp` — passed as part of the startup-header target.

Artifact hashes from this verification:

| Artifact | SHA-256 |
| --- | --- |
| `build/check-stock-startup-headers.log` | `bb80e2e17942f9bf25f0ae0a591a760db15bd4850f57f0fbe1a0e98470f7791f` |
| `build/kernel.elf` | `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c` |
| `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |

The complete regression suite and fresh release image builds remain
outstanding; the catalog classification and the direct StartOS limitation
above are unchanged.

## 340-entry source catalog rerun — 2026-12-27

After the CCPU mirror reset fix, the complete source catalog was rerun with:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-program-catalog-current.log \
python3 scripts/check-compat.py --pci --probe-program-catalog
```

All 340 entries were accounted for: 258 compile in their tested contexts, 16
are documented architecture exclusions, and 66 fail the isolated-context
compile probe. ToTheFront and X-Caliber normal-load probes passed. The catalog
JSON is byte-identical to the earlier completed run. The 66 failures remain
context-dependent or otherwise needing individual classification; this
inventory does not establish 66 compiler defects or runtime failures.

`python3 scripts/check-upstream.py`,
`python3 scripts/check-arm64-source.py`, `make check-aiwn-hash-remove`, and
`git diff --check` passed. The catalog run rebuilt the local kernel and source
archive. These are development artifacts from disposable PCI QEMU, not UTM or
physical Pi acceptance results.

| Artifact | SHA-256 |
| --- | --- |
| `build/program-catalog.json` | `e7709e2b191c78d20fe1ed4c7461ad9f6b2c0175d579995f535eb01d74f24ac4` |
| `build/check-program-catalog-current.log` | `306cc60665ef33a3fa15080b3c01229d8fbd8605f69b6765a215a92f38143848` |
| `build/check-stock-startup-headers.log` | `bb80e2e17942f9bf25f0ae0a591a760db15bd4850f57f0fbe1a0e98470f7791f` |
| `build/kernel.elf` | `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c` |
| `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |

These hashes identify local evidence and are not release checksums.

## Stock module-context gate follow-up — 2026-12-27

`make check-stock-module-context` passed its storage (`Mount.ZC`), device-info
(`DevInfo.ZC`), graphics (`GrSpritePlot.ZC`, `SpriteCode.ZC`,
`SpriteSideBar.ZC`), and DolDoc (`DocCodeTools.ZC`, `MakeDoc.ZC`) source
contexts. The x86 backend context compiled `BackA.ZC` and `BackC.ZC` but
reported `BackB.ZC` blocked. Its final StartOS-context source compile timed
out at the checker's 60-second per-source limit while loading the pinned
KernelA/CompilerA/KernelB context.

The source-context checker now allows up to 300 seconds for a requested module
compile. Rerunning `make check-stock-startos-context` then completed with
`SOURCE COMPILES /StartOS.ZC`. Its disposable QEMU desktop startup took 88.2
seconds; this verifies source compilation in the booted namespace, not direct
execution of the full `StartOS.ZC` path. The direct execution limitations
described in earlier entries remain unverified and are not superseded.

`python3 -m py_compile scripts/check-compat.py` and `git diff --check` passed.
The updated StartOS context transcript SHA-256 is
`14a299be394a78e57a6c2d6d0f6aedaf0bfc1a6028be7a28c35a9df175d553a0`; its
targeted source-context JSON SHA-256 is
`1e63266c68159d817da83fc1c686b8c5d02d3ddbcacc61e358fe8bfa1f1e4886`.
The complete combined module-context target was rerun after increasing the
timeout and exited successfully. The StartOS source-context check completed.
The x86 backend context remains 2/3: `BackB.ZC` stops at missing `ICFConvert`,
which is supplied by `BackFA.ZC`; that module requires an x86 assembly-template
external not implemented by the ARM64 guest. This is an intentionally
unavailable stock x86 compiler backend component, while the active ARM64
compiler uses Aiwnios's AArch64 backend. The module-context target's selected
compiler, source execution, exception, task, graphics, and window regressions
passed; it is not the full regression suite.

Final context report hashes from the combined rerun:

| Artifact | SHA-256 |
| --- | --- |
| `build/source-context-catalog-modules-targeted.json` | `5c39e4215d2e4d1efa448587faf9d8b281fb04539afbb6f5bdbd223417b85e51` |
| `build/source-context-catalog-targeted.json` | `86a1d77b128d76cc49ba5c670a508003f4880368411136dc51e7269fce4bea5f` |
| `build/check-startos-boot-context.log` | `0067be99c023e158f0faf93a2b2c8842c546b08c866577a78675b7c4a032e140` |

## Latest direct StartOS execution recheck — 2026-12-27

Later `DrawStdMouse+0x538` and interrupted-loop observations above are
superseded by a current-kernel direct execution probe. The pinned
`/StartOS.ZC` source completed five consecutive compositor frames in PCI QEMU:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-stock-startos-current-final.log \
python3 scripts/check-compat.py --pci --quick --probe-stock-startos \
  --stock-startos-timeout 120
```

Exit status was 0; the target reported five full desktop frames after 113.7
seconds. This verifies repeated source-driven desktop composition, but not
input interaction in this direct session or long-running stability. The host
was under extreme load, so repeat at normal load for timing confidence. Exact
log SHA-256: `e6ef5fa852113b22290d36ba98ac9b7653933083b995ba35c65f953223f3eff2`.
The tested build fingerprints are `build/kernel.elf`
`a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c` and
`build/sources.tar`
`f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50`.
# Host-side Pi platform and RedSea transaction rerun — 2026-12-27

The current dirty worktree passed the host-side platform and journal test
targets:

```sh
make check-pi4-platform check-redsea-growth-transaction
```

`check-pi4-platform` passed its FDT/PCIe, DMA, xHCI, FAT32-read, USB keyboard,
USB mouse/bus, framebuffer, HDMI-audio policy, partition/block-device, and
SDHCI helper/card-I/O checks. `check-redsea-growth-transaction` passed the
root (113), nested (116), UTM-relative (113), and Pi-private-journal (113)
relocation failure-point suites, including torn writes, interrupted commits,
and rejection of cross-links and cycles. The shared-journal suite also passed
its 3,481 interruption points and torn-write cases while checking that journal
borrowing preserves the EFI commit.

These are host-side tests of platform helpers and journal transactions. They
do not prove a physical Pi boot, guest-side directory growth, or power-loss
recovery on either UTM or Pi hardware. The Pi filesystem checklist remains
partial pending those runtime checks.

## Fresh 1 GiB Pi image build — 2026-12-27

Built a fresh 1 GiB raw image from the current staged Pi desktop/recovery
payload and the local PFTF v1.53 boot-volume files:

```sh
make PI_FIRMWARE_ROOT=build/pftf-rpi4-v1.53 \
  PI_IMAGE=/tmp/zealos-pi4b-preview3-current.img \
  PI_IMAGE_SIZE_MIB=1024 pi-image
python3 scripts/check-pi-desktop-image.py build/pi-desktop-esp
```

The image builder reported the FAT32 boot partition at LBA 2048, the 0xDA
ZealOS data partition at LBA 1050624, and the full-size RedSea volume plus
both source banks. It explicitly reported that it opened no physical disk.
The staged payload checker passed native/recovery ELF identity, load bounds
and relocations, the two-entry boot chain, and all 1100 source modules. Image
SHA-256: `3d0a98bf95235ff5b9a5ef725c388f4a21ad3f9238a0a9fd08402b51504fc6db`.
The image was copied to `build/zealos-pi4b-preview3-current.img` for local
access; its hash matches the `/tmp` build output.

A separate trial with QEMU's `raspi4b` machine used a disposable copy of the
earlier `build/zealos-pi4b-pi-growth-candidate.img`, not this fresh image. It
produced no serial output within 90 seconds, so the attempt is inconclusive
and is not counted as a boot failure or acceptance pass. Physical Pi boot and
storage acceptance for this new candidate remain untested.


## Completed catalog rerun

The resumed `FW_VARS_IN=build/edk2-vars.fd make check-program-catalog` run
wrote its complete JSON inventory on December 27 at 22:01 local time. The
inventory identifies pinned ZealOS revision
`eee210f4379ba3d00b47507f336a158eefb2c993` and contains 340 unique paths.
Of those, 254 passed a compile probe and four Telnet sources were covered
through the including program. The other entries comprise 16 architecture
exclusions and 66 blocked compile probes. All entries have a recorded outcome.
ToTheFront and X-Caliber both passed the separate normal-load probes.

| Artifact | SHA-256 |
| --- | --- |
| `build/program-catalog.json` | `e7709e2b191c78d20fe1ed4c7461ad9f6b2c0175d579995f535eb01d74f24ac4` |
| `build/check-program-catalog-pci.log` | `2cb54f9d2680b18dc55d6ca9a11f5b9dc8871c3591fc00f5786102abe862e2ee` |

The earlier total of 258 successful entries counted the four include-context
records as compiled. Compile and normal-load probes cover the measured source
paths. Application interaction and sustained operation require separate checks.
