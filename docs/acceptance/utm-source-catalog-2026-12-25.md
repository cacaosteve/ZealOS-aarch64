# UTM source-catalog baseline — 2026-12-25

## Scope and result

Ran the full 340-entry upstream program catalog in a disposable PCI QEMU guest
using the current development tree. This checks isolated compilation; it does
not assert runtime behavior for every compiled source. Two additional normal
load checks passed for `/Apps/ToTheFront/Load.ZC` and
`/Apps/X-Caliber/Load.ZC`.

| Result | Entries | Meaning |
| --- | ---: | --- |
| Compiled | 253 | The catalog probe compiled the entry in its isolated task. |
| Skipped | 6 | Explicit x86-only or compiler-private source exclusions. |
| Blocked | 81 | Source did not compile in the ARM64 catalog context; details are in the JSON. |
| Total | 340 | Complete catalog inventory. |

The six skips are `/Home/SSE.ZC`, the E1000/PCNet/RTL8139 drivers,
`/Home/Net/Tests/PCNetTest.ZC`, and `/Home/Net/Utilities/JSON/JSON.ZC`.
The first five depend on x86 SSE or legacy PCI NICs absent from the ARM64
target; JSON depends on the compiler-private `LexExcept` interface.

The blocked results are not one defect. They include the self-hosted x86
compiler and assembly sources, unsupported compiler-private APIs and symbols,
some parser/type/layout cases, platform externs not bound by isolated probes,
and missing source dependencies. Several source entries
include parent modules, so their reported failure can originate in an included
dependency. In particular, isolated `StartOS.ZC` and `System/MakeSystem.ZC`
fail in this catalog context; that is not by itself a runtime test of the
staged production startup.

For the 84 non-excluded blocked entries, a path-oriented first-pass triage is:

| Triage bucket | Entries | Interpretation |
| --- | ---: | --- |
| Self-hosted compiler internals/private ABI | 31 | `/Compiler` sources target the stock self-hosted x86 compiler, including private token, IR and assembler facilities. |
| Platform boot/storage implementation | 12 | `/System/Boot` and `/System/BlkDev` sources need stock boot, partition or x86 device paths. |
| Installer/distribution context | 11 | `/Misc/Auto`, `DoDistro`, `OSInstall` and test-suite files depend on installer/distribution startup state. |
| Missing dependencies/startup context | 22 | System modules whose isolated entries lack normal preceding definitions or loaded modules; this includes the HolyGL-dependent `TestF32` fixture, `Merge`'s `Diff` dependency, and `ConversionScript`'s `Find` dependency. |
| Explicit x86 assembly | 5 | Five scalar/vector math modules contain stock x86 assembly paths. `MakeGr`, `GrTextBase` and `GrAsm` now resolve to ARM64 implementations. |
| Other compiler/dependency diagnostics | 0 | The prior `SpriteSideBar` backend abort is fixed; `ConversionScript` is now confirmed as a dependency-context failure. |
| **Total** | **81** | Triage by path and reported diagnostic, not a proof that every entry's root cause is fully diagnosed. |

The six excluded entries are not included in this breakdown. This grouping
keeps platform exclusions and self-hosted compiler internals visible without
counting them as ordinary application compatibility failures. The
`missing dependencies/startup context` and `other` labels are intentionally
provisional: a failed isolated compile is weaker evidence than a staged module
load or application run.

The `Merge` classification now has a direct context check: the fixture
[`StockMergeCompile.ZC`](../../tests/compat/StockMergeCompile.ZC) loads pinned
`Diff.ZC` before pinned `Merge.ZC`, matching their shared `DF_ABORT_*`
definitions. It compiled and returned `0x2a` in UTM QEMU. This removes that
failure from the list of demonstrated compiler incompatibilities, while the
isolated catalog entry remains blocked because it omits `Diff`.

On 2026-12-26, `make check-stock-module-context` passed its dependency-aware
Merge, ConversionScript, and SpriteSideBar fixtures. `make check-fifo-runtime`
also passed its `FifoBridge.ZC` runtime checks and loaded the full
`StockGodCompile.ZC` context successfully.
That context includes `KernelC.HH`, graphics and sound declarations, and the
God module dependencies. It compiles `GodDoodle.ZC`, `GodSong.ZC`, and
`HolySpirit.ZC`, which appear as blocked when probed without those declarations
and dependencies. This is additional evidence that these catalog outcomes are
load-context limitations, not demonstrated failures of those application
modules under their normal compile context. The gate is compile coverage for
the God module, not an interactive runtime test of God.

Two more source-level follow-ups separate load-order failures from a shared
backend defect. [`StockConversionScriptCompile.ZC`](../../tests/compat/StockConversionScriptCompile.ZC)
loads `Find.ZC` before `ConversionScript.ZC`; the pinned module compiled and
the fixture returned `0x2a`. [`StockSpriteSideBarCompile.ZC`](../../tests/compat/StockSpriteSideBarCompile.ZC)
loads the normal `Gr.HH` context before `SpriteSideBar.ZC`; that reproduced an
ARM backend abort on `IC_ADDR_OF` wrapping an integer constant (the stock
`Bt(&flags, &SPf_SEL)` form). The backend now lowers this stock bit-index idiom
as the immediate index. After a forced kernel rebuild, the full fixture
compiled and returned `0x2a` in UTM QEMU. The fresh full catalog now compiles
`SpriteSideBar.ZC`; `ConversionScript.ZC` and `Merge.ZC` remain blocked only in
the isolated catalog context, while their dependency-aware fixtures pass.

One targeted follow-up illustrates the context boundary: compiling only
`/System/DolDoc/DocRecalc.ZC` through the catalog probe reproduces the line 331
operator diagnostic. The staged `make check-compat` guest separately loads
that same pinned module successfully with its normal definitions/dependency
context. Treat this catalog entry as an isolated-context failure, not evidence
that the shared parser cannot compile the module. The full catalog remains a
useful dependency and compiler diagnostic inventory, not a substitute for
stock startup-order tests.

The 2026-12-26 `make check-stock-module-context` run now includes this staged
module path and completed with exit status 0. `build/check-module-probe.log`
records `/System/DolDoc/DocRecalc.ZC` loading after `DocRecalcLib` and the
other DolDoc prerequisites. This is module-load evidence, not complete
interactive DolDoc behavioral parity.

## Reproduction

From the repository root, with QEMU and the ARM64 EFI firmware installed:

```sh
FW_VARS_IN=/opt/homebrew/share/qemu/edk2-aarch64-vars.fd \
make check-program-catalog
```

The full current run completed successfully as a probe process. The catalog
JSON stores every entry's outcome and diagnostic. The follow-up core gates
`make check-compat` and `make check-compat-pci` also passed; both first ran
`check-upstream`, and the PCI gate reran the ARM64 source overlay verifier.

The complete 340-entry probe was rerun against the current worktree with:

```sh
FW_VARS_IN=build/edk2-vars.fd \
make check-program-catalog
```

The initial run finished with 248 compiled entries, 6 intentional exclusions,
and 86 blocked entries. The QEMU probe completed successfully; its `BLOCKED`
outcomes are source-compatibility results, not a failure of the probe process.

### Earlier source-bundle run after keyboard and text-base adaptations

The source bundle now stages the portable `KeyboardBridge.ZC` before menu
sources, matching the relevant pre-`StartOS` kernel order, and adapts the stock
`GrTextBase.ZC` include to the ARM64 text-cell implementations in
`TaskBridge.ZC`. The full catalog was rerun afterward. It reports 250 compiled,
6 explicit exclusions, and 84 blocked out of 340. `GrTextBase.ZC` is now
compiled in the catalog. `/System/MakeSystem.ZC` is still blocked in the
isolated catalog context at an unbound `winmgr`; a separate staged probe with
keyboard dependencies gets past `GrTextBase` and reaches the next x86 assembly
boundary in `/System/Gr/GrAsm.ZC`. This does not prove full stock startup.

Current catalog JSON is
[`utm-source-catalog-2026-12-25.json`](utm-source-catalog-2026-12-25.json).
Its SHA-256 is `5b921382e4427bf687545b5f91e028bc4a23dc8ec216ee04463c9d8b71b7e5b6`;
the source archive used by the run is
`c8df821161c89af94fdc2757132c0130e384f453e6546602708e265a0b4fe8b6`.

After implementing the stock FIFO runtime bindings, the full catalog was run
again with the same command. It retained the 248 compiled / 6 excluded / 86
blocked outcome, so the FIFO work did not change this isolated source-catalog
baseline. The dedicated `make check-fifo-runtime` gate passed ring-buffer
empty/full, wraparound, peek/remove, flush, and interrupt-mask tests; the
`StockGodCompile.ZC` dependency fixture also compiled. This fixture is compile
coverage only, not a full God application runtime test. That historical full rerun log is
[`utm-source-catalog-fifo-regression-2026-12-25.log`](utm-source-catalog-fifo-regression-2026-12-25.log)
and predates the backend address-of fix.

After the `IC_ADDR_OF` bit-index fix, the complete command above ran again and
finished with 249 compiled, 6 skipped, and 85 blocked entries. After the
numeric `_intern` parser fix, the full catalog was rerun once more with the
same outcome counts. The source catalog's `/StartOS.ZC` diagnostic now reaches
`sys_task` external-data binding after successfully parsing the stock numeric
intrinsic declarations; its earlier `_intern` parser rejection is resolved.
The exact latest diagnostics and artifact fingerprints are recorded below.

The full command was rerun again after the HomeSys startup translation began
printing `sys_os_version_nice` into the primary terminal with the same
date/time format as pinned `Kernel/KMain.ZC`. It completed successfully with
249 compiled, six intentional exclusions, and 85 other blocked entries. The
focused `make check-user-startup` regression passed assertions for the banner
and its build date/time separator.

After the guarded `GrAsm.ZC` adaptation, the catalog was rerun again with
`FW_VARS_IN=build/edk2-vars.fd make check-program-catalog`. It finished with
251 compiled, six explicit exclusions, and 83 other blocked entries. The
catalog now compiles both `GrTextBase.ZC` and `GrAsm.ZC`. The staged
`MakeSystem.ZC` probe proceeds past these modules and now stops at
`/System/Gr/SpriteCode.ZC:253` because `LexFirstRemove` is not loaded into the
ARM64 compiler context. The pinned implementation exists in `Compiler/Lex.ZC`,
but the ARM64 bootstrap bridge records that compiler module as later work.
This is a shared compiler dependency gap, not a SpriteCode-only incompatibility.

Latest artifacts from that run:

- `build/sources.tar` SHA-256: `3f9a2b99bde13e13559dddcddb6e3678cde7f1c3518920b7e86d9f4e08b6284e`.
- `build/kernel.elf` SHA-256: `652dcaf9bff9fd3d2ada6825261d7ba611d8eba352e53ae2f3019f345a9069b2`.
- `build/program-catalog.json` SHA-256: `6b28b216a0339e796a250c038c144e92057a82fc609e24ffedcfcd54c944c64c`.

### Latest rerun after stock lexer and system-context fixes

The complete catalog was rerun with
`FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-program-catalog`.
The probe process passed and reported 253 compiled, six explicit exclusions,
and 81 blocked entries out of 340. Two entries moved from blocked to compiled:
`/System/BlkDev/MakeZBlkDev.ZC` after binding the stock `dev` global, and
`/System/Gr/MakeGr.ZC` after adding the stock `LexCharGet`/putback behavior
used by `SpriteCode.ZC`. This remains isolated compile evidence.

The dedicated staged `/System/MakeSystem.ZC` probe now gets beyond
`SpriteCode.ZC`, after loading keyboard, version, and bootstrap define context.
It currently stops while compiling `GodDoodle.ZC` with `Unknown symbol
'Holy'`; this is a separate staged compiler/document-link parsing boundary.
The full catalog's isolated `MakeSystem` diagnostic still comes from its
different startup context, so neither probe demonstrates full `StartOS`
compatibility.

Latest catalog artifacts:

- `build/sources.tar` SHA-256: `31ece375e312ee52d6499397ea2d06dcfbd87154820bac98023d72830d193793`.
- `build/kernel.elf` SHA-256: `652dcaf9bff9fd3d2ada6825261d7ba611d8eba352e53ae2f3019f345a9069b2`.
- Catalog JSON SHA-256: `4dfb0b7f6ffba53f49d26692316cea5499c7259e5904b834a1d47bb932f4e754`.

## Input and artifact fingerprints

- ARM64 Git base: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0` (working tree had
  uncommitted recovered changes; this is not a clean revision identifier).
- Pinned upstream ZealOS: `eee210f4379ba3d00b47507f336a158eefb2c993`.
- Latest catalog-run `build/sources.tar` SHA-256: `3f9a2b99bde13e13559dddcddb6e3678cde7f1c3518920b7e86d9f4e08b6284e`.
- Catalog-run `build/kernel.elf` SHA-256: `652dcaf9bff9fd3d2ada6825261d7ba611d8eba352e53ae2f3019f345a9069b2`.
- Catalog-run `build/program-catalog.json` SHA-256: `6b28b216a0339e796a250c038c144e92057a82fc609e24ffedcfcd54c944c64c`.

The per-entry outcome and diagnostic file is
[utm-source-catalog-2026-12-25.json](utm-source-catalog-2026-12-25.json).

## Compatibility implications

This baseline confirms broad source coverage but also a substantial compiler
and dependency boundary. It does not support a claim of full ZealOS source
compatibility or full stock startup. The next high-value audit is the startup
and application dependency path: identify which blocked entries represent
missing shared facilities versus deliberately x86-only/compiler-self-hosting
sources, then extend runtime acceptance for the shared facilities. The pinned
`Kernel/Sched.ZC` describes cooperative round-robin queues per core, and
`Kernel/MultiProc.ZC` contains AP startup and per-core executive/job routing.
The ARM64 native task bridge is CPU-0-only (`mp_count=1`), so SMP is a verified
stock compatibility gap. Current single-CPU tests do not close it.
