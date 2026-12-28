# ARM64 stock memory-report compatibility probe

Date: 2026-12-26

## Scope

This change exposes the Limine memory map to unchanged stock ZealOS source
through `MEM_E801`, `MEM_E820`, `MemBIOSTotal`, and `mem_page_size`.
The E820 records use the pinned HolyC `CMemE820` layout: 20 packed bytes
(`base`, `len`, `type`, and three padding bytes). E801 values are synthesized
from contiguous usable ranges; `MemBIOSTotal` reports the greater of the
usable E820 total and the synthesized E801 total. ARM64's page granule is
reported as 4096 bytes.

## Evidence

- `make check-memory-map-compat`: passed. Host cases cover a contiguous map,
  discontiguous usable ranges, reserved ranges, full table capacity, truncated
  handoffs, and address overflow.
- QEMU/UTM `StockMemoryMap.ZC` compile and `StockMemoryMapChecks` call: passed,
  returning `0x2a`. It checks the 20-byte source record size, at least one
  positive usable E820 range, and consistency with `MemBIOSTotal`.
- `make check-stock-module-context`: passed after setting
  `FW_VARS_IN=build/edk2-vars.fd`. The other compiler, source, and GUI probes
  in that target passed as well.
- The initial staged `/System/MakeSystem.ZC` compile advanced past both the
  prior `MEM_E801` and `mem_page_size` unresolved symbols, then stopped at
  `MEM_PML2`. That x86 table field was not a Limine memory-map field. The
  subsequent guarded ARM64 `DevInfo` report now prints live EL1 translation
  registers, and the staged MakeSystem probe passes; see the
  [latest DevInfo/MakeSystem record](utm-devinfo-makesystem-2026-12-26.md).

This record captures the earlier memory-map milestone. The newer staged
MakeSystem result verifies the ARM64 `DevInfo` source overlay and report call,
but does not prove full `StartOS`, whole-kernel source compatibility, or
physical Pi behavior.
