# Freestanding compiler integration. Imported compiler and local host share ABI
# flags; the rest of the kernel continues to avoid generated SIMD/FP code.
ZC_VENDOR := $(ROOT)/third_party/aiwnios/c
ZC_NAMES := lex parser optpass hash cque ffi_gen arm64_asm arm_backend
ZC_VENDOR_OBJS := $(addprefix $(BUILD)/zc/,$(addsuffix .o,$(ZC_NAMES)))
ZC_OBJS := $(ZC_VENDOR_OBJS) $(BUILD)/zc/runtime.o $(BUILD)/zc/libc.o $(BUILD)/zc/context.o $(BUILD)/zc/ffi.o $(BUILD)/zc/ffi_call_n_on_stack.o
ZC_FLAGS := -target aarch64-unknown-none-elf -std=gnu11 -ffreestanding \
    -fno-builtin -fPIE -fno-stack-protector -fno-stack-check \
    -ffunction-sections -fdata-sections -march=armv8-a -mcmodel=small \
    -mno-outline-atomics -mbranch-protection=none -ffixed-x28 -O2 \
    -I$(ROOT)/src/zc/libc -I$(ROOT)/src/zc -I$(BUILD)/zc -I$(ZC_VENDOR) \
    -DZEAL_FREESTANDING -DZEAL_GUEST_EXCEPTIONS -include $(ROOT)/src/zc/port.h
ZC_HEADERS := $(wildcard src/zc/*.h src/zc/libc/*.h third_party/aiwnios/c/*.h)

$(BUILD)/zc:
	mkdir -p $@
$(BUILD)/zc/font_std_data.h: upstream/pinned/Kernel/FontStd.ZC upstream/pinned/Kernel/FontAux.ZC upstream/pinned/UPSTREAM.json scripts/generate-font-std.py | $(BUILD)/zc
	python3 scripts/generate-font-std.py $< $@
$(BUILD)/zc/%.o: third_party/aiwnios/c/%.c $(ZC_HEADERS) src/zc/build.mk | $(BUILD)/zc
	$(CLANG) $(ZC_FLAGS) -w -Wno-incompatible-pointer-types -Wno-int-conversion -c $< -o $@
$(BUILD)/zc/runtime.o: src/zc/runtime.c src/fb_font.h src/memory_map_compat.h $(ZC_HEADERS) $(BUILD)/zc/font_std_data.h src/zc/build.mk | $(BUILD)/zc
	$(CLANG) $(ZC_FLAGS) -Wall -Wextra -c $< -o $@
$(BUILD)/zc/libc.o: src/zc/libc.c $(ZC_HEADERS) src/zc/build.mk | $(BUILD)/zc
	$(CLANG) $(ZC_FLAGS) -Wall -Wextra -c $< -o $@
$(BUILD)/zc/context.o: src/zc/context.S | $(BUILD)/zc
	$(CLANG) $(ZC_FLAGS) -c $< -o $@
$(BUILD)/zc/ffi.o: third_party/aiwnios/asm/ffi_call_tos_aarch64.s | $(BUILD)/zc
	$(CLANG) -target aarch64-unknown-none-elf -c $< -o $@
$(BUILD)/zc/ffi_call_n_on_stack.o: src/zc/ffi_call_n_on_stack_aarch64.s | $(BUILD)/zc
	$(CLANG) -target aarch64-unknown-none-elf -c $< -o $@
.PHONY: zc-objects
zc-objects: $(ZC_VENDOR_OBJS)

ZC_SOURCES := $(shell find upstream/pinned upstream/bootstrap upstream/arm64 tests/compat -type f)
$(BUILD)/sources.tar: $(ZC_SOURCES) third_party/aiwnios/LICENSE scripts/build-source-bundle.py scripts/arm64_source.py scripts/check-arm64-source.py upstream/arm64/GrScreen.md | $(BUILD)
	python3 scripts/build-source-bundle.py $@

.PHONY: check-upstream check-compat check-compat-pci check-gui-terminal check-gui-workflow check-gui-editor-text check-grscreen check-grscreen-full check-grscreen-ode
check-upstream:
	python3 scripts/check-upstream.py
check-compat: check-upstream iso
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" ZEAL_TEST_ISO="$(ISO)" python3 scripts/check-compat.py
check-compat-pci: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --probe-gui-keyboard
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/TaskFocusRing.ZC --probe-source-call TaskRoundRobinChecks
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/TaskTimer.ZC --probe-source-call TaskSleepUntilChecks
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --quick --probe-source-fast --probe-source tests/compat/IntrinsicNumeric.ZC --probe-source-call IntrinsicNumericChecks
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --probe-module /System/Math/MathODE.ZC
check-gui-terminal: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --probe-module /System/DolDoc/DocRecalc.ZC --probe-gui-terminal
check-gui-workflow: check-upstream esp
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --usb-input nec --probe-gui-workflow
.PHONY: check-stock-programs
check-stock-programs: check-upstream esp
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --usb-input nec --probe-stock-programs
.PHONY: check-stock-interactive check-program-catalog
check-stock-interactive: check-upstream esp
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --usb-input nec --probe-stock-interactive
check-program-catalog: check-upstream esp
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" ZEAL_COMPAT_LOG_PATH=build/check-program-catalog-pci.log python3 scripts/check-compat.py --pci --probe-program-catalog
.PHONY: check-doc-bytes check-doc-includes
check-doc-bytes:
	python3 scripts/check-doc-bytes.py
check-doc-includes: check-doc-bytes check-upstream esp
	python3 scripts/check-compat.py --pci --probe-doc-includes
.PHONY: check-logic-program
check-logic-program: check-doc-bytes check-upstream esp
	python3 scripts/check-compat.py --usb-input nec --probe-logic-program
.PHONY: check-budget-program
check-budget-program: check-upstream esp
	python3 scripts/check-compat.py --usb-input nec --probe-budget-program
check-gui-editor-text: check-upstream esp
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --usb-input nec --probe-gui-editor-text
check-grscreen: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --probe-module /System/Win.ZC --probe-winmgr --probe-grscreen --probe-live-winmgr
check-grscreen-full: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --probe-module /System/Win.ZC --probe-winmgr --probe-grscreen --probe-fulltext
check-grscreen-ode: check-upstream esp
	python3 scripts/check-arm64-source.py
	QEMU="$(QEMU)" QEMU_VIRT="$(QEMU_VIRT)" FW_CODE="$(FW_CODE)" FW_VARS_IN="$(FW_VARS_IN)" python3 scripts/check-compat.py --pci --probe-module /System/Win.ZC --probe-winmgr --probe-grscreen --probe-live-winmgr --probe-live-winmgr-ode
