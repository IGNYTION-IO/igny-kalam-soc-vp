#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-13
# Description : Break ISS guards in scratch copies and require tests to fail.
# =============================================================================
"""Break ISS guards in scratch copies; never mutate the real candidate."""
from pathlib import Path
import argparse
import resource
import shutil
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]
CASES=[
    ('JALR bit zero', 'target(value & ~std::uint32_t{1});', 'target(value);'),
    ('shift amount', 'lhs << (rhs & 31)', 'lhs << (rhs & 15)'),
    ('signed compare', '(a ^ 0x80000000u) < (b ^ 0x80000000u)', 'a < b'),
    ('logical right', 'lhs >> (rhs & 31)', 'arithmetic_right(lhs, rhs)'),
    ('load extension', 'p.load_signed_ ? extend(value,bits) : value', 'value'),
    ('store lanes', '(b & ((1u << (width*8))-1)) << ((address & 3)*8)', '(b & ((1u << (width*8))-1))'),
    ('load misalignment', 'if (address & (width-1)) { halt(halt_reason::misaligned_load); break; }',
     'if (false && (address & (width-1))) { halt(halt_reason::misaligned_load); break; }'),
    ('target alignment', 'if (address & 3) halt(halt_reason::misaligned_target);',
     'if (false && (address & 3)) halt(halt_reason::misaligned_target);'),
    ('reserved funct7',
     'if (f7 == 0) return {true, imm_type::i, operands::registers, operations[f3]};',
     'if (f7 <= 32) return {true, imm_type::i, operands::registers, operations[f3]};'),
    ('FENCE fields', 'case 0x0f: if (f3 == 0) return {true}; break;',
     'case 0x0f: if (f3 == 0 && (instruction >> 15) == 0) return {true}; break;'),
    ('halt retirement', 'state_.halted = true; state_.cause = p.halt_;',
     'edge.retired = true; state_.halted = true; state_.cause = p.halt_;'),
    ('first reset/hold cycle', 'if (!ctrl.reset_n || ctrl.boot_hold) return p;',
     'if ((!ctrl.reset_n || ctrl.boot_hold) && !state_.initialized) return p;'),
    ('stale/consumed issue', 'if (p.owner_ != this || p.generation_ != generation_ || p.pc_ != state_.pc)',
     'if (p.owner_ != this)'),
]


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx',default='g++')
    args=parser.parse_args()
    for name,before,after in CASES:
        with tempfile.TemporaryDirectory(prefix='kalam-iss-mutation-') as tmp:
            root=Path(tmp)
            for directory in ['cpu','tests/cpu','fw']:
                shutil.copytree(ROOT/directory,root/directory)
            path=root/'cpu/iss.cpp'; text=path.read_text()
            assert text.count(before)==1,name+' target changed'
            path.write_text(text.replace(before,after))
            command=[args.cxx,'-std=c++17','-Wall','-Wextra','-Werror','-Icpu/include','-Ifw',
                     'cpu/iss.cpp','tests/cpu/semantics.cpp','-o',str(root/'semantics')]
            subprocess.run(command,cwd=root,capture_output=True,check=True)
            def no_core(): resource.setrlimit(resource.RLIMIT_CORE,(0,0))
            result=subprocess.run([str(root/'semantics')],capture_output=True,text=True,preexec_fn=no_core)
            assert result.returncode!=0 and 'Assertion' in result.stderr,(name,result.stderr)
            print('ISS_MUTATION_CAUGHT '+name)
    print(f'ISS_MUTATION_CHECKS_OK {len(CASES)}')


if __name__=='__main__': main()
