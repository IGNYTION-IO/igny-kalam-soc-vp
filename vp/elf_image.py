# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : elf_image.py
# Created     : 2026-12-02
# Description : Check a firmware ELF against the Harvard memory map and turn it into IMEM words.
# =============================================================================
"""Check a Kalam-SoC firmware ELF and turn it into the IMEM words the backdoor loader stages.

Spec v1.2.1 MAP-04 (execution starts at 0x0000_0000), MAP-05 (memory sizes), MAP-07 (loads and
stores cannot reach IMEM) and MEM-04 (memories reset to zero).

The backdoor writes instruction memory only. Data memory starts at zero, so a segment that
reserves zero-filled DMEM (.bss) is accepted, but initialised data in DMEM is refused: no
mechanism on the chip would put it there. Anything else outside the two memories is refused.
Nothing is silently truncated, aliased or moved.
"""
from dataclasses import dataclass
import struct

MAX_FILE_BYTES = 16 * 1024 * 1024

EM_RISCV = 243
ET_EXEC = 2
PT_LOAD, PT_DYNAMIC, PT_INTERP, PT_TLS = 1, 2, 3, 7
REFUSED_SEGMENTS = {PT_DYNAMIC: 'PT_DYNAMIC', PT_INTERP: 'PT_INTERP', PT_TLS: 'PT_TLS'}


class ImageRefused(ValueError):
    """The ELF cannot run on this chip; the message says why."""


@dataclass(frozen=True)
class Region:
    name: str
    base: int
    size: int

    @property
    def end(self):
        return self.base + self.size

    def holds(self, start, length):
        return self.base <= start and start + length <= self.end


@dataclass(frozen=True)
class Image:
    words: tuple          # ((byte_address, value), ...) aligned, unique, ascending
    entry: int
    imem_bytes_used: int  # highest IMEM byte offset covered by the image
    dmem_zero_bytes: int  # DMEM reserved by zero-filled segments


def _refuse(message):
    raise ImageRefused(message)


def load(data, imem, dmem):
    """Return the Image for ELF bytes `data`, or raise ImageRefused."""
    if len(data) > MAX_FILE_BYTES:
        _refuse(f'the file is {len(data)} bytes; a Kalam-SoC image is far smaller, so this is not one')
    if len(data) < 52 or data[:4] != b'\x7fELF':
        _refuse('not an ELF file')
    if data[4] != 1:
        _refuse('not a 32-bit ELF (Kalam-SoC is RV32I)')
    if data[5] != 1:
        _refuse('not a little-endian ELF (Kalam-SoC is little-endian)')
    if data[6] != 1:
        _refuse('unsupported ELF version')
    (e_type, e_machine, e_version, e_entry, e_phoff, _shoff, e_flags, e_ehsize, e_phentsize,
     e_phnum) = struct.unpack_from('<HHIIIIIHHH', data, 16)
    if e_machine != EM_RISCV:
        _refuse(f'ELF machine {e_machine} is not RISC-V ({EM_RISCV})')
    if e_type != ET_EXEC:
        _refuse('not a linked executable (ELF type is not EXEC)')
    if e_version != 1 or e_ehsize != 52:
        _refuse('malformed ELF header')
    if e_flags != 0:
        kinds = []
        if e_flags & 0x1:
            kinds.append('compressed instructions (RVC)')
        if e_flags & 0x6:
            kinds.append('a hardware floating-point ABI')
        if e_flags & 0x8:
            kinds.append('RV32E')
        detail = ', '.join(kinds) if kinds else f'flags 0x{e_flags:x}'
        _refuse(f'built for {detail}; Kalam-SoC runs plain RV32I with the ilp32 ABI')
    if e_entry != imem.base:
        _refuse(f'entry point 0x{e_entry:08x} is not the reset vector 0x{imem.base:08x} (MAP-04)')
    if e_phnum == 0:
        _refuse('the ELF has no program headers, so there is nothing to load')
    if e_phentsize != 32 or e_phoff + e_phnum * 32 > len(data):
        _refuse('malformed or truncated program header table')

    imem_bytes = {}
    dmem_zero = 0
    placed = []
    for index in range(e_phnum):
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, _flags, _align = struct.unpack_from(
            '<IIIIIIII', data, e_phoff + index * 32)
        if p_type in REFUSED_SEGMENTS:
            _refuse(f'segment {index} is {REFUSED_SEGMENTS[p_type]}; firmware must be a static, '
                    'position-dependent image')
        if p_type != PT_LOAD:
            continue
        where = f'segment {index} at 0x{p_paddr:08x} ({p_memsz} bytes)'
        if p_filesz > p_memsz:
            _refuse(f'{where}: file size {p_filesz} exceeds its memory size')
        if p_offset + p_filesz > len(data):
            _refuse(f'{where}: its bytes lie beyond the end of the file')
        if p_memsz == 0:
            continue  # occupies no memory and carries no bytes, as the linker emits for an empty .bss
        if p_vaddr != p_paddr:
            _refuse(f'{where}: load address and run address differ (0x{p_vaddr:08x}); '
                    'nothing on the chip copies code or data at start-up')
        for other_start, other_end, other_index in placed:
            if p_paddr < other_end and other_start < p_paddr + p_memsz:
                _refuse(f'{where} overlaps segment {other_index}')
        placed.append((p_paddr, p_paddr + p_memsz, index))
        if imem.holds(p_paddr, p_memsz):
            payload = data[p_offset:p_offset + p_filesz] + bytes(p_memsz - p_filesz)
            for offset, byte in enumerate(payload):
                imem_bytes[p_paddr + offset] = byte
        elif dmem.holds(p_paddr, p_memsz):
            if p_filesz:
                _refuse(f'{where} carries {p_filesz} bytes of initialised data in DMEM; DMEM starts at '
                        'zero (MEM-04) and the loader writes IMEM only, so set such values in code')
            dmem_zero += p_memsz
        else:
            _refuse(f'{where} does not fit in {_describe(imem)} or {_describe(dmem)}')
    if not imem_bytes:
        _refuse('the ELF loads nothing into IMEM')

    words = {}
    for address, byte in imem_bytes.items():
        aligned = address & ~3
        words[aligned] = words.get(aligned, 0) | (byte << (8 * (address - aligned)))
    return Image(words=tuple(sorted(words.items())), entry=e_entry,
                 imem_bytes_used=max(imem_bytes) + 1 - imem.base, dmem_zero_bytes=dmem_zero)


def _describe(region):
    return f'{region.name} [0x{region.base:08x}, 0x{region.end:08x})'
