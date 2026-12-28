# ZealOS aarch64 Limine bring-up
ROOT     := $(abspath .)
BUILD    := $(ROOT)/build
ESP_DIR  := $(ROOT)/esp
BOOT     := $(BUILD)/zealbooter.elf
KERNEL   := $(BUILD)/kernel.elf
BOOT_PI  := $(BUILD)/zealbooter-pi.elf
KERNEL_PI := $(BUILD)/kernel-pi.elf
KERNEL_PI_DESKTOP := $(BUILD)/kernel-pi-desktop.elf
DEMO_BC  := $(ESP_DIR)/boot/demo.hcbc
ISO      := $(BUILD)/zealos-aarch64-hello.iso
DISK_IMG := $(ROOT)/build/disk.img
RS_IMG   := $(ROOT)/build/redsea.img
ESP_FAT  := $(BUILD)/esp-fat.img
# Pi hardware and diagnostic builds stay separate from the QEMU/UTM image.
CFLAGS_PI := -DZEAL_FORCE_PI4 -DZEAL_PI_DIAG
CFLAGS_PI_DESKTOP := -DZEAL_FORCE_PI4

LIMINE_BIN := $(ROOT)/third_party/limine-binary
LIMINE_INC := $(ROOT)/third_party/limine-12.9.0/limine-protocol/include

CLANG    ?= /opt/homebrew/opt/llvm/bin/clang
HOST_CC  ?= $(CLANG)
LLD_FLAG := -fuse-ld=lld
SGDISK   ?= /opt/homebrew/bin/sgdisk

# Match limine-c-template aarch64 flags (ET_EXEC, no PIC/SIMD).
CFLAGS := -target aarch64-unknown-none-elf \
	-std=gnu11 -ffreestanding -fno-builtin -fno-common \
	-fno-stack-protector -fno-stack-check -fno-PIC \
	-ffunction-sections -fdata-sections \
	-mcpu=generic -march=armv8-a+nofp+nosimd -mgeneral-regs-only \
	-mno-outline-atomics -mcmodel=small -mbranch-protection=none \
	-O2 -Wall -Wextra \
	-I$(LIMINE_INC) -I$(ROOT)/src

# Kernel is a Limine module: PIE so ZealBooter can relocate into HHDM RAM.
CFLAGS_KERNEL := -target aarch64-unknown-none-elf \
	-std=gnu11 -ffreestanding -fno-builtin -fno-common \
	-fno-stack-protector -fno-stack-check -fPIE \
	-ffunction-sections -fdata-sections \
	-mcpu=generic -march=armv8-a+nofp+nosimd -mgeneral-regs-only \
	-mno-outline-atomics -mcmodel=small -mbranch-protection=none \
	-O2 -Wall -Wextra \
	-I$(ROOT)/src

# The Pi diagnostic includes the full embedded upstream catalog and its JIT
# buffers. Keep it PIE, but use ADRP-based small-model addressing: tiny-model
# ADR references can exceed their +/-1 MiB range as the image grows.
CFLAGS_KERNEL_PI := $(CFLAGS_KERNEL) -mcmodel=small

# Cos/Sin Taylor helpers: same ABI/PIE, but allow FP (kernel_stub stays +nofp).
CFLAGS_F64MATH := -target aarch64-unknown-none-elf \
	-std=gnu11 -ffreestanding -fno-builtin -fno-common \
	-fno-stack-protector -fno-stack-check -fPIE \
	-ffunction-sections -fdata-sections \
	-mcpu=generic -march=armv8-a \
	-mno-outline-atomics -mcmodel=small -mbranch-protection=none \
	-O2 -Wall -Wextra \
	-I$(ROOT)/src

LDFLAGS_BOOT := $(LLD_FLAG) -nostdlib -static -Wl,-no-pie \
	-Wl,-m,aarch64elf \
	-Wl,-z,max-page-size=0x1000 \
	-Wl,-z,noexecstack \
	-Wl,--gc-sections \
	-Wl,-T,$(ROOT)/src/linker-booter.ld

LDFLAGS_KERNEL := $(LLD_FLAG) -nostdlib -static -Wl,-pie \
	-Wl,-m,aarch64elf \
	-Wl,-z,max-page-size=0x1000 \
	-Wl,-z,noexecstack \
	-Wl,--gc-sections \
	-Wl,-T,$(ROOT)/src/linker-kernel.ld

BOOT_OBJS   := $(BUILD)/zealbooter.o
KERNEL_OBJS := $(BUILD)/kernel_stub.o $(BUILD)/hc_f64math.o $(BUILD)/vectors.o

# The storage and installer implementations are included directly by the
# kernel. Rebuild every platform variant when one of those headers changes.
STORAGE_HEADERS := $(wildcard src/efi_*.h src/redsea_*.h src/upgrade_*.h src/source_upgrade_*.h src/lz4_*.h src/install_layout.h src/pi4_sd_install.h src/pi_redsea_growth_journal.h)

QEMU       ?= qemu-system-aarch64
FW_CODE    ?= /opt/homebrew/share/qemu/edk2-aarch64-code.fd
FW_VARS_IN ?= /opt/homebrew/share/qemu/edk2-arm-vars.fd
FW_VARS_TEMPLATE ?= $(shell find /opt/homebrew -name edk2-aarch64-vars.fd -print -quit 2>/dev/null)
FW_VARS    := $(BUILD)/edk2-vars.fd

ESP_START_SECTOR := 2048
# 128MiB boot image. The legacy RedSea window stays at its original LBA,
# allowing UTM refreshes to preserve all existing files byte-for-byte.
DISK_SECTS       := 262144
GPT_BACKUP_SECTS := 34
RS_SECTS         := 128
RS_LBA_BASE      := 130911
SRC_LBA_BASE     := 131039
SRC_SECTS        := 65536
SRC_END_SECTOR   := $(shell echo $$(($(SRC_LBA_BASE) + $(SRC_SECTS) - 1)))
SRC_SHADOW_LBA   := 196575
SRC_SHADOW_SECTS := 65536
SRC_SHADOW_END   := $(shell echo $$(($(SRC_SHADOW_LBA) + $(SRC_SHADOW_SECTS) - 1)))
ESP_END_SECTOR   := $(shell echo $$(($(RS_LBA_BASE) - 1)))
ESP_SECTORS      := $(shell echo $$(($(ESP_END_SECTOR) - $(ESP_START_SECTOR) + 1)))

.PHONY: all clean esp iso run run-serial check-serial check-page-tables check-pi4-pcie-fdt check-pi4-pcie-cfg check-pi4-dma check-pi4-xhci-probe check-pi4-xhci-dma check-pi4-platform check-block-device check-window-buttons check-sprite-arrow-symmetry check-doced-popup check-docfile-persistence check-time-format check-timeclock check-compare-chains check-mp-discovery check-mp-start run-iso run-pci utm pi-sd pi-diag

all: $(BOOT) $(KERNEL) iso esp

$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: $(STORAGE_HEADERS) $(BUILD)/tosutf8lite_zc.h

$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: src/zc/config.h
$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: src/memory_map_compat.h

include src/zc/build.mk
KERNEL_OBJS += $(ZC_OBJS)

.PHONY: check-lock-width
check-lock-width: all
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-sound-quiet --probe-source-module tests/compat/LockBlockRuntime.ZC --probe-source-module tests/compat/LockWidthRuntime.ZC --probe-source-module tests/compat/LockIncDecRuntime.ZC --probe-source tests/compat/LockRegression.ZC --probe-source-call LockRegressionChecks

.PHONY: check-budget-templates
check-budget-templates: all
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/BudgetTemplates.ZC --probe-source-call BudgetTemplateAllChecks --probe-source-cold-call BudgetTemplateColdReadChecks

.PHONY: check-budget-template-ui
check-budget-template-ui: all
	python3 scripts/check-compat.py --pci --quick --usb-input nec --probe-budget-template-ui

.PHONY: check-budget-template-edit
check-budget-template-edit: all
	python3 scripts/check-compat.py --pci --quick --usb-input nec --probe-budget-template-edit

check-time-format: all
	python3 scripts/check-compat.py --pci --quick --probe-source tests/compat/TimeFormatChecks.ZC --probe-source-call TimeFormatChecks --probe-source-kernel

check-timeclock: all
	python3 scripts/check-compat.py --pci --quick --probe-source tests/compat/TimeFormatChecks.ZC --probe-source-call TimeClockCompileChecks --probe-source-kernel

check-compare-chains: all
	python3 scripts/check-compat.py --pci --quick --probe-source tests/compat/CompareChainChecks.ZC --probe-source-call CompareChainChecks

.PHONY: check-sparse-switch
check-sparse-switch: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/SparseSwitch.ZC --probe-source-call SparseSwitchChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/SwitchExtremes.ZC --probe-source-call SwitchExtremesChecks
	python3 scripts/check-compat.py --pci --probe-program-catalog --program-catalog-path /System/Utils/ToTXT.ZC

.PHONY: check-system-report-modules
check-system-report-modules: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/SystemReportModules.ZC --probe-source-call SystemReportModulesChecks
	python3 scripts/check-compat.py --pci --probe-raw-redsea-geometry present

.PHONY: check-touch-startup
check-touch-startup: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/TouchStartup.ZC --probe-source-call TouchStartupChecks --probe-source-cold-call TouchStartupColdChecks
	python3 scripts/check-touch-reuse.py

.PHONY: check-mapfile-home
check-mapfile-home: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/MapFileLoad.ZC --probe-source-call MapFileLoadChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/MapFileLoad.ZC --probe-source-call MapFileMalformedChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/BibleStartup.ZC --probe-source-call BibleStartupChecks
	python3 scripts/check-compat.py --pci --probe-program-catalog --program-catalog-path /MakeHome.ZC --program-catalog-path /System/Utils/MakeUtils.ZC
	python3 -c 'import json; p=json.load(open("build/program-catalog-targeted.json")); assert {x["path"] for x in p["programs"] if x["compiled"]} == {"/MakeHome.ZC", "/System/Utils/MakeUtils.ZC"}'

.PHONY: check-makehome-runtime
check-makehome-runtime: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/MakeHomeCapacity.ZC --probe-source-call MakeHomeCapacityChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/MakeHomeExecution.ZC --probe-source-call MakeHomeExecutionChecks --probe-source-cold-call MakeHomeColdChecks

.PHONY: check-window-dependencies
check-window-dependencies: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-kernel --probe-source-module disk:/System/Externs.ZC --probe-source-module disk:/System/Debug.ZC --probe-source tests/compat/LastClass.ZC --probe-source-call LastClassChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-kernel --probe-source tests/compat/GrLineDefaults.ZC --probe-source-call GrLineDefaultsChecks

.PHONY: check-sprite-packed
check-sprite-packed: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpriteLargeBitmap.ZC --probe-source-call GrSpriteLargeBitmapChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpriteLargeBitmap.ZC --probe-source-call GrSpriteLargeBitmapTransformChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpriteLargeBitmap.ZC --probe-source-call GrSpriteWideBitmapChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpritePackedChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpritePackedRecordsChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteOneElementChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteShiftMeshTransformChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteSplineDepthTransformChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteClippedLineChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteNegativeCircleChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteClippedWideRectChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteScreenClipBoundsChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpritePacked.ZC --probe-source-call GrSpriteSplineProjectiveZWorkChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedReference.ZC --probe-source-call StockPackedTest
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedRasterCompare.ZC --probe-source-call StockPackedComparisonChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedRasterCompare.ZC --probe-source-call StockPackedGeometryChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedGeometryExtra.ZC --probe-source-call StockPackedGeometryExtraChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedThickCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedThickWideCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedDepthCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedDepthNearCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedDepthXorCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedCircleCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPackedAdvancedCompare.ZC --probe-source-call AdvancedCircleXorCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickFarCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickNearCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickXorCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickTransformCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickGradientCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickPointCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickSymmetryCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickOnTopCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call DepthThickOnTopExtentsCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call RotatedCircleCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call RotatedCircleXorCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call ShearedCircleCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDepthLineCircleCompare.ZC --probe-source-call ShearedCircleXorCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockAffineCircleExtra.ZC --probe-source-call StockAffineCircleExtraChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockAffineCircleExtra.ZC --probe-source-call RotatedCircleScreenCheck

.PHONY: check-sprite-text
check-sprite-text: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpriteText.ZC --probe-source-call GrSpriteTextChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/GrSpriteText.ZC --probe-source-call GrSpriteTextFallbackChecks

.PHONY: check-circle-modes
check-circle-modes: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call StockCircleModesSharedChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleCustomTranslateCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleCustomShearCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleCustomDepthCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleCustomFlagCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleCustomNonAffineCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleCustomNonAffineDepthCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleDefaultProjectiveCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDefaultTransformRows.ZC --probe-source-call StockDefaultTransformRowsChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockDefaultTransformRows.ZC --probe-source-call ProjectiveContextIsolationChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleThickThreeCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleThickFiveCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleThickDepthCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleThickCollisionCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleLargePenStreamCheck
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleModesCompare.ZC --probe-source-call CircleLargePenGeometry
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockOversizedCircle.ZC --probe-source-call StockOversizedCircleStockChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockOversizedCircle.ZC --probe-source-call OversizedCircleStreamChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockLongSpriteStream.ZC --probe-source-call StockLongSpriteStreamChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockLongPolypt.ZC --probe-source-call StockLongPolyptChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockSpriteBudgetHandoff.ZC --probe-source-call StockSpriteBudgetHandoffChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockThickRecord.ZC --probe-source-call StockThickRecordChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockThickRecord.ZC --probe-source-call StockThickRecordScaleChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockThickRecord.ZC --probe-source-call StockNonpositiveThickRecordChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockVeryLargePen.ZC --probe-source-call VeryLargePenChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockVeryLargePen.ZC --probe-source-call VeryLargePenYieldChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockVeryLargePen.ZC --probe-source-call VeryLargePenClipChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockVeryLargePen.ZC --probe-source-call VeryLargePenMeasureChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockVeryLargePen.ZC --probe-source-call VeryLargePenOnTopChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleBrushCompare.ZC --probe-source-call StockCircleBrushChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockCircleBrushCompare.ZC --probe-source-call CircleTransformedBrushDepthCheck

$(BUILD):
	mkdir -p $@

$(BUILD)/zealbooter.o: src/zealbooter.c src/lz4_archive.h src/lz4_block.h src/handoff.h src/elf64.h src/plat_pi4.h src/pi4_pcie_fdt.h src/pi4_dma.h src/mmio_map.h src/linker-booter.ld | $(BUILD)
	$(CLANG) $(CFLAGS) -c src/zealbooter.c -o $@

$(BUILD)/kernel_stub.o: src/kernel_stub.c src/zc/runtime.h Makefile src/handoff.h src/plat_pi4.h src/hc_ir.h src/hc_front.h src/a64_emit.h src/fb_font.h src/virtio_kbd.h src/virtio_tablet.h src/virtio_blk.h src/virtio_net.h src/virtio_snd.h src/usb_input.h src/usb_xhci.h src/usb_hid.h src/usb_platform.h src/zc_source_store.h src/zc_source_editor.h src/disk_layout.h src/mmio_map.h src/pi4_dma_probe.h src/pi4_xhci_probe.h src/pi4_xhci_dma_probe.h src/pi4_usb_keyboard.h $(BUILD)/netofdots_zc.h $(BUILD)/lines_zc.h $(BUILD)/minigr_zc.h $(BUILD)/memsort_zc.h $(BUILD)/peekplot_zc.h $(BUILD)/offbmp_zc.h $(BUILD)/heapstr_zc.h $(BUILD)/catfmt_zc.h $(BUILD)/heapque_zc.h $(BUILD)/jobque_zc.h $(BUILD)/jobrun_zc.h $(BUILD)/taskspawn_zc.h $(BUILD)/popup_zc.h $(BUILD)/doclite_zc.h $(BUILD)/doclib_zc.h $(BUILD)/notes_zc.h $(BUILD)/globshare_zc.h $(BUILD)/life_zc.h $(BUILD)/cartlite_zc.h $(BUILD)/vec2lite_zc.h $(BUILD)/angleslite_zc.h $(BUILD)/coslite_zc.h $(BUILD)/sqrtlite_zc.h $(BUILD)/arglite_zc.h $(BUILD)/commalite_zc.h $(BUILD)/colorlite_zc.h $(BUILD)/plot3lite_zc.h $(BUILD)/tospilite_zc.h $(BUILD)/turtlelite_zc.h $(BUILD)/filllite_zc.h $(BUILD)/initlite_zc.h $(BUILD)/deflite_zc.h $(BUILD)/printlite_zc.h $(BUILD)/msglite_zc.h $(BUILD)/menulite_zc.h $(BUILD)/findlite_zc.h $(BUILD)/fslite_zc.h $(BUILD)/setuplite_zc.h $(BUILD)/ttlite_zc.h $(BUILD)/buflite_zc.h $(BUILD)/inclite_zc.h $(BUILD)/dclite_zc.h $(BUILD)/linedclite_zc.h $(BUILD)/grflite_zc.h $(BUILD)/movelite_zc.h $(BUILD)/checkedlite_zc.h $(BUILD)/cmplite_zc.h $(BUILD)/forinclite_zc.h $(BUILD)/microlite_zc.h $(BUILD)/movestacklite_zc.h $(BUILD)/endlite_zc.h $(BUILD)/drawitlite_zc.h $(BUILD)/latticelite_zc.h $(BUILD)/looplite_zc.h $(BUILD)/demolite_zc.h $(BUILD)/eventlite_zc.h $(BUILD)/playlite_zc.h $(BUILD)/rightlite_zc.h $(BUILD)/cursorlite_zc.h $(BUILD)/uplite_zc.h $(BUILD)/ticklite_zc.h $(BUILD)/framelite_zc.h $(BUILD)/plotdclite_zc.h $(BUILD)/movelite_zc.h $(BUILD)/checkedlite_zc.h $(BUILD)/cmplite_zc.h $(BUILD)/forinclite_zc.h $(BUILD)/microlite_zc.h $(BUILD)/movestacklite_zc.h $(BUILD)/endlite_zc.h $(BUILD)/drawitlite_zc.h $(BUILD)/latticelite_zc.h $(BUILD)/looplite_zc.h $(BUILD)/demolite_zc.h $(BUILD)/eventlite_zc.h $(BUILD)/playlite_zc.h $(BUILD)/inputlite_zc.h $(BUILD)/rightlite_zc.h $(BUILD)/cursorlite_zc.h $(BUILD)/uplite_zc.h $(BUILD)/ticklite_zc.h $(BUILD)/framelite_zc.h $(BUILD)/plotdclite_zc.h $(BUILD)/abortlite_zc.h $(BUILD)/aimmovelite_zc.h $(BUILD)/idlelite_zc.h $(BUILD)/layerlite_zc.h $(BUILD)/endslite_zc.h $(BUILD)/speedlite_zc.h $(BUILD)/midlite_zc.h $(BUILD)/livelite_zc.h $(BUILD)/accellite_zc.h $(BUILD)/restartlite_zc.h $(BUILD)/widthlite_zc.h $(BUILD)/bothcolorlite_zc.h $(BUILD)/menufulllite_zc.h $(BUILD)/menubiglite_zc.h $(BUILD)/trylite_zc.h $(BUILD)/stepcountlite_zc.h $(BUILD)/anglesfulllite_zc.h $(BUILD)/braceangleslite_zc.h $(BUILD)/bracepilite_zc.h $(BUILD)/setmenulite_zc.h $(BUILD)/nearlatticelite_zc.h $(BUILD)/f64iflite_zc.h $(BUILD)/wraplatticelite_zc.h $(BUILD)/menulooplite_zc.h $(BUILD)/idxalllite_zc.h $(BUILD)/disklat_zc.h $(BUILD)/stocklat_zc.h $(BUILD)/depthbuflite_zc.h $(BUILD)/depthrstlite_zc.h $(BUILD)/depthplotlite_zc.h $(BUILD)/depthlinelite_zc.h $(BUILD)/ramblk_zc.h $(BUILD)/namefile_zc.h $(BUILD)/dirlook_zc.h $(BUILD)/dirdel_zc.h $(BUILD)/fopen_zc.h $(BUILD)/fwrite_zc.h $(BUILD)/multiblk_zc.h $(BUILD)/redsea_zc.h $(BUILD)/rsroot_zc.h $(BUILD)/rsfile_zc.h $(BUILD)/rsalloc_zc.h $(BUILD)/rsfree_zc.h $(BUILD)/rsmulti_zc.h $(BUILD)/rscfile_zc.h $(BUILD)/rscwrite_zc.h $(BUILD)/rscseek_zc.h $(BUILD)/rsclib_zc.h $(BUILD)/rspersist_zc.h $(BUILD)/runzc_zc.h | $(BUILD)

$(BUILD)/kernel_stub.o: src/pi4_pcie_cfg.h src/pi4_xhci_dma_alias.h src/virtio_kbd_queue.h src/pi4_sdhci_probe.h
	$(CLANG) $(CFLAGS_KERNEL) -I$(BUILD) -c src/kernel_stub.c -o $@
$(BUILD)/kernel_stub-pi.o: src/pi4_pcie_cfg.h src/pi4_xhci_dma_alias.h
$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o: src/pi4_fat32.h src/pi4_usb_keyboard.h src/pi4_usb_mouse.h src/pi4_usb_bus.h src/pi4_usb_bus.inc

$(BUILD)/netofdots_zc.h: upstream/NetOfDots.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ NETOFDOTS_ZC

$(BUILD)/lines_zc.h: upstream/Lines.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LINES_ZC

$(BUILD)/minigr_zc.h: upstream/MiniGr.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MINIGR_ZC

$(BUILD)/memsort_zc.h: upstream/MemSort.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MEMSORT_ZC

$(BUILD)/peekplot_zc.h: upstream/PeekPlot.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ PEEKPLOT_ZC

$(BUILD)/offbmp_zc.h: upstream/OffBmp.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ OFFBMP_ZC

$(BUILD)/heapstr_zc.h: upstream/HeapStr.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ HEAPSTR_ZC

$(BUILD)/catfmt_zc.h: upstream/CatFmt.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ CATFMT_ZC

$(BUILD)/heapque_zc.h: upstream/HeapQue.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ HEAPQUE_ZC

$(BUILD)/jobque_zc.h: upstream/JobQue.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ JOBQUE_ZC

$(BUILD)/jobrun_zc.h: upstream/JobRun.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ JOBRUN_ZC

$(BUILD)/taskspawn_zc.h: upstream/TaskSpawn.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TASKSPAWN_ZC

$(BUILD)/popup_zc.h: upstream/PopUp.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ POPUP_ZC

$(BUILD)/doclite_zc.h: upstream/DocLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DOCLITE_ZC

$(BUILD)/doclib_zc.h: upstream/DocLib.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DOCLIB_ZC

$(BUILD)/notes_zc.h: upstream/Notes.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ NOTES_ZC

$(BUILD)/globshare_zc.h: upstream/GlobShare.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ GLOBSHARE_ZC

$(BUILD)/life_zc.h: upstream/Life.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LIFE_ZC

$(BUILD)/cartlite_zc.h: upstream/CartLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ CARTLITE_ZC

$(BUILD)/vec2lite_zc.h: upstream/Vec2Lite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ VEC2LITE_ZC

$(BUILD)/angleslite_zc.h: upstream/AnglesLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ANGLESLITE_ZC

$(BUILD)/coslite_zc.h: upstream/CosLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ COSLITE_ZC

$(BUILD)/sqrtlite_zc.h: upstream/SqrtLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ SQRTLITE_ZC

$(BUILD)/arglite_zc.h: upstream/ArgLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ARGLITE_ZC

$(BUILD)/commalite_zc.h: upstream/CommaLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ COMMALITE_ZC

$(BUILD)/plot3lite_zc.h: upstream/Plot3Lite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ PLOT3LITE_ZC

$(BUILD)/tospilite_zc.h: upstream/TosPiLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TOSPILITE_ZC
$(BUILD)/tosutf8lite_zc.h: upstream/TosUtf8Lite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TOSUTF8LITE_ZC

$(BUILD)/colorlite_zc.h: upstream/ColorLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ COLORLITE_ZC

$(BUILD)/turtlelite_zc.h: upstream/TurtleLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TURTLELITE_ZC
$(BUILD)/filllite_zc.h: upstream/FillLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FILLLITE_ZC
$(BUILD)/initlite_zc.h: upstream/InitLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ INITLITE_ZC
$(BUILD)/deflite_zc.h: upstream/DefLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DEFLITE_ZC
$(BUILD)/printlite_zc.h: upstream/PrintLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ PRINTLITE_ZC
$(BUILD)/msglite_zc.h: upstream/MsgLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MSGLITE_ZC
$(BUILD)/menulite_zc.h: upstream/MenuLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MENULITE_ZC
$(BUILD)/findlite_zc.h: upstream/FindLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FINDLITE_ZC
$(BUILD)/fslite_zc.h: upstream/FsLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FSLITE_ZC
$(BUILD)/setuplite_zc.h: upstream/SetupLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ SETUPLITE_ZC
$(BUILD)/ttlite_zc.h: upstream/TtLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TTLITE_ZC
$(BUILD)/buflite_zc.h: upstream/BufLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ BUFLITE_ZC
$(BUILD)/inclite_zc.h: upstream/IncLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ INCLITE_ZC
$(BUILD)/dclite_zc.h: upstream/DcLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DCLITE_ZC
$(BUILD)/linedclite_zc.h: upstream/LineDcLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LINEDCLITE_ZC
$(BUILD)/grflite_zc.h: upstream/GrfLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ GRFLITE_ZC
$(BUILD)/movelite_zc.h: upstream/MoveLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MOVELITE_ZC
$(BUILD)/checkedlite_zc.h: upstream/CheckedLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ CHECKEDLITE_ZC
$(BUILD)/cmplite_zc.h: upstream/CmpLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ CMPLITE_ZC
$(BUILD)/forinclite_zc.h: upstream/ForIncLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FORINCLITE_ZC
$(BUILD)/microlite_zc.h: upstream/MicroLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MICROLITE_ZC
$(BUILD)/movestacklite_zc.h: upstream/MoveStackLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MOVESTACKLITE_ZC
$(BUILD)/endlite_zc.h: upstream/EndLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ENDLITE_ZC
$(BUILD)/drawitlite_zc.h: upstream/DrawItLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DRAWITLITE_ZC
$(BUILD)/latticelite_zc.h: upstream/LatticeLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LATTICELITE_ZC
$(BUILD)/looplite_zc.h: upstream/LoopLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LOOPLITE_ZC
$(BUILD)/demolite_zc.h: upstream/DemoLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DEMOLITE_ZC
$(BUILD)/eventlite_zc.h: upstream/EventLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ EVENTLITE_ZC
$(BUILD)/playlite_zc.h: upstream/PlayLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ PLAYLITE_ZC
$(BUILD)/inputlite_zc.h: upstream/InputLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ INPUTLITE_ZC
$(BUILD)/rightlite_zc.h: upstream/RightLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RIGHTLITE_ZC
$(BUILD)/cursorlite_zc.h: upstream/CursorLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ CURSORLITE_ZC
$(BUILD)/uplite_zc.h: upstream/UpLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ UPLITE_ZC
$(BUILD)/ticklite_zc.h: upstream/TickLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TICKLITE_ZC
$(BUILD)/framelite_zc.h: upstream/FrameLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FRAMELITE_ZC
$(BUILD)/plotdclite_zc.h: upstream/PlotDcLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ PLOTDCLITE_ZC
$(BUILD)/abortlite_zc.h: upstream/AbortLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ABORTLITE_ZC
$(BUILD)/aimmovelite_zc.h: upstream/AimMoveLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ AIMMOVELITE_ZC
$(BUILD)/idlelite_zc.h: upstream/IdleLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ IDLELITE_ZC
$(BUILD)/layerlite_zc.h: upstream/LayerLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LAYERLITE_ZC
$(BUILD)/endslite_zc.h: upstream/EndsLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ENDSLITE_ZC
$(BUILD)/speedlite_zc.h: upstream/SpeedLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ SPEEDLITE_ZC
$(BUILD)/midlite_zc.h: upstream/MidLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MIDLITE_ZC
$(BUILD)/livelite_zc.h: upstream/LiveLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ LIVELITE_ZC
$(BUILD)/accellite_zc.h: upstream/AccelLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ACCELLITE_ZC
$(BUILD)/restartlite_zc.h: upstream/RestartLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RESTARTLITE_ZC
$(BUILD)/widthlite_zc.h: upstream/WidthLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ WIDTHLITE_ZC
$(BUILD)/bothcolorlite_zc.h: upstream/BothColorLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ BOTHCOLORLITE_ZC
$(BUILD)/menufulllite_zc.h: upstream/MenuFullLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MENUFULLLITE_ZC
$(BUILD)/menubiglite_zc.h: upstream/MenuBigLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MENUBIGLITE_ZC
$(BUILD)/trylite_zc.h: upstream/TryLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ TRYLITE_ZC
$(BUILD)/stepcountlite_zc.h: upstream/StepCountLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ STEPCOUNTLITE_ZC
$(BUILD)/anglesfulllite_zc.h: upstream/AnglesFullLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ ANGLESFULLLITE_ZC
$(BUILD)/braceangleslite_zc.h: upstream/BraceAnglesLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ BRACEANGLESLITE_ZC
$(BUILD)/bracepilite_zc.h: upstream/BracePiLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ BRACEPILITE_ZC
$(BUILD)/setmenulite_zc.h: upstream/SetMenuLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ SETMENULITE_ZC
$(BUILD)/nearlatticelite_zc.h: upstream/NearLatticeLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ NEARLATTICELITE_ZC
$(BUILD)/f64iflite_zc.h: upstream/F64IfLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ F64IFLITE_ZC
$(BUILD)/wraplatticelite_zc.h: upstream/WrapLatticeLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ WRAPLATTICELITE_ZC
$(BUILD)/menulooplite_zc.h: upstream/MenuLoopLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MENULOOPLITE_ZC
$(BUILD)/idxalllite_zc.h: upstream/IdxAllLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ IDXALLLITE_ZC
$(BUILD)/disklat_zc.h: upstream/DiskLat.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DISKLAT_ZC
$(BUILD)/stocklat_zc.h: upstream/StockLat.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ STOCKLAT_ZC
$(BUILD)/depthbuflite_zc.h: upstream/DepthBufLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DEPTHBUFLITE_ZC
$(BUILD)/depthrstlite_zc.h: upstream/DepthRstLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DEPTHRSTLITE_ZC
$(BUILD)/depthplotlite_zc.h: upstream/DepthPlotLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DEPTHPLOTLITE_ZC
$(BUILD)/depthlinelite_zc.h: upstream/DepthLineLite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DEPTHLINELITE_ZC

$(BUILD)/ramblk_zc.h: upstream/RamBlk.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RAMBLK_ZC

$(BUILD)/namefile_zc.h: upstream/NameFile.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ NAMEFILE_ZC

$(BUILD)/dirlook_zc.h: upstream/DirLook.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DIRLOOK_ZC

$(BUILD)/dirdel_zc.h: upstream/DirDel.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ DIRDEL_ZC

$(BUILD)/fopen_zc.h: upstream/FOpen.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FOPEN_ZC

$(BUILD)/fwrite_zc.h: upstream/FWrite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ FWRITE_ZC

$(BUILD)/multiblk_zc.h: upstream/MultiBlk.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ MULTIBLK_ZC

$(BUILD)/redsea_zc.h: upstream/RedSea.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ REDSEA_ZC

$(BUILD)/rsroot_zc.h: upstream/RSRoot.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSROOT_ZC

$(BUILD)/rsfile_zc.h: upstream/RSFile.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSFILE_ZC

$(BUILD)/rsalloc_zc.h: upstream/RSAlloc.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSALLOC_ZC

$(BUILD)/rsfree_zc.h: upstream/RSFree.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSFREE_ZC

$(BUILD)/rsmulti_zc.h: upstream/RSMulti.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSMULTI_ZC

$(BUILD)/rscfile_zc.h: upstream/RSCFile.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSCFILE_ZC

$(BUILD)/rscwrite_zc.h: upstream/RSCWrite.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSCWRITE_ZC

$(BUILD)/rscseek_zc.h: upstream/RSCSeek.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSCSEEK_ZC

$(BUILD)/rsclib_combined.ZC: upstream/lib/RedSeaCFile.ZC upstream/RSCLib.ZC | $(BUILD)
	cat upstream/lib/RedSeaCFile.ZC upstream/RSCLib.ZC > $@

$(BUILD)/rsclib_zc.h: $(BUILD)/rsclib_combined.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSCLIB_ZC

$(BUILD)/rspersist_combined.ZC: upstream/lib/RedSeaCFile.ZC upstream/RSCPersist.ZC | $(BUILD)
	cat upstream/lib/RedSeaCFile.ZC upstream/RSCPersist.ZC > $@

$(BUILD)/rspersist_zc.h: $(BUILD)/rspersist_combined.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RSCPERSIST_ZC

$(BUILD)/runzc_combined.ZC: upstream/lib/RedSeaCFile.ZC upstream/RunZC.ZC | $(BUILD)
	cat upstream/lib/RedSeaCFile.ZC upstream/RunZC.ZC > $@

$(BUILD)/runzc_zc.h: $(BUILD)/runzc_combined.ZC scripts/embed-zc.py | $(BUILD)
	python3 scripts/embed-zc.py $< $@ RUNZC_ZC

$(BUILD)/hc_f64math.o: src/hc_f64math.c | $(BUILD)
	$(CLANG) $(CFLAGS_F64MATH) -c src/hc_f64math.c -o $@

$(BUILD)/vectors.o: src/vectors.S | $(BUILD)
	$(CLANG) $(CFLAGS_KERNEL) -c src/vectors.S -o $@

$(BOOT): $(BOOT_OBJS) src/linker-booter.ld
	$(CLANG) $(CFLAGS) $(LDFLAGS_BOOT) $(BOOT_OBJS) -o $@

$(KERNEL): $(KERNEL_OBJS) src/linker-kernel.ld
	$(CLANG) $(CFLAGS_KERNEL) $(LDFLAGS_KERNEL) $(KERNEL_OBJS) -o $@

# ---- Pi 4B diagnostic boot (distinct from QEMU virt) ----
$(BUILD)/zealbooter-pi.o: src/zealbooter.c src/lz4_archive.h src/lz4_block.h src/handoff.h src/elf64.h src/plat_pi4.h src/pi4_pcie_fdt.h src/pi4_dma.h src/mmio_map.h src/linker-booter.ld | $(BUILD)
	$(CLANG) $(CFLAGS) $(CFLAGS_PI) -c src/zealbooter.c -o $@

$(BUILD)/kernel_stub-pi.o: src/kernel_stub.c src/zc/runtime.h Makefile src/handoff.h src/plat_pi4.h src/hc_ir.h src/hc_front.h src/a64_emit.h src/fb_font.h src/virtio_kbd.h src/virtio_tablet.h src/virtio_blk.h src/virtio_net.h src/virtio_snd.h src/usb_input.h src/usb_xhci.h src/usb_hid.h src/usb_platform.h src/zc_source_store.h src/zc_source_editor.h src/disk_layout.h src/mmio_map.h $(BUILD)/netofdots_zc.h $(BUILD)/lines_zc.h $(BUILD)/minigr_zc.h $(BUILD)/memsort_zc.h $(BUILD)/peekplot_zc.h $(BUILD)/offbmp_zc.h $(BUILD)/heapstr_zc.h $(BUILD)/catfmt_zc.h $(BUILD)/heapque_zc.h $(BUILD)/jobque_zc.h $(BUILD)/jobrun_zc.h $(BUILD)/taskspawn_zc.h $(BUILD)/popup_zc.h $(BUILD)/doclite_zc.h $(BUILD)/doclib_zc.h $(BUILD)/notes_zc.h $(BUILD)/globshare_zc.h $(BUILD)/life_zc.h $(BUILD)/cartlite_zc.h $(BUILD)/vec2lite_zc.h $(BUILD)/angleslite_zc.h $(BUILD)/coslite_zc.h $(BUILD)/sqrtlite_zc.h $(BUILD)/arglite_zc.h $(BUILD)/commalite_zc.h $(BUILD)/colorlite_zc.h $(BUILD)/plot3lite_zc.h $(BUILD)/tospilite_zc.h $(BUILD)/tosutf8lite_zc.h $(BUILD)/colorlite_zc.h $(BUILD)/turtlelite_zc.h $(BUILD)/filllite_zc.h $(BUILD)/initlite_zc.h $(BUILD)/deflite_zc.h $(BUILD)/printlite_zc.h $(BUILD)/msglite_zc.h $(BUILD)/menulite_zc.h $(BUILD)/findlite_zc.h $(BUILD)/fslite_zc.h $(BUILD)/setuplite_zc.h $(BUILD)/ttlite_zc.h $(BUILD)/buflite_zc.h $(BUILD)/inclite_zc.h $(BUILD)/dclite_zc.h $(BUILD)/linedclite_zc.h $(BUILD)/grflite_zc.h $(BUILD)/movelite_zc.h $(BUILD)/checkedlite_zc.h $(BUILD)/cmplite_zc.h $(BUILD)/forinclite_zc.h $(BUILD)/microlite_zc.h $(BUILD)/movestacklite_zc.h $(BUILD)/endlite_zc.h $(BUILD)/drawitlite_zc.h $(BUILD)/latticelite_zc.h $(BUILD)/looplite_zc.h $(BUILD)/demolite_zc.h $(BUILD)/eventlite_zc.h $(BUILD)/playlite_zc.h $(BUILD)/inputlite_zc.h $(BUILD)/rightlite_zc.h $(BUILD)/cursorlite_zc.h $(BUILD)/uplite_zc.h $(BUILD)/ticklite_zc.h $(BUILD)/framelite_zc.h $(BUILD)/plotdclite_zc.h $(BUILD)/abortlite_zc.h $(BUILD)/aimmovelite_zc.h $(BUILD)/idlelite_zc.h $(BUILD)/layerlite_zc.h $(BUILD)/endslite_zc.h $(BUILD)/speedlite_zc.h $(BUILD)/midlite_zc.h $(BUILD)/livelite_zc.h $(BUILD)/accellite_zc.h $(BUILD)/restartlite_zc.h $(BUILD)/widthlite_zc.h $(BUILD)/bothcolorlite_zc.h $(BUILD)/menufulllite_zc.h $(BUILD)/menubiglite_zc.h $(BUILD)/trylite_zc.h $(BUILD)/stepcountlite_zc.h $(BUILD)/anglesfulllite_zc.h $(BUILD)/braceangleslite_zc.h $(BUILD)/setmenulite_zc.h $(BUILD)/nearlatticelite_zc.h $(BUILD)/f64iflite_zc.h $(BUILD)/wraplatticelite_zc.h $(BUILD)/menulooplite_zc.h $(BUILD)/idxalllite_zc.h $(BUILD)/disklat_zc.h $(BUILD)/stocklat_zc.h $(BUILD)/depthbuflite_zc.h $(BUILD)/depthrstlite_zc.h $(BUILD)/depthplotlite_zc.h $(BUILD)/depthlinelite_zc.h $(BUILD)/ramblk_zc.h $(BUILD)/namefile_zc.h $(BUILD)/dirlook_zc.h $(BUILD)/dirdel_zc.h $(BUILD)/fopen_zc.h $(BUILD)/fwrite_zc.h $(BUILD)/multiblk_zc.h $(BUILD)/redsea_zc.h $(BUILD)/rsroot_zc.h $(BUILD)/rsfile_zc.h $(BUILD)/rsalloc_zc.h $(BUILD)/rsfree_zc.h $(BUILD)/rsmulti_zc.h $(BUILD)/rscfile_zc.h $(BUILD)/rscwrite_zc.h $(BUILD)/rscseek_zc.h $(BUILD)/rsclib_zc.h $(BUILD)/rspersist_zc.h $(BUILD)/runzc_zc.h | $(BUILD)
	$(CLANG) $(CFLAGS_KERNEL_PI) $(CFLAGS_PI) -I$(BUILD) -c src/kernel_stub.c -o $@

$(BUILD)/kernel_stub-pi.o: src/pi4_dma_probe.h src/pi4_xhci_probe.h src/pi4_xhci_dma_probe.h src/pi4_xhci_dma_alias.h

$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: src/pi4_audio.h src/pi4_sdhci_core.h
$(BUILD)/kernel_stub-pi-desktop.o: src/pi4_sdhci_card.h src/pi4_sdhci_probe.h src/pi4_sd_install.h
$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: src/block_device.h src/block_partition.h
$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: src/block_range.h
$(BUILD)/kernel_stub-pi-desktop.o: src/pi4_hdmi_audio.inc src/pi4_audio_policy.h

$(BOOT_PI): $(BUILD)/zealbooter-pi.o src/linker-booter.ld
	$(CLANG) $(CFLAGS) $(CFLAGS_PI) $(LDFLAGS_BOOT) $(BUILD)/zealbooter-pi.o -o $@

$(KERNEL_PI): $(BUILD)/kernel_stub-pi.o $(BUILD)/hc_f64math.o $(BUILD)/vectors.o src/linker-kernel.ld
	$(CLANG) $(CFLAGS_KERNEL_PI) $(CFLAGS_PI) $(LDFLAGS_KERNEL) $(BUILD)/kernel_stub-pi.o $(BUILD)/hc_f64math.o $(BUILD)/vectors.o -o $@

pi-diag: $(BOOT_PI) $(KERNEL_PI)

# Full native runtime on the accepted Pi hardware path. Depending on the Pi
# diagnostic object also retains its generated-source/header prerequisites.
$(BUILD)/kernel_stub-pi.o: src/virtio_kbd_queue.h
$(BUILD)/kernel_stub-pi-desktop.o: src/kernel_stub.c $(BUILD)/kernel_stub-pi.o src/virtio_snd.h src/usb_input.h src/zc/runtime.h src/pi4_desktop_fb.h Makefile
	$(CLANG) $(CFLAGS_KERNEL_PI) $(CFLAGS_PI_DESKTOP) -I$(BUILD) -c src/kernel_stub.c -o $@

$(KERNEL_PI_DESKTOP): $(BUILD)/kernel_stub-pi-desktop.o $(BUILD)/hc_f64math.o $(BUILD)/vectors.o $(ZC_OBJS) src/linker-kernel.ld
	$(CLANG) $(CFLAGS_KERNEL_PI) $(CFLAGS_PI_DESKTOP) $(LDFLAGS_KERNEL) $(BUILD)/kernel_stub-pi-desktop.o $(BUILD)/hc_f64math.o $(BUILD)/vectors.o $(ZC_OBJS) -o $@

.PHONY: pi-desktop pi-desktop-sd check-pi-desktop-image
pi-desktop: $(BOOT_PI) $(KERNEL_PI_DESKTOP) $(BUILD)/sources.tar

pi-desktop-sd: pi-desktop pi-diag esp
	./scripts/pi-desktop-stage.sh

PI_FIRMWARE_ROOT ?=
PI_IMAGE ?= $(BUILD)/zealos-pi4b.img
PI_IMAGE_SIZE_MIB ?= 8192
.PHONY: pi-image
pi-image: pi-desktop-sd
	@test -n "$(strip $(PI_FIRMWARE_ROOT))" || { echo 'Set PI_FIRMWARE_ROOT to a copied pftf/RPi4 boot-volume directory.'; exit 2; }
	python3 scripts/build-pi-image.py --firmware-root "$(PI_FIRMWARE_ROOT)" --payload "$(BUILD)/pi-desktop-esp" --output "$(PI_IMAGE)" --size-mib "$(PI_IMAGE_SIZE_MIB)"

check-pi-desktop-image: pi-desktop-sd

PI_USB_IMAGE ?= $(BUILD)/zealos-pi4b-usb.img
.PHONY: pi-usb-image
pi-usb-image: pi-desktop-sd
	@test -n "$(strip $(PI_FIRMWARE_ROOT))" || { echo 'Set PI_FIRMWARE_ROOT to a copied pftf/RPi4 boot-volume directory.'; exit 2; }
	python3 scripts/build-pi-image.py --usb-installer --firmware-root "$(PI_FIRMWARE_ROOT)" --payload "$(BUILD)/pi-desktop-esp" --output "$(PI_USB_IMAGE)" --size-mib 513 --force

# UEFI CD image (Limine-recommended aarch64 path)
ISO_BOOT_ARGS ?=
INSTALL_IMAGE ?= $(BUILD)/install.img
ISO_ROOT = $(BUILD)/iso_root$(if $(ISO_BOOT_ARGS),-diagnostics)
DIAGNOSTIC_ISO := $(BUILD)/zealos-aarch64-diagnostics.iso
.PHONY: iso-diagnostics
iso-diagnostics:
	$(MAKE) iso ISO=$(DIAGNOSTIC_ISO) ISO_BOOT_ARGS=zeal.diagnostics=1 \
		DISK_IMG=$(BUILD)/diagnostics-disk.img INSTALL_IMAGE=$(BUILD)/diagnostics-install.img

$(BUILD)/upgrade-sources.lz4: $(BUILD)/sources.tar scripts/lz4-source-archive.py
	python3 scripts/lz4-source-archive.py $(BUILD)/sources.tar $@

iso: $(INSTALL_IMAGE) $(BUILD)/upgrade-sources.lz4 esp/limine-iso.conf
	rm -rf $(ISO_ROOT)
	mkdir -p $(ISO_ROOT)/boot/limine $(ISO_ROOT)/EFI/BOOT
	cp -f $(BOOT) $(ISO_ROOT)/boot/zealbooter.elf
	cp -f $(KERNEL) $(ISO_ROOT)/boot/kernel.elf
	cp -f $(DEMO_BC) $(ISO_ROOT)/boot/demo.hcbc
	cp -f $(BUILD)/sources.tar $(ISO_ROOT)/boot/
	cp -f $(INSTALL_IMAGE) $(ISO_ROOT)/boot/install.img
	cp -f $(BUILD)/upgrade-sources.lz4 $(ISO_ROOT)/boot/
	cp -f esp/limine-iso.conf $(ISO_ROOT)/boot/limine/limine.conf
	$(if $(ISO_BOOT_ARGS),printf "    cmdline: %s\n" "$(ISO_BOOT_ARGS)" >> $(ISO_ROOT)/boot/limine/limine.conf,)
	cp -f $(LIMINE_BIN)/limine-uefi-cd.bin $(ISO_ROOT)/boot/limine/
	cp -f $(LIMINE_BIN)/BOOTAA64.EFI $(ISO_ROOT)/EFI/BOOT/
	xorriso -as mkisofs -R -r -J \
		-hfsplus -apm-block-size 2048 \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_ROOT) -o $(ISO)
	@echo "ISO: $(ISO)"

$(INSTALL_IMAGE): esp scripts/build-install-image.py | $(BUILD)
	python3 scripts/build-install-image.py $(DISK_IMG) $@

$(ESP_FAT): $(BOOT) $(KERNEL) $(DEMO_BC) $(BUILD)/sources.tar $(ESP_DIR)/limine.conf | $(BUILD)
	mkdir -p $(ESP_DIR)/EFI/BOOT $(ESP_DIR)/boot
	cp -f $(LIMINE_BIN)/BOOTAA64.EFI $(ESP_DIR)/EFI/BOOT/BOOTAA64.EFI
	cp -f $(BOOT) $(ESP_DIR)/boot/zealbooter.elf
	cp -f $(KERNEL) $(ESP_DIR)/boot/kernel.elf
	rm -f $(ESP_FAT)
	truncate -s $$(($(ESP_SECTORS)*512)) $(ESP_FAT)
	mformat -i $(ESP_FAT) -F -v ZEALAA64 ::
	mmd -i $(ESP_FAT) ::/EFI ::/EFI/BOOT ::/boot
	mcopy -i $(ESP_FAT) $(ESP_DIR)/EFI/BOOT/BOOTAA64.EFI ::/EFI/BOOT/
	mcopy -i $(ESP_FAT) $(ESP_DIR)/boot/zealbooter.elf ::/boot/
	mcopy -i $(ESP_FAT) $(ESP_DIR)/boot/kernel.elf ::/boot/
	mcopy -i $(ESP_FAT) $(DEMO_BC) ::/boot/
	mcopy -i $(ESP_FAT) $(BUILD)/sources.tar ::/boot/
	mcopy -i $(ESP_FAT) $(ESP_DIR)/limine.conf ::/limine.conf

esp: $(ESP_FAT)
	rm -f $(DISK_IMG)
	truncate -s $$(($(DISK_SECTS)*512)) $(DISK_IMG)
	$(SGDISK) -o $(DISK_IMG)
	$(SGDISK) -n 1:$(ESP_START_SECTOR):$(ESP_END_SECTOR) -t 1:ef00 -c 1:'EFI System' $(DISK_IMG)
	$(SGDISK) -a 1 -n 2:$(SRC_LBA_BASE):$(SRC_END_SECTOR) -t 2:8300 -c 2:'ZealOS Source' $(DISK_IMG)
	$(SGDISK) -a 1 -n 3:$(SRC_SHADOW_LBA):$(SRC_SHADOW_END) -t 3:8300 -c 3:'ZealOS Source Shadow' $(DISK_IMG)
	dd if=$(ESP_FAT) of=$(DISK_IMG) bs=512 seek=$(ESP_START_SECTOR) conv=notrunc status=none
	python3 scripts/source-volume.py seed $(DISK_IMG) $(BUILD)/sources.tar
	@echo "GPT disk: $(DISK_IMG) (ESP $(ESP_START_SECTOR)-$(ESP_END_SECTOR), RedSea LBA $(RS_LBA_BASE)+$(RS_SECTS), Source banks $(SRC_LBA_BASE)+$(SRC_SECTS) and $(SRC_SHADOW_LBA)+$(SRC_SHADOW_SECTS))"

$(FW_VARS): | $(BUILD)
	cp -f $(FW_VARS_IN) $(FW_VARS)

QEMU_FW = \
	-drive if=pflash,unit=0,format=raw,file=$(FW_CODE),readonly=on \
	-drive if=pflash,unit=1,format=raw,file=$(FW_VARS)

# Match Makefile run-iso / run-serial (canonical virt HW).
QEMU_VIRT = -machine virt,accel=hvf,gic-version=3 -cpu host -m 1024 \
	-device ramfb \
	-device virtio-keyboard-device \
	-device virtio-tablet-device \
	-netdev user,id=net0 \
	-device virtio-net-pci,netdev=net0,disable-legacy=on

# Persistent RedSea image (64KiB = 128 sectors). Created once; guest writes survive.
$(RS_IMG): | $(BUILD)
	truncate -s 64K $@

QEMU_RS = -drive if=none,file=$(RS_IMG),format=raw,id=rs0 \
	-device virtio-blk-device,drive=rs0

run-iso: iso $(FW_VARS) $(RS_IMG)
	$(QEMU) $(QEMU_VIRT) \
		$(QEMU_FW) \
		$(QEMU_RS) \
		-drive if=none,file=$(ISO),id=cd0,media=cdrom,readonly=on \
		-device virtio-scsi-pci,id=scsi0 \
		-device scsi-cd,drive=cd0,bootindex=0 \
		-serial stdio -display cocoa \
		-name zealos-aarch64-hello

run-serial: iso $(FW_VARS) $(RS_IMG)
	$(QEMU) $(QEMU_VIRT) \
		$(QEMU_FW) \
		$(QEMU_RS) \
		-drive if=none,file=$(ISO),id=cd0,media=cdrom,readonly=on \
		-device virtio-scsi-pci,id=scsi0 \
		-device scsi-cd,drive=cd0,bootindex=0 \
		-serial stdio -display none \
		-name zealos-aarch64-hello

# Boot until "hc IR OK"; fail make if jit_smoke reported FAIL (no shell hang).
check-page-tables: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Wno-unused-function tests/mmio_map_test.c -o $(BUILD)/mmio-map-test
	$(BUILD)/mmio-map-test

.PHONY: check-memory-map-compat
check-memory-map-compat: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/memory_map_compat_test.c -o $(BUILD)/memory-map-compat-test
	$(BUILD)/memory-map-compat-test

check-pi4-pcie-fdt: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -fsanitize=address,undefined tests/pi4_pcie_fdt_test.c -o $(BUILD)/pi4-pcie-fdt-test
	$(BUILD)/pi4-pcie-fdt-test

check-pi4-pcie-cfg: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/pi4_pcie_cfg_test.c -o $(BUILD)/pi4-pcie-cfg-test
	$(BUILD)/pi4-pcie-cfg-test

.PHONY: check-pi4-dma
check-pi4-dma: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/pi4_dma_test.c -o $(BUILD)/pi4-dma-test
	$(BUILD)/pi4-dma-test

.PHONY: check-aiwn-hash-remove
check-aiwn-hash-remove: | $(BUILD)
	$(HOST_CC) -std=c11 -D_POSIX_C_SOURCE=200809L -DAIWN_BOOTSTRAP -Wall -Wextra -Werror -fsanitize=address,undefined -Ithird_party/aiwnios/c tests/aiwn_hash_remove_test.c third_party/aiwnios/c/hash.c -o $(BUILD)/aiwn-hash-remove-test
	$(BUILD)/aiwn-hash-remove-test

.PHONY: check-pi4-xhci-dma
check-pi4-xhci-dma: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/pi4_xhci_dma_test.c -o $(BUILD)/pi4-xhci-dma-test
	$(BUILD)/pi4-xhci-dma-test

check-pi4-xhci-probe: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/pi4_xhci_probe_test.c -o $(BUILD)/pi4-xhci-probe-test
	$(BUILD)/pi4-xhci-probe-test

check-pi4-fat32: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/pi4_fat32_test.c -o $(BUILD)/pi4-fat32-test
	$(BUILD)/pi4-fat32-test

.PHONY: check-pi4-fat32
.PHONY: check-pi4-keyboard
check-pi4-keyboard: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/pi4_usb_keyboard_test.c -o $(BUILD)/pi4-usb-keyboard-test
	$(BUILD)/pi4-usb-keyboard-test

.PHONY: check-pi4-mouse
check-pi4-mouse: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/pi4_usb_mouse_test.c -o $(BUILD)/pi4-usb-mouse-test
	$(BUILD)/pi4-usb-mouse-test

.PHONY: check-pi4-usb-bus
check-pi4-usb-bus: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/pi4_usb_bus_test.c -o $(BUILD)/pi4-usb-bus-test
	$(BUILD)/pi4-usb-bus-test

.PHONY: check-pi4-desktop-fb
check-pi4-desktop-fb: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/pi4_desktop_fb_test.c -o $(BUILD)/pi4-desktop-fb-test
	$(BUILD)/pi4-desktop-fb-test

.PHONY: check-pi4-hdmi-audio
check-pi4-hdmi-audio: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(ROOT)/src tests/pi4_hdmi_audio_policy.c -o $(BUILD)/pi4-hdmi-audio-policy
	$(BUILD)/pi4-hdmi-audio-policy

.PHONY: check-virtio-kbd-queue
check-virtio-kbd-queue: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror tests/virtio_kbd_queue_test.c -o $(BUILD)/virtio-kbd-queue-test
	$(BUILD)/virtio-kbd-queue-test

.PHONY: check-block-range
check-block-range: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(ROOT)/src tests/block_range_test.c -o $(BUILD)/block-range-test
	$(BUILD)/block-range-test

.PHONY: check-block-partition
check-block-partition: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(ROOT)/src tests/block_partition_test.c -o $(BUILD)/block-partition-test
	$(BUILD)/block-partition-test

.PHONY: check-block-device
check-block-device: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined -I$(ROOT)/src tests/block_device_test.c -o $(BUILD)/block-device-test
	$(BUILD)/block-device-test

.PHONY: check-pi4-sdhci-core
check-pi4-sdhci-core: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(ROOT)/src tests/pi4_sdhci_core_test.c -o $(BUILD)/pi4-sdhci-core-test
	$(BUILD)/pi4-sdhci-core-test

.PHONY: check-pi4-sdhci-card
check-pi4-sdhci-card: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(ROOT)/src tests/pi4_sdhci_card_test.c -o $(BUILD)/pi4-sdhci-card-test
	$(BUILD)/pi4-sdhci-card-test

check-pi4-platform: check-pi4-pcie-fdt check-pi4-pcie-cfg check-pi4-dma check-pi4-xhci-probe check-pi4-xhci-dma check-pi4-fat32 check-pi4-keyboard check-pi4-mouse check-pi4-usb-bus check-pi4-desktop-fb check-pi4-hdmi-audio check-block-partition check-block-device check-pi4-sdhci-core check-pi4-sdhci-card

.PHONY: check-usb-hid check-usb-route check-usb-input check-usb-topology
check-usb-hid: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -fsanitize=address,undefined tests/usb_hid_test.c -o $(BUILD)/usb-hid-test
	$(BUILD)/usb-hid-test

.PHONY: check-lattice-controls
check-lattice-controls: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --usb-input nec --probe-lattice-controls

check-usb-route: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/usb_route_test.c -o $(BUILD)/usb-route-test
	$(BUILD)/usb-route-test

check-usb-input: check-usb-hid check-usb-route check-upstream esp
	python3 scripts/check-compat.py --usb-input nec --probe-gui-workflow
	python3 scripts/check-compat.py --usb-input qemu
	python3 scripts/check-compat.py --usb-input nec --usb-pointer mouse
	python3 scripts/check-compat.py --usb-input nec --usb-with-virtio

check-usb-topology: check-usb-hid check-upstream esp
	python3 scripts/check-compat.py --usb-input nec --usb-with-virtio --usb-hotplug
	python3 scripts/check-compat.py --usb-input nec --usb-with-virtio --usb-hubs 2 --usb-hotplug --probe-gui-workflow
	python3 scripts/check-compat.py --usb-input qemu --usb-hubs 5 --usb-hotplug

check-serial: check-page-tables iso-diagnostics $(FW_VARS) $(RS_IMG)
	@rm -f $(BUILD)/check-serial.log
	@( $(QEMU) $(QEMU_VIRT) \
		$(QEMU_FW) \
		$(QEMU_RS) \
		-drive if=none,file=$(DIAGNOSTIC_ISO),id=cd0,media=cdrom,readonly=on \
		-device virtio-scsi-pci,id=scsi0 \
		-device scsi-cd,drive=cd0,bootindex=0 \
		-serial stdio -display none \
		-name zealos-aarch64-check \
		> $(BUILD)/check-serial.log 2>&1 & echo $$! > $(BUILD)/check-serial.pid )
	@i=0; \
	while [ $$i -lt 90 ]; do \
	  if grep -q 'hc IR OK (front+host)' $(BUILD)/check-serial.log 2>/dev/null; then \
	    kill `cat $(BUILD)/check-serial.pid` 2>/dev/null || true; \
	    wait `cat $(BUILD)/check-serial.pid` 2>/dev/null || true; \
	    if grep -E 'hc IR FAIL|Upstream .* FAIL|Front .* FAIL' $(BUILD)/check-serial.log; then \
	      echo 'check-serial: FAIL lines present'; exit 1; \
	    fi; \
	    echo 'check-serial: hc IR OK'; \
	    exit 0; \
	  fi; \
	  if grep -q 'hc IR FAIL' $(BUILD)/check-serial.log 2>/dev/null; then \
	    kill `cat $(BUILD)/check-serial.pid` 2>/dev/null || true; \
	    wait `cat $(BUILD)/check-serial.pid` 2>/dev/null || true; \
	    echo 'check-serial: hc IR FAIL'; \
	    grep -E 'FAIL|MsgMask|LoopLite|InputLite' $(BUILD)/check-serial.log | tail -20; \
	    exit 1; \
	  fi; \
	  sleep 1; \
	  i=$$((i+1)); \
	done; \
	kill `cat $(BUILD)/check-serial.pid` 2>/dev/null || true; \
	echo 'check-serial: timeout'; tail -40 $(BUILD)/check-serial.log; exit 1

# Exercise real task/window and control drawing against the UTM PCI machine.
check-window-buttons: esp
	python3 scripts/check-compat.py --pci --probe-window-buttons

# Check the bounded source sprite arrow symmetry path against framebuffer pixels.
check-sprite-arrow-symmetry: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-sprite-arrow-symmetry

# Verify upstream DocEd's asynchronous PopUpEd source-launch path.
check-doced-popup: esp
	python3 scripts/check-compat.py --pci --probe-module /System/DolDoc/DocEd.ZC

# Verify upstream DocFile reads and persistent writes through the source volume.
check-docfile-persistence: esp
	python3 scripts/check-compat.py --pci --probe-module /System/DolDoc/DocFile.ZC

# Upstream application state and task-local source-volume directories.
.PHONY: check-task-settings
check-task-settings: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-task-settings

# Stock Kernel/KDataTypes FIFO constructors and ring operations on ARM64.
.PHONY: check-fifo-runtime
check-fifo-runtime: check-upstream esp
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/FifoBridge.ZC --probe-source-call FifoBridgeChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockGodCompile.ZC

# Source-directory contexts used by upstream DocFile / DocLink applications.
.PHONY: check-source-context
check-source-context: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-source-context

# Pinned modules that compile only after stock load-order dependencies exist.
.PHONY: check-stock-module-context
check-stock-module-context: check-upstream esp check-stock-storage-context check-stock-devinfo-context check-stock-graphics-context check-stock-doldoc-context check-stock-x86-backend-context check-stock-startos-context check-stock-home-context
	FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-extern-data-late-bind.log python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/ExternDataLateBind.ZC --probe-source-call ExternDataLateBindChecks
	FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-stock-rbp-get-numeric-intrinsic.log python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockRbpGetNumericIntrinsic.ZC --probe-source-call StockRbpGetNumericIntrinsicChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/LeadingCommaStatement.ZC --probe-source-call LeadingCommaStatementChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockMemoryMap.ZC --probe-source-call StockMemoryMapChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockMergeCompile.ZC --probe-source-call StockMergeCompileChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockConversionScriptCompile.ZC --probe-source-call StockConversionScriptCompileChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockSpriteSideBarCompile.ZC --probe-source-call StockSpriteSideBarCompileChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockGodCompile.ZC
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockGodDocCompile.ZC
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/HashEntrySizeBridge.ZC --probe-source-call HashEntrySizeBridgeChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/StockPciRead.ZC --probe-source-call StockPciReadChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/LexPushRestore.ZC --probe-source-call LexPushRestoreChecks
	python3 scripts/check-compat.py --pci --quick --probe-module /System/DolDoc/DocRecalc.ZC
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/LexFirstRemove.ZC --probe-source-call LexFirstRemoveChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-exefile --probe-source tests/compat/StockConversionChecks.ZC --probe-source-call StockConversionChecks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-exefile --probe-source tests/compat/StockVec3Checks.ZC --probe-source-call StockVec3Checks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-exefile --probe-source tests/compat/StockVec4Checks.ZC --probe-source-call StockVec4Checks
	python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-exefile --probe-source tests/compat/StockMat4Checks.ZC --probe-source-call StockMat4Checks

# MakeHome loads the boot helpers and MakeUtils before its user wrappers.
.PHONY: check-stock-home-context
check-stock-home-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-demo-system-context --demo-system-module /System/Boot/MakeBoot.ZC --demo-system-module /System/Utils/Find.ZC --demo-system-path /HomeWrappers.ZC --demo-system-path /HomeKeyPlugIns.ZC
	python3 -c 'import json; report=json.load(open("build/source-context-catalog-modules-targeted.json")); assert report["total"] == report["compiled"] == 2, report["sources"]'

# Verify the stock block-device mount module with its parent DiskPart loaded.
.PHONY: check-stock-storage-context
check-stock-storage-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-demo-system-context --demo-system-module /System/BlkDev/DiskPart.ZC --demo-system-path /System/BlkDev/Mount.ZC

# Verify the stock DevInfo module after its MakeSystem PCI lookup dependency.
.PHONY: check-stock-devinfo-context
check-stock-devinfo-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-demo-system-context --demo-system-module /System/Externs.ZC --demo-system-module /System/PCILookUpSingle.ZC --demo-system-path /System/DevInfo.ZC

# Pinned MakeGr dependency prefix needed before GrSpritePlot references
# GrTextBox3. Keep this in stock include order for a meaningful context test.
STOCK_GR_CONTEXT_MODULES := \
	/Kernel/KernelC.HH \
	/Kernel/KMathB.ZC \
	/System/Externs.ZC \
	/System/Math/MathODE.ZC \
	/System/Gr/GrInitA.ZC \
	/System/Gr/Gr.HH \
	/System/Gr/GrExterns.ZC \
	/System/Gr/GrGlobals.ZC \
	/System/Gr/GrTextBase.ZC \
	/System/Gr/GrPalette.ZC \
	/System/Gr/GrDC.ZC \
	/System/Gr/GrInitB.ZC \
	/System/Gr/GrMath.ZC \
	/System/Gr/GrBitMap.ZC \
	/System/Gr/GrPrimatives.ZC \
	/System/Gr/GrComposites.ZC \
	/System/Gr/SpriteNew.ZC
.PHONY: check-stock-graphics-context
check-stock-graphics-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-demo-system-context $(foreach module,$(STOCK_GR_CONTEXT_MODULES),--demo-system-module $(module)) --demo-system-path /System/Gr/GrSpritePlot.ZC --demo-system-path /System/Gr/SpriteCode.ZC --demo-system-path /System/Gr/SpriteSideBar.ZC

# Embedded quoted DolDoc links and top-level $TR/$ID records are accepted
# by the compiler lexer without changing the preserved string contents.
.PHONY: check-doldoc-lexer
check-doldoc-lexer: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-doldoc-quoted-string.log python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/DolDocQuotedLinkString.ZC --probe-source-call DolDocQuotedLinkStringChecks

# DocCodeTools consumes keyword IDs defined by CompilerA.HH in StartOS order.
.PHONY: check-stock-doldoc-context
check-stock-doldoc-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-demo-system-context --demo-system-module /Compiler/CompilerA.HH --demo-system-path /System/DolDoc/DocCodeTools.ZC --demo-system-path /System/DolDoc/MakeDoc.ZC

# Classify isolated x86 backend source diagnostics using the pinned compiler
# declaration/optimizer context up through BackLib. BackFA contains x86 asm
# templates that cannot be loaded by the ARM64 guest, so BackB remains an
# expected incomplete-context result instead of being called a compiler bug.
.PHONY: check-stock-x86-backend-context
check-stock-x86-backend-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-demo-system-context --demo-system-module /Compiler/CompilerA.HH --demo-system-module /Compiler/CompilerB.HH --demo-system-module /Compiler/CExterns.ZC --demo-system-module /Compiler/CInit.ZC --demo-system-module /Compiler/CExcept.ZC --demo-system-module /Compiler/ParseLib.ZC --demo-system-module /Compiler/OptLib.ZC --demo-system-module /Compiler/BackLib.ZC --demo-system-path /Compiler/BackA.ZC --demo-system-path /Compiler/BackB.ZC --demo-system-path /Compiler/BackC.ZC

.PHONY: check-stock-startup-headers
check-stock-startup-headers: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-stock-startup-headers.log python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source-reset --probe-source tests/compat/StockStartupHeaders.ZC --probe-source-call StockStartupHeaderOrderChecks

# Compile the exact pinned StartOS source in the already booted ZealC namespace.
# This is stronger than the reset-context generic module probe, but remains a
# CCF_JUST_LOAD check and does not execute the startup continuation.
.PHONY: check-stock-startos-context
check-stock-startos-context: check-upstream esp
	FW_VARS_IN=build/edk2-vars.fd ZEAL_COMPAT_LOG_PATH=build/check-startos-boot-context.log python3 scripts/check-compat.py --pci --probe-demo-system-context --demo-system-path /StartOS.ZC

# Execute source files through the upstream CMain wrapper and native compiler.
.PHONY: check-source-execute
check-source-execute: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-source-execute

.PHONY: check-compiler-recovery
check-compiler-recovery: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-compiler-recovery

.PHONY: check-compiler-context
check-compiler-context: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-compiler-context

.PHONY: check-run-file
check-run-file: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-run-file

.PHONY: check-source-exceptions
check-source-exceptions: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-source-exceptions

.PHONY: check-system-launch
check-system-launch: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-system-launch

.PHONY: check-system-server
check-system-server: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-system-server

.PHONY: check-user-command
check-user-command: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-user-command --probe-gui-keyboard

.PHONY: check-user-startup
check-user-startup: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-user-startup --probe-gui-keyboard

.PHONY: check-user-text
check-user-text: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-user-text --probe-gui-keyboard

.PHONY: check-home-path
check-home-path: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-home-path --probe-gui-keyboard

.PHONY: check-registry
check-registry: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-registry --probe-gui-keyboard

.PHONY: check-home-once
check-home-once: check-upstream esp iso
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-home-once
	python3 scripts/check-compat.py --probe-home-once

.PHONY: check-home-autostart
check-home-autostart: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-home-autostart

.PHONY: check-source-editor
check-source-editor: check-upstream esp
	python3 scripts/check-compat.py --pci --probe-source-editor

.PHONY: check-dvd-live
check-dvd-live: check-upstream esp iso
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --probe-dvd-live

.PHONY: check-iso-installer
check-iso-installer: check-upstream esp iso
	python3 scripts/check-install-image.py $(DISK_IMG)
	python3 scripts/check-iso-installer.py $(ISO)

.PHONY: check-iso-installer-usb
check-iso-installer-usb: check-upstream esp iso
	python3 scripts/check-install-image.py $(DISK_IMG)
	python3 scripts/check-iso-installer.py --usb-cd $(ISO)

.PHONY: check-autocomplete
check-autocomplete: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-autocomplete

.PHONY: check-vocabulary-program
check-vocabulary-program: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-vocabulary

.PHONY: check-demo-chess
check-demo-chess: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-demo-chess

.PHONY: check-demo-tictactoe
check-demo-tictactoe: check-upstream esp
	python3 scripts/check-arm64-source.py
	python3 scripts/check-compat.py --pci --probe-demo-tictactoe

.PHONY: check-demo-loadtest
check-demo-loadtest: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 1 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' python3 scripts/check-compat.py --pci --quick --probe-demo-loadtest

.PHONY: check-mp-discovery
check-mp-discovery: check-upstream esp
	ZEAL_COMPAT_LOG_PATH=$(BUILD)/check-mp-discovery-1cpu.log QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 1 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' python3 scripts/check-compat.py --pci --quick --probe-mp-discovery --expected-mp-count 1
	ZEAL_COMPAT_LOG_PATH=$(BUILD)/check-mp-discovery-4cpu.log QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 4 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' python3 scripts/check-compat.py --pci --quick --probe-mp-discovery --expected-mp-count 4

.PHONY: check-mp-start
check-mp-start: check-upstream esp
	ZEAL_COMPAT_LOG_PATH=$(BUILD)/check-mp-start-pci.log QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 4 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' python3 scripts/check-compat.py --pci --quick --probe-mp-start --expected-mp-count 4

.PHONY: check-demo-lock
check-demo-lock: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU_VIRT='-machine virt,accel=hvf,gic-version=3 -cpu host -smp 1 -m 1024 -device ramfb -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-legacy=on' python3 scripts/check-compat.py --pci --quick --probe-demo-lock

.PHONY: check-input-edges
check-input-edges: esp
	python3 scripts/check-compat.py --pci --probe-input-edges
	python3 scripts/check-compat.py --usb-input nec --usb-hubs 2 --usb-with-virtio --probe-input-edges

# UTM-shaped path: boot GPT disk via virtio-blk-pci only (no MMIO RedSea).
# Accepts when serial shows: virtio-blk: OK … pci / virtio-blk: rw OK
run-pci: esp $(FW_VARS)
	$(QEMU) $(QEMU_VIRT) \
		$(QEMU_FW) \
		-drive if=none,format=raw,file=$(DISK_IMG),id=esp \
		-device virtio-blk-pci,drive=esp,bootindex=0 \
		-serial stdio -display none \
		-name zealos-aarch64-pci

run: run-serial

utm: esp $(RS_IMG)
	./scripts/install-utm.sh

pi-sd: pi-diag esp
	./scripts/pi-sd-stage.sh

clean:
	rm -rf $(BUILD)
	rm -f $(ESP_DIR)/boot/zealbooter.elf $(ESP_DIR)/boot/kernel.elf \
		$(ESP_DIR)/boot/hello.elf $(ESP_DIR)/EFI/BOOT/BOOTAA64.EFI

# Shared installer geometry must rebuild every platform that includes it.
$(BUILD)/kernel_stub.o $(BUILD)/kernel_stub-pi.o $(BUILD)/kernel_stub-pi-desktop.o: src/install_layout.h src/block_device.h src/block_partition.h src/upgrade_preflight.h src/upgrade_journal.h src/upgrade_commit.h src/efi_fat32.h src/efi_fat32_read.h src/efi_source_tar.h src/efi_boot_slots.h src/efi_upgrade_owner.h src/efi_slot_manifest.h src/efi_fat32_ownership.h src/efi_fat32_reclaim_plan.h src/efi_fat32_reclaim.h src/source_upgrade_scan.h src/source_upgrade_stage.h src/source_upgrade_pending.h src/lz4_archive.h src/lz4_block.h src/lz4_stream.h

.PHONY: check-install-layout
check-install-layout: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/install_layout_test.c -o $(BUILD)/install-layout-test
	$(BUILD)/install-layout-test $(DISK_IMG)

.PHONY: check-redsea-growth-transaction
check-redsea-growth-transaction: | $(BUILD)
	$(HOST_CC) -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/redsea_growth_transaction_test.c -o $(BUILD)/redsea-growth-transaction-test
	$(BUILD)/redsea-growth-transaction-test
	$(HOST_CC) -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/redsea_growth_shared_journal_test.c -o $(BUILD)/redsea-growth-shared-journal-test
	$(BUILD)/redsea-growth-shared-journal-test

.PHONY: redsea-growth-fixtures
redsea-growth-fixtures: esp scripts/create-redsea-growth-image.py | $(BUILD)
	python3 scripts/create-redsea-growth-image.py $(DISK_IMG) $(BUILD)/redsea-growth-installed-1g.img

.PHONY: check-redsea-growth-utm-admission
check-redsea-growth-utm-admission: redsea-growth-fixtures
	$(HOST_CC) -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/redsea_growth_utm_coordination_test.c -o $(BUILD)/redsea-growth-utm-admission-test
	$(BUILD)/redsea-growth-utm-admission-test $(DISK_IMG)
	$(BUILD)/redsea-growth-utm-admission-test $(BUILD)/redsea-growth-installed-1g.img

.PHONY: check-redsea-growth-images
check-redsea-growth-images: redsea-growth-fixtures
	$(HOST_CC) -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined tests/redsea_growth_real_image_test.c -o $(BUILD)/redsea-growth-real-image-test
	python3 scripts/check-redsea-growth-images.py $(DISK_IMG) $(BUILD)/redsea-growth-installed-1g.img --binary $(BUILD)/redsea-growth-real-image-test

.PHONY: check-redsea-growth-guest-root
check-redsea-growth-guest-root: redsea-growth-fixtures
	FW_CODE=$(FW_CODE) FW_VARS_TEMPLATE=$(FW_VARS_TEMPLATE) \
		python3 scripts/check-redsea-growth-guest-root.py $(DISK_IMG) \
		$(BUILD)/redsea-growth-installed-1g.img
