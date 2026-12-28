# UTM staged `MakeSystem` source context — 2026-12-25

## Purpose

Trace the startup context needed to compile the pinned stock
`/System/MakeSystem.ZC` after the full source catalog marks the isolated entry
blocked. This is compile-only evidence; it does not claim that ARM64 executes
the full stock `StartOS` path.

## Probe

Command:

```sh
FW_VARS_IN=build/edk2-vars.fd \
python3 scripts/check-compat.py --pci --quick \
  --probe-module /System/MakeSystem.ZC
```

The staged probe loads the pinned kernel headers and math definitions, the
ARM64 keyboard bridge, version globals, initialized keyboard device state,
bootstrap shared define lists, and the keyword constants needed by the
DocCodeTools path. It compiles through `SpriteCode.ZC`, passing the former
`LexFirstRemove` failure. The bridge now provides `LexCharGet`, its one-character
putback behavior, and the stock `Lex` rewind path used by SpriteCode. The full
340-entry catalog consequently moved `/System/Gr/MakeGr.ZC` from blocked to
compiled.

Pinned `StartOS.ZC` loads `CompilerA.HH` between `KernelA.HH` and
`KernelB.HH`. An earlier attempt to reproduce that order in the running
bootstrap shell reported that the host's `KernelB.HH` task/heap ABI guard
rejected the header. Inspection showed the shell had already loaded
`KernelB.HH`, so this was not a valid stock-order reproduction. The staged
probe retained its known-good KernelA/KernelB setup and seeded its required
keyword values; it did not establish that stock order fails.

The initial staged probe stopped in `/System/God/GodDoodle.ZC` with
`Unknown symbol 'Holy'`, while `StockGodCompile.ZC` passed with the normal
include path. Follow-up identified a missing probe prerequisite: `zreset`
clears the bootstrap `DolDoc/DocCompiler.ZC` adapter, and the staged prefix
had not loaded it after `DolDoc/MakeDoc`. Normal interactive startup loads this
adapter. This was a probe-context false negative, not a confirmed
`GodDoodle.ZC` compatibility failure. See the verified rerun below. The full
catalog's isolated-context diagnostics remain a separate result.

## Reset compiler stock-header-order check — 2026-12-26

To check the actual pinned startup order without prior shell header state,
`make check-stock-startup-headers` now runs a source fixture after resetting
the native compiler. The fixture includes, in order, `KernelA.HH`,
`CompilerA.HH`, `KernelB.HH`, `KernelC.HH`, and `CompilerB.HH`, matching
`StartOS.ZC`, then calls `StockStartupHeaderOrderChecks`.

```sh
FW_VARS_IN=build/edk2-vars.fd make check-stock-startup-headers
```

The check passed in disposable PCI QEMU: all five headers compiled and the
fixture returned `0x2a`. The first-run transcript SHA-256 was
`9ba6a595677de857b069037ec3d44c79a4d5534e3807d449a5fd00c291d0a2d8`; the
current-tree rerun transcript SHA-256 is
`156a9ba40ceab7656b918b926582ff2fbf17f182364abb5acfcdd920dcd224ca`.
This supersedes the earlier invalid header-order claim above. It is a targeted
compiler/header fixture, not a cold boot, full `StartOS`, or full
`MakeSystem` runtime test. The later staged `MakeSystem` failures documented
below remain open and separate.

## Scope and next dependency

The keyboard and bootstrap-definition setup mirrors normal startup sufficiently
to reach this deeper source boundary. The staged probe is useful for finding
shared compiler/runtime dependencies, but it is not equivalent to a full
stock startup test. The latest 340-entry counts and per-entry diagnostics are
in [`utm-source-catalog-2026-12-26.md`](utm-source-catalog-2026-12-26.md) and
[`utm-source-catalog-2026-12-26.json`](utm-source-catalog-2026-12-26.json).

## Current-context reproduction — 2026-12-26

The staged probe was rerun on the current dirty worktree with:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-makesystem-context-current.log \
python3 scripts/check-compat.py --pci --quick --probe-module /System/MakeSystem.ZC
```

It again compiled through the preceding startup modules, then stopped at
`System/God/GodDoodle.ZC:132:29` with `Unknown symbol 'Holy'`. The same pinned
God source set compiled in the separate `StockGodCompile.ZC` probe, which was
also rerun and passed. This isolates the remaining failure to the staged
`MakeSystem` compile context but does not yet identify which context state
causes it, so this remains open rather than being classified as a proven
compiler syntax defect. Reproduction log SHA-256:
`15967fa8cc086521ab108aef02d91c25c2d8cba47f8de907e142228009dde226`.

A focused control fixture, [`StockGodDocCompile.ZC`](../../tests/compat/StockGodDocCompile.ZC),
sets `RLf_DOC` before loading the same `MakeGod` include. It passed in QEMU,
so the run-level bit alone does not reproduce the failure. The fixture is now
part of `make check-stock-module-context`; it guards that control behavior,
not the full `MakeSystem` path. Its first-run log SHA-256 is
`1225f2eb45b55c60b437d55bb8829c7c39278c9ba80b0e4f6cbe4338ec2fefd5`.

## Include-prefix bisection — 2026-12-26

The staged MakeSystem override was shortened to stop immediately after
`DolDoc/MakeDoc`, set `RLf_DOC`, and include `God/MakeGod`. It still reaches
`GodDoodle.ZC:132:29` and reports `Unknown symbol 'Holy'`. Therefore the later
`Ctrls/MakeCtrls`, `InFile`, `Registry`, and `AutoComplete/MakeAC` includes are
not required to reproduce the failure. The shortened staged-probe log SHA-256
is `037c84b120bf5722782ef66216e5cf84dabf0b9fbe37ac1ec21a46a06111d6e9`.

A separate source-fast control loaded the same broad pre-DolDoc startup include
sequence, set `RLf_DOC`, and included `God/MakeGod`; it compiled successfully.
That control uses the booted interactive compiler context rather than the
staged MakeSystem harness, so it is supporting evidence only and does not prove
that `MakeDoc` itself causes the failure. Its log SHA-256 is
`3e1848003846b5e07e877e5d3428ad3f4b7f2f60cec5380412441729147bb85e`.

An attempted staged control with only `DolDoc/DocExterns` in place of
`MakeDoc` stopped earlier in `GodBible.ZC` at `DocPutKey`, because declarations
alone do not reproduce the full DolDoc symbol context. That run is
inconclusive for the `Holy` failure (log SHA-256
`791774a4a5cdcd153a1af02a6515c5ff19143ae3d8e8041abfda4d82b8b332f3`). The
source-fast control with `MakeDoc` also stopped earlier in `DocRecalc.ZC`; it
is not comparable to the staged probe. The next useful isolation point is
inside the DolDoc startup context, with enough Doc declarations and
implementations to get through `GodBible` while retaining the staged
MakeSystem loader path.

## Restored DocCompiler probe prerequisite — 2026-12-26

The staged override now loads `/System/DolDoc/DocCompiler.ZC` immediately
after `/System/DolDoc/MakeDoc`, matching the normal graphical startup's
availability of the document-backed include adapter. A diagnostic placed
after that load reports `armdoc_after=1 reader=1 deleter=1` for
`ArmDocIncludeNew`, `ArmDocInputChar`, and `ArmDocInputDel`. The subsequent
`God/MakeGod` include chain loads `GodBible.ZC`, `HolySpirit.ZC`, `GodSong.ZC`,
and `GodDoodle.ZC` without the prior `Unknown symbol 'Holy'` error.

Command:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-god-stage-with-doccompiler-verified.log \
python3 scripts/check-compat.py --pci --quick \
  --probe-module /System/MakeSystem.ZC \
  --probe-module-override build/stock-god-stage-with-doccompiler.zc
```

The temporary override SHA-256 is
`ee64bfdc0f9055a8a4b519adc772b528ea6f8df2074fa1cb3577b01fa3ff3a5c`; guest
log SHA-256 is
`69ed90876b3aec8f9ddc166f4bf1899e684ec4c09c3d826c7a6113d2808c3c3d`; captured
probe output SHA-256 is
`8a4d50381d131e2ce942d456742ad82d68e9e56390f762f43e25cd5f1825bcc0`. This is
a staged compile probe, not a full `StartOS` runtime acceptance result. The
default reset-based staged probe should be updated to provide this prerequisite
automatically so it does not classify this startup-context omission as a
source failure.

## Leading-comma statement compatibility — 2026-12-26

The staged probe next reached the pinned `/System/DevInfo.ZC`, where a comma
on its own line before `tmppci=tmppci->next;` was rejected as a binary
operator without a left operand. A small regression fixture reproduced the
same failure. The parser now accepts this stock statement form by consuming a
leading comma at statement scope; `tests/compat/LeadingCommaStatement.ZC`
compiles and returns `0x2a` in the UTM source-fast probe, and is part of
`make check-stock-module-context`.

With that fix, the staged MakeSystem probe first stopped at
`DevInfo.ZC:113` with `Unknown symbol 'MEM_E801'`. The 2026-12-26 follow-up
implemented a Limine-to-stock memory-report projection and verified
`MEM_E801`, `MEM_E820`, `MemBIOSTotal`, and the ARM64 4 KiB `mem_page_size`.
The staged compile now advances farther, then stops at `DevInfo.ZC:222` with
`Unknown symbol 'MEM_PML2'`. That name is an x86 startup assembly page-table
symbol; its ARM64 equivalent has not been implemented or verified. The pinned
source remains unchanged. See the
[memory-map compatibility record](utm-memory-map-compat-2026-12-26.md).

The earlier staged probe log is
`build/check-makesystem-context-leading-comma.log` (SHA-256
`24c72fed08eabcff494162b55ce425426911a6f8c7fdfcdbf6e7cd74f7bd3c0b`). The
probe uses the existing temporary DocCompiler-enabled MakeSystem override, so
its result is a staged module compile check, not full stock `StartOS` runtime
acceptance.

## ARM64 memory-report follow-up — 2026-12-26

At this stage, the Limine memory map was projected through the stock
`MEM_E801`, `MEM_E820`, and `MemBIOSTotal` interfaces, and the staged probe
stopped at `MEM_PML2` in the stock `DevInfo.ZC` report. That result is
historical and superseded by the guarded ARM64 `DevInfo` and `Define` reports,
portable string helper, and passing staged MakeSystem probe recorded in
[`utm-devinfo-makesystem-2026-12-26.md`](utm-devinfo-makesystem-2026-12-26.md).
The newer result compiles the staged `MakeSystem` override and executes
`MemPageRep`; it still does not verify full `StartOS` or whole system-project
runtime behavior.
