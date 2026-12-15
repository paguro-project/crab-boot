# SPDX-License-Identifier: GPL-2.0
#
# crab-boot - build with LLVM (clang + ld.lld + llvm-objcopy).
# macOS: brew install llvm lld

LLVM_BIN ?= $(shell brew --prefix llvm 2>/dev/null)/bin
CC       := $(if $(wildcard $(LLVM_BIN)/clang),$(LLVM_BIN)/clang,clang)
LD       := ld.lld
OBJCOPY  := $(if $(wildcard $(LLVM_BIN)/llvm-objcopy),$(LLVM_BIN)/llvm-objcopy,llvm-objcopy)
READELF  := $(if $(wildcard $(LLVM_BIN)/llvm-readelf),$(LLVM_BIN)/llvm-readelf,llvm-readelf)
OBJDUMP  := $(if $(wildcard $(LLVM_BIN)/llvm-objdump),$(LLVM_BIN)/llvm-objdump,llvm-objdump)

VERSION  := $(shell git describe --always --dirty 2>/dev/null || echo 0.0.0)

BUILD    := build
TARGET   := $(BUILD)/crab-boot

# Values passed to `kmutil configure-boot --raw`. The image is
# position-independent, so these only need to be consistent: the entry
# point is the first byte of the image.
LOWEST_VA   ?= 0x0
ENTRY_POINT ?= 0x0

ARCHFLAGS := --target=aarch64-none-elf -mcpu=apple-m1 -mgeneral-regs-only \
	-mstrict-align -mbranch-protection=none

CFLAGS := $(ARCHFLAGS) -std=gnu11 -O2 -g \
	-Wall -Wextra -Werror -Wno-unused-parameter \
	-ffreestanding -fno-builtin -nostdinc -nostdlib \
	-fno-stack-protector -fno-common -fno-plt \
	-fPIE -mcmodel=tiny \
	-fno-unwind-tables -fno-asynchronous-unwind-tables \
	-ffunction-sections -fdata-sections \
	-Isrc -DCRAB_VERSION=\"$(VERSION)\"

ASFLAGS := $(ARCHFLAGS) -fPIE -Isrc -D__ASSEMBLY__

LDFLAGS := -nostdlib -pie --no-dynamic-linker -z text -z norelro \
	--pack-dyn-relocs=none --build-id=none --gc-sections \
	-T src/linker.ld

C_SRCS := $(wildcard src/*.c)
S_SRCS := $(wildcard src/*.S)
OBJS   := $(patsubst src/%,$(BUILD)/%.o,$(S_SRCS) $(C_SRCS))
DEPS   := $(OBJS:.o=.d)

.PHONY: all clean check install-cmd test

all: $(TARGET).bin check

$(BUILD)/%.c.o: src/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.S.o: src/%.S Makefile
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@

$(TARGET).elf: $(OBJS) src/linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary --set-section-flags .data=alloc,load,contents $< $@
	@echo "image: $@ ($$(wc -c < $@ | tr -d ' ') bytes)"

# Sanity checks on the final image:
#  - only R_AARCH64_RELATIVE dynamic relocations (start.S handles no others)
#  - _start is at offset 0 (the kmutil entry point)
#  - the exception vectors are 2 KiB aligned
check: $(TARGET).elf
	@bad=$$($(READELF) -r $< | awk '/R_AARCH64_/ && !/R_AARCH64_RELATIVE/' ); \
	if [ -n "$$bad" ]; then echo "unexpected relocations:"; echo "$$bad"; exit 1; fi
	@start=$$($(READELF) -s $< | awk '$$8 == "_start" { print $$2 }'); \
	if [ "$$((16#$$start))" != 0 ]; then echo "_start not at 0 ($$start)"; exit 1; fi
	@vec=$$($(READELF) -s $< | awk '$$8 == "exception_vectors" { print $$2 }'); \
	if [ $$((16#$$vec % 2048)) != 0 ]; then echo "vectors misaligned ($$vec)"; exit 1; fi
	@echo "check: ok ($$($(READELF) -r $< | grep -c R_AARCH64_RELATIVE) relative relocations)"

install-cmd: $(TARGET).bin
	@echo "kmutil configure-boot -c <path>/crab-boot.bin --raw \\"
	@echo "    --entry-point $(ENTRY_POINT) --lowest-virtual-address $(LOWEST_VA) \\"
	@echo "    -v /Volumes/<CrabBoot volume>"

# Emulated smoke test (QEMU virt, EL2, synthetic boot_args/ADT/framebuffer).
# Screenshots land in build/qemu-*.png.
test: $(TARGET).bin
	python3 -I tests/qemu/run.py --scenario ok
	python3 -I tests/qemu/run.py --scenario fault

clean:
	rm -rf $(BUILD)

-include $(DEPS)
