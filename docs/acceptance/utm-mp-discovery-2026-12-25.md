# UTM ARM64 MP discovery and AP-start check — 2026-12-25

## Result

The ZealBooter Limine MP request returned the configured CPU topology in
disposable QEMU boots. A one-vCPU guest reported one CPU; a four-vCPU guest
reported four CPUs. Both reached normal desktop startup. A separate opt-in
four-vCPU test released all three APs, observed all three enter the AP probe,
and reached normal desktop startup twice.

The response address is appended to the ZealOS boot handoff at revision 12.
Normal boots do not release APs. The opt-in `zeal.mp_probe=1` entry only
increments an atomic arrival count and parks each AP in WFI. The guest's
`mp_count` remains 1; per-core scheduling, synchronization, and task execution
remain unimplemented.

## Commands

Run from the repository root. `build/edk2-vars.fd` is a disposable copy of the
local ARM64 UEFI variable store. QEMU uses HVF, GICv3, and the indicated vCPU
count. `make check-mp-start` modifies only its disposable disk clone to add the
probe command line to Limine's configuration.

```sh
make esp

FW_VARS_IN=build/edk2-vars.fd \
QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 1 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' \
python3 scripts/check-compat.py --pci --quick --probe-mp-discovery --expected-mp-count 1

FW_VARS_IN=build/edk2-vars.fd \
QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 4 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' \
python3 scripts/check-compat.py --pci --quick --probe-mp-discovery --expected-mp-count 4

FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-mp-start-pci.log \
QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 4 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' \
python3 scripts/check-compat.py --pci --quick --probe-mp-start --expected-mp-count 4

FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-mp-start-repeat.log \
QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 4 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' \
python3 scripts/check-compat.py --pci --quick --probe-mp-start --expected-mp-count 4
```

Observed output:

```text
PASS desktop startup markers (16.0s)
PASS Limine ARM64 MP discovery cpu_count=1; APs remain parked
PASS desktop startup markers (16.7s)
PASS Limine ARM64 MP discovery cpu_count=4; APs remain parked
PASS desktop startup markers (14.1s)
PASS Limine ARM64 AP start online=3/3; APs parked outside scheduler
PASS desktop startup markers (18.1s)
PASS Limine ARM64 AP start online=3/3; APs parked outside scheduler
```

`make check-serial` also passed after the AP probe was added. Its diagnostic
ISO booted with the probe flag absent and completed 225 frontend/upstream
checks with `hc IR OK (front+host)`. The run used the dirty recovered worktree,
not a clean release revision.

| Artifact | SHA-256 |
| --- | --- |
| `build/zealbooter.elf` | `fa2c6fbc9adee50ba5f4eb5ff95490fc67ecacb081d1b5720782e5340f425556` |
| `build/kernel.elf` | `cab52aec2418196d63606de5d16b6151d1a69e8ccc5753d3f0a3b0caa951c12e` |
| `build/check-mp-start-pci.log` | `5ee9a22efce2641f0532b2592e46c08cadb80236769e7d196a6c607d4022488e` |
| `build/check-mp-start-repeat.log` | `3afd2467c62f9bf6b33090624c9aa1ec66806121c12b628503e6aa029c489274` |
| `build/check-serial.log` | `728d7e411ae77d7845cea132ce53957a1c70d9325736ac590b165698d76729b6` |
| `build/zealos-aarch64-diagnostics.iso` | `4359b049425085126497825c9dd8d188b96851df3151322042969407062e75e3` |

A disposable 1 GiB Pi image also rebuilt and passed the image builder's
partition, ELF, boot-chain, and source-module checks. This did not boot on
physical Pi hardware:

| Artifact | SHA-256 |
| --- | --- |
| `build/zealbooter-pi.elf` | `39c820a715e416250bc40d127e5793036bbc7eca656ab33dbee6295ba480254a` |
| `build/kernel-pi-desktop.elf` | `4cef7bfd092496561b2ab09f03a57cf156c579844d417aeb7c0d0b67a75f15bb` |
| `build/zealos-aarch64-pi4b-mp-start-check.img` | `aaebd8864b403a37ce7195e3b9d7f8d35838578686ba3c3adaf59df7e49b5f8b` |

## Regression targets and scope

`make check-mp-discovery` runs the one-vCPU and four-vCPU topology checks.
`make check-mp-start` runs the opt-in AP-start check. Neither is multicore
scheduler evidence: APs run no ZealOS tasks, access no GIC state, and do not
service interrupts.

## Current worktree recheck — 2026-12-26

The MP checks and cooperative task/job probe were rerun against the current
worktree. `FW_VARS_IN=build/edk2-vars.fd make check-mp-discovery
check-mp-start` passed the one-CPU and four-CPU topology checks and started
all three APs in the opt-in probe. `FW_VARS_IN=build/edk2-vars.fd
ZEAL_COMPAT_LOG_PATH=build/check-task-jobs-current.log python3
scripts/check-compat.py --pci --quick --probe-task-jobs` exited successfully;
the guest returned `0x2a` from source-job, nested-source, task lifecycle,
callback, cooperative yield/sleep, and popup checks. The combined task/job
command also ran its boot, compiler recovery, source context, system server,
and GUI bridge setup checks, all of which passed.

Artifact hashes from this recheck:

| Artifact | SHA-256 |
| --- | --- |
| `build/zealbooter.elf` | `fa2c6fbc9adee50ba5f4eb5ff95490fc67ecacb081d1b5720782e5340f425556` |
| `build/kernel.elf` | `034d62ea28c0391b0afd953f4387db5e91fcf99f0708146d9dfd2ea50b49af7d` |
| `build/check-mp-start-pci.log` | `f6cbf161382c73148e07ed2230e52e0d9e178b1fb0f8cc5330260286ad00e3f7` |
| `build/check-task-jobs-current.log` | `a6472e52d0e5ee1bd842cc3e5dbb7c5ae8d939a9e1cb21c3b674fff50f363da2` |

The result does not change the SMP status: APs still park outside the guest
scheduler, `mp_count` remains 1, and target-CPU job execution is unavailable.

## Why discovery is not enough to enable SMP

The current bridge is a single scheduler instance, not a per-core scheduler
with an accidentally low CPU count. Its core execution state is process-global
in `src/zc/runtime.c`: `guest_fibers[]`, `guest_current`, `Fs`, the guest job
tracking arrays, and the compiler/runtime arenas are shared by the BSP. A
second CPU entering `host_task_yield` or `enter_guest` would race the first
CPU's runnable selection and could `longjmp` into a context saved on another
CPU. Raising `guest_mp_count` would therefore advertise unsafe behavior rather
than add stock-compatible scheduling.

Pinned `Kernel/MultiProc.ZC` requires more than AP release. It initializes a
per-CPU `CCPU`, gives each AP an executive task and job queue, initializes the
interrupt/timer path, and routes `JobQueue`/`SpawnQueue` to the selected
executive. Pinned `Kernel/Sched.ZC` then walks each CPU's own task ring. The
current ARM64 probe intentionally implements none of those operations.

Before an AP can run guest work, the port needs per-CPU scheduler state and
stacks, CPU-local task identity, safe ownership or synchronization for
compiler and filesystem services, GIC interrupt initialization and routing,
IPI/wakeup handling, and a defined policy for target-CPU jobs. The first
runtime milestone should be an isolated per-core executive that can receive a
job and report completion without sharing a guest fiber context; only after
that is stable should the native guest task ring be split per CPU. Acceptance
must show independent progress on two CPUs, route a job to a chosen CPU, and
verify that wakeup, kill, and shutdown paths leave both cores healthy. Until
those checks pass, every product boot must retain the existing CPU-0-only
contract and report `mp_count=1`.

## Revalidation on 2026-12-26

The discovery and AP-start commands above were rerun against the current dirty
worktree. One- and four-vCPU discovery both passed, and the four-vCPU AP probe
again observed `online=3/3`. The MultiCore1 runtime fixture also passed on a
four-vCPU QEMU configuration when invoked with its required
`--probe-source tests/compat/MultiCore1Runtime.ZC` argument: all 15 checks
passed (`mask=0x7fff`) and the one-worker reduction returned 4950. This remains
CPU-0-only evidence because the guest still exposes `mp_count=1`.

An initial MultiCore1 command omitted `--probe-source`; that invocation failed
because `disk:Probe/Source0.ZC` was not staged. It was a test setup error, and
the correctly configured rerun passed. Current rerun artifact hashes:

| Artifact | SHA-256 |
| --- | --- |
| `build/zealbooter.elf` | `fa2c6fbc9adee50ba5f4eb5ff95490fc67ecacb081d1b5720782e5340f425556` |
| `build/kernel.elf` | `652dcaf9bff9fd3d2ada6825261d7ba611d8eba352e53ae2f3019f345a9069b2` |
| `build/check-mp-start-pci.log` | `b1bd6ab3825382d35a2b6311910b48bce1031f970a4a0e3367dd9336dcb25f2c` |
