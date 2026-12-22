/* =============================================================================
 * Ignytion IO — DKSF-VP
 * Copyright (c) 2026 Ignytion IO. All rights reserved.
 * Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
 * File        : link.ld
 * Created     : 2026-11-26
 * Description : Firmware linker script.
 * ============================================================================= */
/* Kalam-SoC firmware link script.
 *
 * Spec v1.2.1 MAP-04 (reset vector), MAP-05 (memory sizes), MAP-07 (loads and stores cannot reach
 * instruction memory) and MEM-04 (memories reset to zero); SWIG v1.2 section 3.
 *
 * Harvard layout: code lives in instruction memory (IMEM), and the only thing loaded at boot is
 * that code. Data memory (DMEM) holds zero-initialised globals from the bottom and the stack from
 * the top. Nothing the compiler would put in .rodata or .data can reach the core, so the link
 * fails if any appears.
 *
 * The addresses and sizes are not typed here: the Makefile expands layout.ld.in against the
 * generated kalam.h into kalam_layout.ld, so a regenerated header moves the limits with it.
 */
OUTPUT_ARCH(riscv)
ENTRY(_start)

INCLUDE kalam_layout.ld

MEMORY
{
  IMEM (rx)   : ORIGIN = __kalam_imem_base, LENGTH = __kalam_imem_bytes
  DMEM (rw!x) : ORIGIN = __kalam_dmem_base, LENGTH = __kalam_dmem_bytes
}

SECTIONS
{
  .text :
  {
    KEEP(*(.text.init))
    *(.text .text.*)
  } > IMEM

  .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } > DMEM
  .data : { *(.data .data.* .sdata .sdata.*) } > DMEM

  .bss (NOLOAD) :
  {
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(4);
  } > DMEM
  __bss_end = .;

  __stack_top = ORIGIN(DMEM) + LENGTH(DMEM);

  /* Input relocations are resolved by this static link; none may survive into the image. */
  .rela.dyn : { *(.rela.*) } > DMEM

  /* Kept, not loaded: the architecture tag lets tools confirm the build is plain rv32i. */
  .riscv.attributes 0 : { KEEP(*(.riscv.attributes)) }

  /* Debug information (-g), not loaded. */
  .debug_info 0 : { *(.debug_info) }
  .debug_abbrev 0 : { *(.debug_abbrev) }
  .debug_line 0 : { *(.debug_line) }
  .debug_line_str 0 : { *(.debug_line_str) }
  .debug_str 0 : { *(.debug_str) }
  .debug_str_offsets 0 : { *(.debug_str_offsets) }
  .debug_aranges 0 : { *(.debug_aranges) }
  .debug_rnglists 0 : { *(.debug_rnglists) }
  .debug_loclists 0 : { *(.debug_loclists) }
  .debug_addr 0 : { *(.debug_addr) }
  .debug_frame 0 : { *(.debug_frame) }

  /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr) }

  ASSERT(SIZEOF(.rodata) == 0,
         "Kalam-SoC: constant data is not allowed (loads cannot read IMEM); build constants in code")
  ASSERT(SIZEOF(.data) == 0,
         "Kalam-SoC: initialised globals are not allowed; set them in code")
  ASSERT(SIZEOF(.rela.dyn) == 0,
         "Kalam-SoC: the image must not carry relocations (build position-dependent code)")
  ASSERT(_start == ORIGIN(IMEM),
         "Kalam-SoC: _start must be the first instruction at the reset vector (MAP-04)")
  ASSERT(__kalam_imem_bytes == 256 || __kalam_imem_bytes == 512 || __kalam_imem_bytes == 1024,
         "Kalam-SoC: IMEM_BYTES must be 256, 512 or 1024 (MAP-05)")
  ASSERT(__kalam_dmem_bytes >= 256 && __kalam_dmem_bytes <= 4096
         && (__kalam_dmem_bytes & (__kalam_dmem_bytes - 1)) == 0,
         "Kalam-SoC: DMEM_BYTES must be a power of two from 256 to 4096 (MAP-05)")
  ASSERT((__stack_top & 15) == 0, "Kalam-SoC: the stack top must be 16-byte aligned (ilp32)")
  ASSERT(__stack_top - __bss_end >= __kalam_stack_reserve,
         "Kalam-SoC: .bss leaves less than the stack reserve in DMEM (STACK_RESERVE in the Makefile)")
}
