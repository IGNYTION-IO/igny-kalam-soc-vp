#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-13
# Description : Prove critical guards by breaking product code in scratch copies.
# =============================================================================
"""Prove critical guards by breaking product code in isolated scratch copies."""
import argparse
from pathlib import Path
import resource
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CASES = [
    ('source oracle', 'spec/check_regmap.py', 'source_oracle.check(data, require)', 'pass',
     'test_contract.ContractTests.test_clarified_fields_and_behavior_cannot_drift'),
    ('inventory identity', 'spec/configuration.py',
     'if values[name] != defaults[name]]', "if values[name] != defaults[name] and name != 'soc.instances']",
     'test_identity.IdentityTests.test_default_and_all_default_added_instance_golden'),
    ('configuration record ordering', 'spec/configuration.py',
     'for name in sorted(values) if', 'for name in sorted(values, reverse=True) if',
     'test_identity.IdentityTests'),
    ('identifier delimiters', 'spec/configuration.py',
     'type(name) is str and NAME.fullmatch(name) is not None', 'True',
     'test_identity.IdentityTests.test_identifier_grammar_refuses_record_delimiters'),
    ('memory domain', 'spec/configuration.py', 'require(value in allowed,', 'require(True,',
     'test_identity.IdentityTests.test_invalid_configuration_refused_before_hash'),
    ('emitted field masks', 'spec/emit.py',
     "return ((1 << field['width']) - 1) << field['lsb']", 'return 0',
     'test_generation.GenerationTests.test_all_emitted_fields_against_spec_oracle'),
    ('stale output', 'spec/generate.py',
     "if not path.is_file() or path.read_bytes() != content.encode('utf-8'):", 'if not path.is_file():',
     'test_generation.GenerationTests.test_default_generation_and_staleness'),
    ('variant isolation', 'spec/generate.py',
     'require(args.out is not None and not out.is_relative_to(ROOT),', 'require(True,',
     'test_generation.GenerationTests.test_variant_outputs_do_not_overwrite_default'),
    ('WO zero read', 'spec/include/kalam/regs/bank.hpp',
     'if (r.mode == access::wo) return {status::ok, 0, true, nullptr};',
     'if (r.mode == access::wo) return {status::blocked, 0, false, nullptr};', None),
    ('RO has no hook', 'spec/include/kalam/regs/bank.hpp',
     'if (r.mode == access::ro) return plan;',
     'if (r.mode == access::ro) { hooks_.admit_write(plan); return plan; }', None),
    ('W1C clear', 'spec/include/kalam/regs/bank.hpp', '& ~plan.w1c_bits;', ';', None),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', default='g++')
    args = parser.parse_args()
    for name, relative, before, after, test in CASES:
        with tempfile.TemporaryDirectory(prefix='kalam-mutation-') as tmp:
            root = Path(tmp)
            for directory in ['spec','fw','rtl']:
                shutil.copytree(ROOT/directory,root/directory)
            path = root/relative
            original = path.read_text()
            assert original.count(before)==1, f'mutation target changed: {name}'
            path.write_text(original.replace(before,after))
            if relative in ('spec/emit.py','spec/regmap.yaml'):
                subprocess.run([sys.executable,'-B','spec/generate.py'],cwd=root,check=True,capture_output=True)
            if test:
                result = subprocess.run([sys.executable,'-B','-m','unittest',test],
                    cwd=root/'spec/tests',capture_output=True,text=True)
                assert result.returncode != 0 and 'AssertionError' in result.stderr, (name,result.stderr)
            else:
                exe = str(root/'bank')
                subprocess.run([args.cxx,'-std=c++17','-Wall','-Wextra','-Werror',
                    '-Ispec/include','-Ispec/generated/include','spec/tests/bank.cpp','-o',exe],
                    cwd=root,check=True,capture_output=True)
                def no_core():
                    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
                result = subprocess.run([exe],capture_output=True,text=True,preexec_fn=no_core)
                assert result.returncode != 0 and 'Assertion' in result.stderr, (name,result.stderr)
            print('MUTATION_CAUGHT '+name)
    print(f'MUTATION_CHECKS_OK {len(CASES)} isolated production-code mutations')
    return 0


if __name__ == '__main__':
    sys.exit(main())
