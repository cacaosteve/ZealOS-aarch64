# Direct pinned `StartOS` execution probe — 2026-12-27 recheck

> **Current status (2026-12-28):** the direct PCI QEMU probe completed five
> desktop frames, moved the pointer, and reached both terminal prompts.
> Splash dismissal restores terminal focus, and the terminal receives the
> key messages. The terminal now displays the stock-formatted answer for
> `40+2;`. See the [prompt result](#stock-prompt-and-command-result).

## Result

Earlier ARM64 worktree probes did not complete the pinned upstream
`StartOS.ZC` path. Direct disposable PCI QEMU runs reached
`/System/MakeSystem.ZC` and hit a synchronous data abort. A 2026-12-27 recheck verifies that
the guest task pointer is installed in both `X28` and `TPIDR_EL1`, matching the
current Aiwnios ARM64 `IC_FS`/`IC_GS` lowering and host-side `Fs()` access. The
probe still faults with the correct current task pointer in `X28`, so this
task-register synchronization fix did not resolve that earlier startup fault.
Later evidence below supersedes this failure boundary.

## Changes needed to reach the deeper boundary

The probe exposed shared include-order/compatibility issues before the
current abort:

- Nested `#include` files did not run the port's end-of-file binding hooks.
  The lexer now offers a port EOF callback, which lets nested KernelB and
  KernelC includes receive their task and callback bindings.
- Stock `CompilerA.HH` declares `IC_FS` as the numeric constant `0x15` before
  `KernelB.HH` declares `Fs()`. The task binder now accepts that stock numeric
  representation as well as the symbolic form.
- Stock `__DIR__` expands through `StreamDir()`. The bootstrap compiler had
  left that declaration bound to a no-op, so the ARM64 runtime now supplies
  the active source directory through the compile-time `#exe` stream. A
  focused startup-header fixture that calls `Cd(__DIR__)` verifies this path
  in a reset compiler context.

The startup fixture also exercises `Fs()` after the stock header sequence.
`make check-stock-startup-headers` passes in disposable PCI QEMU, including
`StockStartupHeaderOrderChecks` returning `0x2a`. `python3
scripts/check-upstream.py` passes with the vendored patch record updated.
These checks validate header/include behavior only; they do not prove full
startup.

## Direct probe

Command:

```sh
make -j2 esp DISK_IMG=build/startos-probe-disk.img
ZEAL_TEST_DISK=build/startos-probe-disk.img \
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-stock-startos-x28-current.log \
python3 scripts/check-compat.py --pci --quick --probe-stock-startos
```

The 2026-12-27 probe reached the `MakeSystem` continuation after the stock
startup header and compiler loads. It still reports a FAR-zero fault at the
first startup statement:

```text
sync: ESR=0x0000000096000004 EC=0x0000000000000025
FAR=0x0000000000000000
SOURCE=/System/MakeSystem.ZC:1
FUNC=CtrlAltCBSet+0x000000000005daac
```

The diagnostic does not prove that `CtrlAltCBSet` is at fault. The guest
reports `X28` equal to the current task pointer, a non-null `last_cc`, and a
mirrored include stack whose current and parent paths are
`/System/MakeSystem.ZC` and `/StartOS.ZC`. `StreamDir` and `Cd` appear as
native bindings with expected arities, but neither host callback's entry marker
appears before the trap. The focused no-purge startup fixture exercises
`Fs->last_cc`, include-stack fields, `Fs()`, `Gs()`, and `Cd(__DIR__)`; the
2026-12-27 rerun passes with `StockStartupHeaderOrderChecks` returning `0x2a`.
This verifies the isolated fixture and task-register setup, not the failing
real startup callsite. The direct transcript is
`build/check-stock-startos-x28-current.log` (SHA-256
`d2308836cc4cd0bd8c46cba6d3f62a525f24adbf4e26a42cb606f6376b72572e`).

An instrumented experiment forcibly replaced the visible `StreamDir` entry
with the FFI bridge. The direct probe still faulted in JIT code associated with
`StreamDir`, at an `ldr` from a null `x18` base. The bridge pointer itself held
the expected AArch64 FFI stub and host callback address, so changing only the
visible function entry did not fix the path. The forced-rebind and diagnostic
changes were removed; the remaining direct-startup failure is still open.
The pre-X28 no-force direct transcript is
`build/check-stock-startos-current-baseline.log` (SHA-256
`e62525c05137af89f2d27feab1e19170fe4b5841a716fd306f5ece54c79eba3e`).

## Next investigation

Trace the generated callsite for the first `Cd(__DIR__)` statement and its
resolved global/function slot. The faulting sequence loads a zero value through
`x18` before either host bridge is entered; identify why the generated callsite
uses that null slot despite the live native hash bindings. The startup-header
regression passes, but the direct probe still fails; keep full stock startup
marked partial in the Preview 3 compatibility checklist until it reaches the
normal desktop.

## 2026-12-27 startup prerequisite follow-up

The earlier synchronous abort described above is no longer the current
boundary. After correcting the `sys_task` diagnostic slot address, the direct
probe now seeds `sys_task = Fs` at the nested KernelB include boundary and
enters the stock `Cd(__DIR__)` call. Runtime bindings and compatibility macros
at the KernelC include boundary let the probe compile and execute through
`Training.ZC`, `Memory.ZC`, `Math.ZC`, and `MathODE.ZC`, then into
`GrInitA.ZC`.

The latest run stops because `DefineListLoad` has no provider in this probe's
initialization context. Stock `StartOS` expects the kernel/bootstrap path to
have run KMain's define-list initialization before it reaches graphics
startup. This probe currently models the `sys_task` prerequisite but not that
full KMain setup, so the remaining result must be treated as an incomplete
startup prerequisite simulation. It does not establish a defect in the
upstream call itself, and full `StartOS` execution is still unverified.

The focused header fixture now checks `HashTablePurge`, case-sensitive
`StrCompare`/`StrNCompare`, and the single-core ARM64 compatibility forms of
`PUSHFD`, `POPFD`, `CLI`, and `PAUSE`; it passes with return value `0x2a`.
The latest direct transcript is
`build/check-stock-startos-kmain-prereq.log` (SHA-256
`a15576f6950b9d3282a36195e3ede87015ef376c1b35a65c2243beca27abb657`).
The current summary and other fingerprints are in the
[2026-12-27 compatibility baseline](compatibility-baseline-2026-12-27.md).

## 2026-12-27 graphics source-visibility follow-up

The KMain prerequisite probe was repeated after adding early framebuffer and
memory bindings, mirroring stock string defines into the active compiler
context, binding `ClampI64`, and adding the ARM64 `LFBFlush` no-op. The probe
now compiles through `GrInitB.ZC` and `GrMath.ZC`. An attempted early
`try`/`catch` bridge also lets the unchanged `GrScreen.ZC` reach its later
function body, where compilation stops at:

```text
ERR:/System/Gr/GrScreen.ZC:33:15 Expected ':' after label candidate 'TextBorder'.
```

Pinned `MakeGr.ZC` includes `GrTextBase.ZC` immediately before `GrScreen.ZC`,
and `TextBorder` is defined in that earlier source. This establishes a
compiler/source-context visibility boundary in the direct startup path; it
does not yet isolate whether nested source loading, symbol publication, or
the direct startup compiler context is responsible. Full `StartOS` execution
remains unverified. The transcript for this run is
`build/check-stock-startos-visibility-trace.log` (SHA-256
`8e44713cff83fd601c85dea8cb37c39613482fabf5d1a5d06454273e528372e2`).

## Clean diagnostic rerun — 2026-12-27

After removing temporary tracing from `runtime.c` and `parser.c`, the same
direct command was rebuilt and rerun. It reproduced the `GrScreen.ZC:33`
`TextBorder` label-candidate error. The catalog run in the same worktree
independently compiles `GrTextBase.ZC`, `GrScreen.ZC`, and `MakeGr.ZC` as
catalog entries, so the remaining issue is specific to symbol visibility in
the uninterrupted `StartOS` include sequence. The exact parser/source-context
cause is not isolated yet, and no workaround is counted as a fix.

The clean direct transcript is
`build/check-stock-startos-current.log` (SHA-256
`e3db082ebf5f8a782e5638056e2f260e061410bdfc928baad838cecb909f3ccd`). It
still exits with `0xffffffffffffffff`; full startup remains unverified.

## ARM64 clock and current direct-probe boundary — 2026-12-27

The direct probe was advanced past the previous formatter exception. The
probe now restores KMain's initialized `pow10_I64` table and provides the
portable stock `StrOcc` behavior needed by the pinned date module. The pinned
`Kernel/StrA.ZC` itself is not loaded in this probe because it contains an
unconditional x86 assembly block; its source remains unchanged.

The ARM64 runtime now implements stock CMOS ports `0x70` and `0x71` from the
Limine UTC boot timestamp plus the architectural counter. The implementation
supports stock `KDate.ZC` binary/BCD mode, date and time reads, and `TimeSet`
updates. A direct guest regression reads `Now()`, converts it through
`Date2Struct`, writes a known leap-day clock value through `TimeSet`, and
reads the value back in both binary and BCD modes. It passes in disposable PCI
QEMU.

After that check, the direct `StartOS.ZC` probe still fails while compiling the
wallpaper startup source:

```text
ERR:/System/WallPaper.ZC:199:52 No default value for argument 4 of 'Sprite3'.
```

The direct probe now loads the pinned DocCompiler adapter after MakeDoc, which
uses the normal DolDoc input reader for inline `$IB` sprite records. It gets
past wallpaper and mouse source compilation, then stops on an unresolved
indirect call from `DrawStdMouse+0x538`. The fault trace does not identify the
target symbol. The separate booted-desktop `check-stock-startos-context`
target passed and compiled `/StartOS.ZC`. The prior missing-sprite-argument
result is superseded. Full uninterrupted direct startup remains unverified.
Current transcript SHA-256:
`5fa2ef1729cca0d8118844bfbf143a1f15d69ec0796c4531b6f60135ce95dff2`.

## Narrow startup prerequisites — 2026-12-27

The direct probe was advanced past the previous graphics and `Dir` source
blockers. The build bundle now exports only the pinned `Dir` listing routine
from `Kernel/BlkDev/DiskDirB.ZC`, with the stock `KernelC.HH` default arguments
preserved. Loading all of `DiskDirB.ZC` was rejected because it requires the
uninitialized `RedSeaCd` driver. The probe loads the narrow routine after the
TaskBridge and before `MakeSystem`; `HomeSys.ZC` now gets past its `Dir()` call.

Early `TaskBridge` binding also now publishes `KbdMessagesQueue` and
`TaskMessage` into the startup compiler context. The subsequent direct run
advanced into the active desktop/task path and continued consuming CPU, but
did not return to the bootstrap prompt during observation. It was stopped
before the harness timeout; this is not a full-startup pass. Transcript:
`build/check-stock-startos-current50.log` (SHA-256
`7f815435cbce42bc6acdfa01402bae52d332cd47c41e654a90d02d4e1330c714`).
`make esp`, `python3 scripts/check-arm64-source.py`,
`python3 scripts/check-upstream.py`, and `git diff --check` passed. The
remaining task is to give the direct probe a bounded completion criterion for
stock startup entering its persistent desktop/server loop, then rerun it.

## Current-build direct StartOS frame acceptance — 2026-12-27

The current kernel and source bundle were checked again with:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-stock-startos-current-final.log \
python3 scripts/check-compat.py --pci --quick --probe-stock-startos \
  --stock-startos-timeout 120
```

The command exited 0 and reported `PASS pinned StartOS.ZC completed five live
full desktop frames (113.7s)`. The guest log contains the startup-probe marker,
the first-frame completion marker, and the five-frame completion marker. This
is direct execution of pinned `StartOS.ZC` source through five consecutive
compositor frames on the current build. The latest run took nearly the full
120-second startup allowance under high host load; this is a completed probe,
but a normal-load repeat would improve timing confidence. It does not test
keyboard/mouse interaction in that direct session or prolonged uptime.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-stock-startos-current-final.log` | `e6ef5fa852113b22290d36ba98ac9b7653933083b995ba35c65f953223f3eff2` |
| `build/kernel.elf` | `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c` |
| `build/sources.tar` | `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50` |

## Direct-session input probe

The opt-in command below boots a disposable PCI guest. After five complete
frames it moves the tablet pointer twice, clicks within the Terminal window,
and submits `40+2;` via the virtual keyboard. The final assertion reads the
result from the framebuffer.

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-preview3-startos-input-guest.log \
python3 scripts/check-compat.py --pci --quick --probe-stock-startos --stock-startos-input
```

On December 28 the pointer moved on scanout, with 77 changed pixels at each
location. All six key-down events for the expression and Return were routed
through the normal input path to the focused Terminal. The result never
appeared on screen, so the optional gate exited 1. The ordinary five-frame
probe remains available.

A diagnostic clone instrumented the pinned HomeSys and extracted Dir bodies.
The Terminal completed document startup, `FilesFind`, `DirCur` and directory
width calculation. The last marker preceded Dir's first formatted DolDoc
header. It never reached the listing loop or returned from `UserStartUp`.
The root task remained in its startup wait for the Terminal. This narrows the
failure to printing the directory header before the first input prompt.
Temporary kernel tracing was removed and the clean kernel rebuilt. Durable
source changes in this recheck are confined to the optional test.

| Guest transcript | SHA-256 |
| --- | --- |
| `build/check-preview3-startos-input-guest.log` | `ccce9600540b10a65bbe04d7ac41877ff5ca22fec852fe4bb846e9491739d7aa` |
| `build/startos-input-trace/complete-guest.log` | `e9fdd1998afa61d72a07a1cf58d86f5e0523acb734f781c7faf817835b427953` |

### Partial DolDoc output boundary

The graphical input probe now drains UART concurrently with QMP and scanout
assertions. This removes host-pipe backpressure from the test. The clean
guest still routed the expression and Return to the Terminal without showing
the answer, so the keyboard gate remains failing.

A private boot image traced the header through stock `PutS` into `KDDocPutS`
and `DocPrintPartial`. It completed formatting and acquired the document lock
but did not reach partial output's normal unlock and return. In another copy,
printing the header with the complete-record `DocPrint` function let `Dir`
print its column headings and the first row's numeric fields. It then stalled
when printing that row's formatted link. This experiment identifies a shared
partial DolDoc output boundary. The alternate header was kept out of the
production bundle, and the temporary kernel tracing was removed.

| Guest transcript | SHA-256 |
| --- | --- |
| `build/check-preview3-startos-drained-guest.log` | `6b71a184f520542513bfefbd09018efd03722ee237264f263595d1ae66d1e57f` |
| `build/startos-input-trace/output-guest.log` | `9b0ca9153b9876e5646b6757460981e87f76eb68dfef9460eb3b6c4d272357d3` |
| `build/startos-input-trace/header-bundle-guest.log` | `6f28012ee5eb93abf023f8d6957ef2d2acfaa31f30e478399813ee68099e44c9` |

### Terminal prompt and task entry checkpoint — 2026-12-28

Samples from the startup task showed it yielding from `DocPutKey` during a
locked `DocPrintPartial` write. The ARM64 overlay now defers per-character
yields in that section, restores the caller's previous no-swap flag, and
retains the final conditional yield. Both normal desktop regressions passed.
The callback probe covers callback handling, fallback and exception cleanup,
including preservation of the flag. The Break probe saw allocation deltas
of 0, 0, −160, and 0 bytes across four interrupted writes.

On the direct path, both terminals reached their input wait and the pinned
`StartOS.ZC` returned success. The fallback reader uses the stock DolDoc
input function, with `KeyGet` bound to the ARM64 input bridge. The cold path
also attaches the boot-source global and the job, sleep, and random-number
dependencies used by Home startup. After the startup parent returns, the
diagnostic keeps scheduling its desktop tasks.

Task entry had a separate register bug. The scheduler installed the child
task pointer, then `longjmp` restored a zero X28 from the fresh saved context.
Seeding that context made X28 nonzero on first entry. The same splash fault
remained at address `0x59` with bit index 11 (`DOCf_HIDE_CURSOR`), identifying
the absent output document. The splash now initializes a terminal document
only when its task has none.

The next run passed the splash's document setup and stopped on an unbound
`MessageScan`. Loading the normal message module and its safe queue bindings
removed that failure. The direct input probe then encountered two remaining
dependencies: the DVD branch of `/Home/Once.ZC` references the staged GUI
installer prompt, and dismissing the splash reaches an unbound `Kill`. Both
terminals reached their input wait, but the expression never produced the
expected visible answer. The interactive gate now waits for a successful
`StartOS.ZC` return before sending input.

The normal staged Home desktop passed its PCI QEMU acceptance probe with the
task-entry and splash-document fixes. It rendered and dismissed the animated
splash, displayed a popup, returned `42` in the parent terminal, and restored
terminal focus and Ctrl-Alt-F font switching.

### Splash dismissal and terminal routing

The installed-disk probe reported boot source 3 (`BOOT_SRC_HARDDRIVE`).
The compiler still resolved the names in the unused DVD branch of `Once.ZC`,
so that branch now looks up its installer hooks at runtime. The staged
desktop still presents the guided installer and retains both confirmations.
The direct route now uses the existing task bridge for `Kill` and `Exit`.
The input test presses Escape after the splash takes focus and watches for
the terminal to regain it before typing.

The direct keyboard test still failed to display `ans=0x2A=42`. A temporary
trace showed the events were queued successfully, with the terminal waiting
in the stock `KeyGet` called by `DocGetStr2`. An experimental binding to
the native reader changed the wait path but did not restore command output.
That experiment and its diagnostic tracing were removed.

| Guest transcript | SHA-256 |
| --- | --- |
| `build/preview3-input/dismiss-guest.log` | `491ddbd48faa9c4f0553bab0bd51c034eab1fd3dc56f1f0b4172acd7adc06e4d` |
| `build/preview3-input/frames-guest.log` | `4afe3296f9e909a808a79a8b417ef15f9636494f067243d4287e8b942255b5b6` |

### Stock prompt and command result

Tracing the line returned by DolDoc showed that the compiler received the
complete `40+2;` expression. The direct terminal's fallback read hook called
`DocGetStr2` without the display stage of the stock `CmdLinePrompt`. The
ARM64 bundle now extracts that display stage from pinned `Compiler/CMisc.ZC`
and uses it before a fresh prompt. It prints the prior answer and timing,
shows the current directory, and resets the answer state. Continuation input
uses a separate prompt and keeps the previous answer state.

The direct PCI QEMU test completed five desktop frames, dismissed the splash,
verified pointer movement, typed the expression, and read the visible result
`ans=0x0000002A=42` from scanout. A second command, `40+3;`, displayed
`ans=0x0000002B=43` in the same session. Sustained operation and broader
application coverage through the direct path remain unverified.

| Evidence | SHA-256 |
| --- | --- |
| `build/preview3-input/chunk-guest.log` | `e876dd65ecc5d1357d85b5f6a6f7f1e50f1701477aa3700ea38cb97ae79ff6b4` |
| `build/preview3-input/prompt-guest.log` | `309616538f218c710d591677a38bd372b4ac16acf3cc2b00720dddcf70776970` |
| `build/preview3-input/prompt-repeat-guest.log` | `6cd84d2e4c05c4ecfd0a0b38669156711317586d206249bb5858a53963712fb8` |

| Guest transcript | SHA-256 |
| --- | --- |
| `build/startos-yield-trace/partial-callback-guest.log` | `7eb3a4ed779bb8aa54d4ff3eda13db63a0c336795a003d1ca573a36da2fa9267` |
| `build/startos-yield-trace/partial-break-guest.log` | `355fd18190379eac43f4208b60c26836655143c825ced5a157840286d9811286` |
| `build/startos-yield-trace/initial-tls-guest.log` | `1e3f2f102f7eb5ca27f7f7fbacc22bc6b822e77095ecf7785e5efcd17b3ae4be` |
| `build/startos-yield-trace/message-guest.log` | `2ebfa849025465cc4ed342423ff298674958953640d689de73a335a7f568e602` |
| `build/startos-yield-trace/checkpoint-home-guest.log` | `240a6ae9a90bf85bc5457cd9954acd1b3b2c36897e142e1958bb1f8525fa25ce` |

### Stock window-manager clock and MessageLoop

Prior direct-boot traces showed the window manager asking for refresh
deadlines about 18 to 26 seconds behind the native clock. The pinned
`KGlobals.ZC` definition of `counts` had replaced the header's native
timer binding. The direct startup loader now restores that binding after
loading the definition. The new timing assertion failed on the previous
image and passed on the rebuilt image, where initial frame deadlines were
within 10 ms of the current jiffy.

The optional `--stock-startos-demo` check types the pinned
`/Demo/MessageLoop.ZC` include at the desktop prompt. It verifies the demo's
exit instruction, checks that it reports the delivered `a` key-down with
ASCII value `0x61`, exits with Escape, and then verifies the answer to
`6*8;` in the same terminal.

| Guest transcript | SHA-256 |
| --- | --- |
| `build/preview3-demo/timer-negative-guest.log` | `26414ae8f4cec87f95cf84047311e593f99732d9f7928f989b574136a880e46a` |
| `build/preview3-demo/timer-final-guest.log` | `00a25e6c35810a85be758d1c5791ccdd13a4cd7342e8bf8d260faef125bf4d3c` |
