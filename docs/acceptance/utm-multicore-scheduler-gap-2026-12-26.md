# ARM64 multicore scheduler gap audit — 2026-12-26

## Reference contract

Pinned ZealOS is `eee210f4379ba3d00b47507f336a158eefb2c993`. Its
`Kernel/Sched.ZC` describes a circular task queue on each core. CPU 0's queue
also carries desktop stacking order. An AP has its own executive task, and
`Kernel/MultiProc.ZC` implements `JobQueue` and `SpawnQueue` by selecting
`cpu_structs[target_cpu].executive_task`. The scheduler restores each task's
saved context through that CPU's `CCPU` state. `Kernel/KMain.ZC` starts
`Core0StartMP` unless the `NoMP` configuration option is selected.

This confirms SMP is part of the pinned stock implementation, while also
showing that a single-core stock configuration exists. Cooperative round-robin
on CPU 0 alone is therefore a useful milestone, but not complete multicore
compatibility.

## ARM64 path observed in the current worktree

- `src/zealbooter.c` requests Limine MP discovery and passes the response
  pointer through the append-only kernel handoff.
- The only AP release path in `src/kernel_stub.c` is guarded by
  `ZEAL_FLAG_MP_PROBE`. `mp_probe_ap_entry` atomically increments a counter and
  enters `WFI`; it does not establish per-core task state or run a task.
- `upstream/bootstrap/System/TaskBridge.ZC` models a single scheduler ring.
  `BootstrapCanUseUpstreamGrUpdateTasks` explicitly requires `mp_count == 1`,
  and current screen/Ode paths inspect CPU 0's executive queue.
- The host-backed source runtime in `src/zc/runtime.c` has a process-wide
  `guest_current`, `guest_fibers[]`, and `next_guest` cooperative selector.
  Its `enter_guest` changes the active task and `Fs` in one host execution
  context. The current AP probe does not enter this runtime.

The missing behavior is therefore not fixed by merely removing the
`mp_count == 1` guard. The port lacks an AP task-entry/context-restore path and
per-core scheduling integration. It also does not connect the current
`JobQueue`/`SpawnQueue` bridge to AP executors. The exact CPU-local register
state, interrupt model, memory ownership, and cross-core queue synchronization
need an ARM64 design and tests before tasks can safely run on APs.

## Evidence and scope

The current MP discovery and AP-start checks passed on disposable UTM/QEMU:
one- and four-CPU Limine topologies were reported, and the opt-in diagnostic
started all three APs on the four-CPU guest. The APs then remained parked.
The recorded logs are `build/check-pi4-mp-current.log` (SHA-256
`70beed5f4420891462b8c7761aca7ff5c0d75a78bc5a49d1ea448e7bcc86d551`) and
`build/check-mp-start-pci.log` (SHA-256
`1e42efdec1be1cba9b6d1d49630c681a32550efc0878e15f0bd1c4971964835d`).
These prove discovery and AP entry only. They do not prove task scheduling,
AP interrupts, target-CPU job routing, or data-race safety.

The current CPU-0 compatibility baseline was also rerun. `make
check-task-settings` passed directory/current-drive, task-settings restore, and
document-setting checks. The `--probe-task-jobs` run passed source-job,
nested-source, task-exit, cooperative queue, and popup checks, along with its
compiler recovery, source context, and window-manager checks. Transcript
SHA-256 values are `ff73114fe1d51f02d20c5e3975c8864a4eaa57d424843495940866990e6b4e94`
and `01226ec345c0c36da620797beda01b2946025295a13e45e39a54d57db8cddb19`,
respectively. This verifies selected CPU-0 behavior only; it is not AP task
execution evidence.

## Work required for stock-style SMP

1. Define and test an ARM64 per-CPU structure and AP entry ABI, including
   stack ownership, CPU identity, and the task-local `Fs` equivalent.
2. Add per-core task rings and a cooperative AP executive loop. Preserve CPU 0
   window ordering and stock task lifecycle semantics.
3. Port target-CPU job and task creation, completion, wakeup, and shutdown
   paths with explicit synchronization and bounded failure behavior.
4. Integrate local timer and GIC interrupt handling on each CPU, then verify
   yields, waits, task exits, and job routing under repeated SMP stress in
   disposable UTM and Pi images.
5. Keep the single-core path as a supported stock-compatible configuration
   and verify that AP startup failures safely fall back without corrupting
   task state.

Until those gates pass, the compatibility checklist continues to mark
per-core task execution and target-CPU job routing missing. No scheduler code
change is claimed by this audit.

## Current-tree diagnostic rerun — 2026-12-26

The current rebuilt kernel passed `check-mp-discovery` with both one-CPU and
four-CPU UTM topologies, then passed `check-mp-start` with four CPUs. The AP
probe reached all three APs (`online=3/3`) and confirmed they remain parked
outside the scheduler. The target now writes separate discovery logs for the
one- and four-CPU runs.

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_TEST_DISK=/tmp/zeal-mp-current.img \
make DISK_IMG=/tmp/zeal-mp-current.img check-mp-discovery check-mp-start
```

The disposable 128 MiB guest image SHA-256 is
`9fc7d2ea53a5c376039237fbd063f0fdc73910b57e7a59fb773a41e04c1c24f7`. Current
kernel SHA-256 is
`5c7c063114999dc6b39a75f46135ed4a20065aa663aaf6196dde6a7df54168ae`; source
archive SHA-256 is
`f7b9f134a51b018cde90199a1fc751af82538732dc06bbf934c51f42fd8faecb`. Logs:

- One-CPU discovery: `build/check-mp-discovery-1cpu.log`, SHA-256
  `f53a436957784f018c1b54fe3bd00768503aa15074f26c5536625b2e681e5160`.
- Four-CPU discovery: `build/check-mp-discovery-4cpu.log`, SHA-256
  `8eaed6044938c168d04ee31805bae0bca648973148cb4a8e06006a60b8dc6fa3`.
- Four-CPU AP start-and-park: `build/check-mp-start-pci.log`, SHA-256
  `ff03cf6d2b4c3c350103cedf3c7599c792bb01439693582a5c0ea92cf393ce2a`.

This refreshes boot and AP-entry evidence only. It does not change the missing
per-core task scheduling, AP timer, or target-CPU job routing status.

## Current-worktree topology and AP-entry rerun — 2026-12-27

The current kernel/source bundle passed the disposable QEMU topology and AP
entry probes:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_TEST_DISK=/tmp/zealos-mp-followup.img \
make DISK_IMG=/tmp/zealos-mp-followup.img check-mp-discovery

FW_VARS_IN=build/edk2-vars.fd \
ZEAL_TEST_DISK=/tmp/zealos-mp-start-followup.img \
make DISK_IMG=/tmp/zealos-mp-start-followup.img check-mp-start
```

The one-CPU run reported `cpu_count=1`; the four-CPU run reported
`cpu_count=4`. Both retained the normal desktop startup markers. The opt-in
four-CPU probe started all three APs (`online=3/3`) and confirmed that they
remain parked outside the scheduler. These results do not verify per-core
ZealOS task execution, AP timer interrupts, target-CPU job routing, or
cross-core synchronization.

Fingerprints:

- Pinned ZealOS: `eee210f4379ba3d00b47507f336a158eefb2c993`.
- ARM64 base: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`; worktree dirty.
- Kernel SHA-256: `a9c33b484ce154165a631af30e171d982b156d63ccd04e0d85c647982428755c`.
- Source archive SHA-256: `f4f4627f937148355920f01815d55f2f9e2bf7958d919f9b6f378dbb8c133e50`.
- One-CPU discovery log SHA-256: `811ae62078aad47dd8f124638d265be016c9cc7e50225c39eb72d1960b089b6a`.
- Four-CPU discovery log SHA-256: `810fd1b3a811a8f12a57a6391da327b1227d545059b2df0eb1546c465ac48d5e`.
- Four-CPU AP start log SHA-256: `f5a99687ab4497f084209a38e81055b95e7eb3bc737934d9e8296f78d2dc4229`.
- Disposable discovery image SHA-256: `b073d3b2f268039e02232e1fcf8fefc096f31d36a1a5e66cb3594a022909f9d6`.
- Disposable AP-start image SHA-256: `61223177a0e86d675a0875cadb2106734d7463d7404433c9697947f7a5c399f8`.
