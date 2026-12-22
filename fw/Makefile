# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : Makefile
# Created     : 2026-11-26
# Description : Firmware build with the managed RISC-V GCC.
# =============================================================================
# Kalam-SoC firmware build. Spec v1.2.1; SWIG v1.2 sections 2 and 3.
#
#   make -C fw                     build every demo into fw/build/
#   make -C fw BUILD=/tmp/fw       build somewhere else
#   make -C fw DEMOS=blink         build one demo
#   make -C fw EXTRA_CFLAGS=-DSTEP_CYCLES=1000   build with a demo's define changed: here the
#                                  toggle demo's delay between steps, in cycles
#
# Only the managed tools are accepted: GNU Make 4.4.1 and riscv-none-elf-gcc 14.2.0.
# Each demo gives <name>.elf (for the virtual prototype), <name>.bin (for SPI boot),
# <name>.lst (every instruction) and <name>.map, and prints its section sizes.

ifneq ($(MAKE_VERSION),4.4.1)
$(error Kalam-SoC firmware needs GNU Make 4.4.1 (managed: ~/Crucible/tools/make/4.4.1); this is $(MAKE_VERSION))
endif

RISCV_TOOLS ?= $(HOME)/Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin
CROSS := $(RISCV_TOOLS)/riscv-none-elf-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump
SIZE := $(CROSS)size

GCC_ID := $(shell $(CC) -dumpversion 2>/dev/null) $(shell $(CC) -dumpmachine 2>/dev/null)
ifneq ($(GCC_ID),14.2.0 riscv-none-elf)
$(error Kalam-SoC firmware needs the managed riscv-none-elf-gcc 14.2.0; $(CC) is not it)
endif

BUILD ?= build
ifeq ($(strip $(BUILD)),)
$(error BUILD must name a directory)
endif
DEMOS ?= blink counters toggle button_counter registers week1_arith

# Bytes of DMEM that .bss must leave free for the stack. Our choice, not a Spec number:
# raise it for deeper call chains. link.ld refuses a build that leaves less.
STACK_RESERVE ?= 64

ARCH := -march=rv32i -mabi=ilp32
# SWIG v1.2 section 2 flags, plus:
#   -fno-tree-switch-conversion  a switch that only picks values otherwise becomes a lookup table
#                                in constant data, which -fno-jump-tables does not prevent;
#   warnings.
# EXTRA_CFLAGS adds flags such as -g or -fstack-usage without dropping these.
CFLAGS := $(ARCH) -Os -ffreestanding -fno-builtin -fno-jump-tables -fno-tree-switch-conversion \
          -nostdlib -Wall -Wextra -I. $(EXTRA_CFLAGS)
LDFLAGS := $(ARCH) -nostdlib -Wl,--no-relax -Wl,--orphan-handling=error -T link.ld -L$(BUILD) \
           -Wl,--defsym=__kalam_stack_reserve=$(STACK_RESERVE)

.DELETE_ON_ERROR:
.SUFFIXES:
.SECONDARY:
.PHONY: all clean

# Every output depends on the effective tools and options, so a reused BUILD directory never
# keeps an image made with other ones. The stamp is rewritten only when they change (a change in
# STACK_RESERVE, EXTRA_CFLAGS, RISCV_TOOLS or this Makefile's flags), which makes it newer than
# the outputs and rebuilds them; unchanged options rebuild nothing.
STAMP := $(BUILD)/build-options
BUILD_OPTIONS := cc=$(CC) id=$(GCC_ID) cflags=$(CFLAGS) ldflags=$(LDFLAGS)
ifneq ($(filter-out clean,$(or $(MAKECMDGOALS),all)),)
$(shell mkdir -p $(BUILD))
ifneq ($(file < $(STAMP)),$(BUILD_OPTIONS))
$(file > $(STAMP),$(BUILD_OPTIONS))
endif
endif

all: $(foreach d,$(DEMOS),$(BUILD)/$(d).elf $(BUILD)/$(d).bin $(BUILD)/$(d).lst)

# Addresses and sizes come from the generated kalam.h, never typed by hand (SWIG rule 1).
$(BUILD)/kalam_layout.ld: layout.ld.in kalam.h Makefile $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(ARCH) -ffreestanding -E -P -x c -I. layout.ld.in \
	  | sed -n 's/^KALAM_LD \(__kalam_[a-z_]*\) \(0x[0-9a-fA-F]*\)u$$/\1 = \2;/p' > $@.tmp
	@if [ "$$(wc -l < $@.tmp)" -ne "$$(grep -c '^KALAM_LD' layout.ld.in)" ]; then \
	  echo "Kalam-SoC: kalam.h does not define every name in layout.ld.in" >&2; rm -f $@.tmp; exit 1; fi
	@mv $@.tmp $@

$(BUILD)/crt0.o: crt0.S Makefile $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/demos/%.o: demos/%.c Makefile $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# The layout numbers are linker symbols only to size the link; they are stripped afterwards so
# that the listing does not label code addresses with them.
LAYOUT_ONLY := __kalam_imem_base __kalam_imem_bytes __kalam_dmem_base __kalam_dmem_bytes \
               __kalam_stack_reserve

$(BUILD)/%.elf: $(BUILD)/crt0.o $(BUILD)/demos/%.o $(BUILD)/kalam_layout.ld link.ld $(STAMP)
	$(CC) $(LDFLAGS) -Wl,-Map=$(BUILD)/$*.map $(BUILD)/crt0.o $(BUILD)/demos/$*.o -lgcc -o $@.tmp
	$(OBJCOPY) $(foreach s,$(LAYOUT_ONLY),--strip-symbol=$(s)) $@.tmp $@
	@rm -f $@.tmp
	$(SIZE) -A $@

$(BUILD)/%.bin: $(BUILD)/%.elf $(STAMP)
	$(OBJCOPY) -O binary $< $@

$(BUILD)/%.lst: $(BUILD)/%.elf $(STAMP)
	$(OBJDUMP) -d $< > $@

clean:
	rm -rf -- $(BUILD)

-include $(wildcard $(BUILD)/demos/*.d)
