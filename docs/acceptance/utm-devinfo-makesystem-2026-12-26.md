# ARM64 DevInfo and MakeSystem source probe

Date: 2026-12-26

## Baseline

- Pinned ZealOS source: `eee210f4379ba3d00b47507f336a158eefb2c993`.
- ARM64 repository HEAD: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`.
- The probe used the current working tree, which has uncommitted changes.
- Source bundle: 1,094 files; SHA-256
  `97ca2d4b51ef7310a6b5df50796cba7dcb3c7bdc5bfbe7ac85336530586b50a3`.

## Changes

The stock `DevInfo.ZC` page-table report named x86 PML2/PML3/PML4 structures
and assumed 2 MiB or 1 GiB pages. The guarded ARM64 translation now reports the
live `TTBR0_EL1`, `TTBR1_EL1`, `TCR_EL1`, and `MAIR_EL1` registers, the 4 KiB
granule, the ARM64 high-half map, and the guest heap bounds. It does not assign
x86 table names to ARM64 structures.

`System/Define.ZC` also assumed an x86 CZXE image header, x86 boot vectors, and
x86 fixed-area and memory-map symbols. The ARM64 overlay keeps the document
define names while describing those unavailable x86-specific values explicitly.
The existing ARM64 extracted string utilities now include the pinned `StrOcc`
implementation needed by the source date parser.

The staged module probe now follows the startup context it needs: it initializes
the version strings, stages the portable `StringUtilities` and `DateBridge`
units, and injects the pinned `DocCompiler.ZC` adapter after `MakeDoc`.

## Verification

- `python3 scripts/check-arm64-source.py`: passed, including guarded checks for
  the DevInfo and Define overlays and the extracted `StrOcc` helper.
- `python3 scripts/build-source-bundle.py build/sources.tar`: passed.
- `make esp`: passed and rebuilt the UTM boot image and source volume.
- Runtime object cross-compile: passed. Five pre-existing warnings remain in
  `runtime.c` (constness, signedness, and pointer-type diagnostics).
- QEMU staged MakeSystem probe passed with:

  ```sh
  FW_VARS_IN=build/edk2-vars.fd \
    ZEAL_COMPAT_LOG_PATH=build/check-makesystem-context-final6.log \
    python3 scripts/check-compat.py --pci --quick \
      --probe-module /System/MakeSystem.ZC \
      --probe-module-override build/MakeSystem-doccompiler-probe.ZC
  ```

  The probe returned exit status 0, loaded the complete staged MakeSystem
  override, and executed `MemPageRep`, which printed
  `AArch64 stage-1 translation state`. The test also asserts that all four
  register labels are followed by 16-digit hexadecimal values and checks the
  4 KiB granule. Captured output SHA-256:
  `31c9f59c83a534a0f991db2688c44bf9426ee3576304ce24fb342c02763c3107`.
  Guest log SHA-256:
  `fa4d29ab240d6fc9fad0300aaae38d6bbea0795c4e7bcdf3416ce8bcfa879d51`.

- `FW_VARS_IN=build/edk2-vars.fd make check-stock-module-context`: passed,
  including stock module source checks, compiler recovery, GUI terminal, and
  lexer regression probes. Output SHA-256:
  `162f256f2188cbd40279707f3bf04955191c28b210666bca115b04fc69e0a71a`.
- The final full `make check-program-catalog` rerun passed the harness and
  recorded 340 entries: 255 compiled in isolation, five intentional
  architecture exclusions, and 80 other isolated-context blocks. Transcript
  SHA-256:
  `2326e050caa4db4e23ff0829546fd5ee357796ac99f3a4f0849e30ed655c779d`.

This verifies the staged MakeSystem source compile and the ARM64 page report in
QEMU. It does not verify a full stock `StartOS` boot, the entire system project,
or physical Pi behavior.

## Current dirty-worktree rerun

The same staged MakeSystem probe was rerun after the current source-catalog and
stock module-context checks:

```sh
FW_VARS_IN=build/edk2-vars.fd \
ZEAL_COMPAT_LOG_PATH=build/check-makesystem-context-current.log \
python3 scripts/check-compat.py --pci --quick \
  --probe-module /System/MakeSystem.ZC \
  --probe-module-override build/MakeSystem-doccompiler-probe.ZC
```

It exited 0. The guest loaded the full staged `MakeSystem` include chain and
`MemPageRep` printed 16-digit values for `TTBR0_EL1`, `TTBR1_EL1`, `TCR_EL1`,
and `MAIR_EL1`, followed by `Page granule:4 KiB`. This remains staged compile
and report evidence; the override supplies stock dependencies and does not
execute the original `StartOS` or prove full system runtime behavior.

### Fresh rerun after source-catalog classification

The probe was run again against the current working tree after classifying the
eleven x86-only source entries in the catalog. It exited 0 and repeated the
`MemPageRep` assertions. Captured log SHA-256:
`ce983bf65261361e5c1c04fc40d63e3cdcc967dfff7f93b45d127517f7f89b6b`.

| Artifact | SHA-256 |
| --- | --- |
| `build/check-makesystem-context-preview3.log` | `ce983bf65261361e5c1c04fc40d63e3cdcc967dfff7f93b45d127517f7f89b6b` |
| `build/MakeSystem-doccompiler-probe.ZC` | `5140978e0652d6fbc9b9a2e80c5c3308321a1c4e33e4fcb8f1dd7d640f434330` |
| `build/kernel.elf` | `bbf042b4245306fd5836c319514176817f31a5cce9431875c9014dc2ff177e18` |
| `build/sources.tar` | `ebfa3c16f28b5e8d1f10fe3df97aec7ddc3edb0cb9eac9bd76b8402aa4535a02` |
