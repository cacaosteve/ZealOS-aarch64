# Original StartOS source-context probe

Date: 2026-12-26

## Scope

This probe investigates whether the pinned `StartOS.ZC` can be loaded by the
ARM64 guest's native compiler. The generic module probe runs `zreset` first,
which creates a fresh native compiler context without the stock compiler
environment that normally exists before `StartOS` is executed. It is therefore
not a valid reproduction of the real boot-time `StartOS` context and is not a
full stock startup or boot test. All runs used the disposable guest copy made by
`scripts/check-compat.py` from `build/disk.img`; the source image was not
modified by the guest run.

Pinned upstream revision: `eee210f4379ba3d00b47507f336a158eefb2c993`.
The source image SHA-256 before the run was
`bffd5f09278bf402b4ddeb463c723f10ba7b0db9bf3a55c13845135d8ba95433`.

## Findings

The first direct probe used the generic module-probe setup, which preloaded
`KernelA.HH` and `KernelB.HH`, then asked the guest to load `StartOS.ZC`. It
failed at the beginning of the stock startup source with an unresolved
`Option` call. That setup duplicated headers which `StartOS.ZC` itself
includes, so the result was not a valid startup-context measurement.

The generic probe was corrected to let `StartOS.ZC` own its stock
`KernelA`/`CompilerA`/`KernelB`/`KernelC`/`CompilerB` include sequence. A
separate small source override containing the same `public extern Option`
declaration and top-level option calls loaded successfully in this guest.
However, both the pinned startup source and a reduced override that then
includes `KernelA.HH` fail at that include boundary:

```text
zc: unresolved symbol=Option target=ffff00004808b138
zc: unresolved external call from ZcFbShellTextCompose+0x408
```

The exact caller varies with the source-load path. Since this probe runs after
`zreset`, the failure does not establish that `Option` is missing from the
actual boot-time compiler, nor does it establish a stock startup defect. It
does establish that the reset native compiler cannot currently serve as a
valid direct `StartOS` source-load harness. Successful interactive `Option`
checks and the staged `MakeSystem` probe still do not prove full startup.

## Reproduction

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_TEST_DISK=build/disk.img \
ZEAL_COMPAT_LOG_PATH=build/check-startos-stock-order-preview3.log \
python3 scripts/check-compat.py --pci --quick --probe-module /StartOS.ZC
```

The harness currently exits nonzero at the unresolved call in the reset
compiler context. Captured log
SHA-256: `827b665c94521ac8c9c7da1c44f05f98d9fa1b6779187cf93136ccee43b4ef95`.
The exact standalone `extern Option` probe passed, and a reduced
`extern Option` plus `KernelA.HH` probe failed at the same include boundary.
These override files were created under `/tmp` and are not tracked.

## Full pinned source compile in the booted guest namespace

To avoid the reset-context limitation, the exact pinned `StartOS.ZC` was
compiled with `CCF_JUST_LOAD` inside the already booted ZealC kernel/system
namespace. This path uses `ExeFile2` through the running guest compiler, with
no manual `KernelA` or `KernelB` preloads. The source compiled successfully;
the earlier `Option` unresolved-call result does not reproduce in this
context.

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-startos-boot-context-latest.log \
python3 scripts/check-compat.py --pci --probe-demo-system-context \
  --demo-system-path /StartOS.ZC
```

The probe is a compile-only check in the running shell's system namespace. It
does not execute `StartOS`, does not run its entire `MakeSystem` continuation,
and does not establish the production boot task's exact `Fs` state. The
inventory is
[`utm-startos-boot-context-2026-12-26.json`](utm-startos-boot-context-2026-12-26.json),
SHA-256 `c54e5b7a38751e9bda0899ac5921592d642115a8c3cbfc4b8827bb17e6914f0b`;
the QEMU log SHA-256 is
`bc9736d30553e6e04e0f9028772d7299f13110fa0bf08ec168a2c336ccd20e46`.
The repeatable Make target `make check-stock-startos-context` passed the same
check; its log SHA-256 is
`b8f9f44a3d101f6c6a0adf8be09fa039216aa962a97d2cff12fc9fae36c94f53`.

The next startup gate is to execute the pinned continuation from a production-
like System task before the bootstrap desktop has started, then verify task,
window-manager, and Home startup behavior. The old reset-context probe remains
useful only as a compiler-reset regression, not as evidence against stock
startup.
