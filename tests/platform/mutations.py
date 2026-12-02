#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-14
# Description : Planted header faults in the platform skeleton.
# =============================================================================
"""Compile isolated header faults and require assertion failures in real wrapper runs."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SDK = Path.home() / 'Crucible/tools/systemc/3.0.2/systemc'
HEADER = Path('cpu/include/kalam/cpu/views.hpp')
PLATFORM_HEADER = Path('platform/include/kalam/platform/skeleton.hpp')

MUTATIONS = [
    ('duplicate_read', 'lt1',
     'else if (read) { ++result_.reads; data->b_transport(gp, delay); }',
     'else if (read) { ++result_.reads; data->b_transport(gp, delay); data->b_transport(gp, delay); }'),
    ('ignore_typed_failure', 'typed_error',
     'gp.get_response_status() != tlm::TLM_OK_RESPONSE || !typed_ok',
     'gp.get_response_status() != tlm::TLM_OK_RESPONSE || (!typed_ok && false)'),
    ('wrong_store_lane', 'lt1', 'request.wdata >> shift, cycle', 'request.wdata, cycle'),
    ('ignore_stop_barrier', 'lt16', 'services_.commit_barrier(request)', 'false'),
    ('omit_data_control_frame', 'lt1',
     'services_.publish(cycle, planned.retires());',
     'if (planned.memory().operation == memory_op::none) services_.publish(cycle, planned.retires());'),
    ('ignore_control_boundary', 'reset', 'services_.control_boundary(result_.cycles)', 'false'),
    ('settle_ahead_of_kernel', 'lt1',
     'if (time > sc_core::sc_time_stamp()) wait(time - sc_core::sc_time_stamp());',
     'services_.settle(result_.cycles); if (time > sc_core::sc_time_stamp()) wait(time - sc_core::sc_time_stamp());'),
]
PLATFORM_MUTATIONS = [
    ('first_hold_stage_reset_zero', 'ut', '!reset_at(cycle - 1) || !reset_at(cycle - 2)',
     '!reset_at(cycle - 1)'),
    ('second_hold_stage_reset_zero', 'lt16', '!reset_at(cycle - 1) || !reset_at(cycle - 2)',
     '!reset_at(cycle - 2)'),
    ('ignore_later_hold_reset', 'lt1', '!reset_at(cycle - 1) || !reset_at(cycle - 2)',
     'cycle < 4'),
    ('initial_control_frame', 'lt1', 'if (cycle < 2) return {false, true};',
     'if (cycle < 2) return {false, false};'),
    ('published_initial_hold', 'raw_defaults_lt', 'history_{{false, true, false}, 0};',
     'history_{{false, false, false}, 0};'),
    ('default_raw_reset', 'raw_defaults_ut', 'cpu::control value{false, true};',
     'cpu::control value{true, true};'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    args = parser.parse_args()
    cases = [(HEADER, *case) for case in MUTATIONS] + [(PLATFORM_HEADER, *case) for case in PLATFORM_MUTATIONS]
    with tempfile.TemporaryDirectory(prefix='kalam-wrapper-mutants-') as tmp:
        scratch = Path(tmp)
        for relative, name, case, before, after in cases:
            original = (ROOT / relative).read_text()
            assert original.count(before) == 1, (name, 'mutation anchor drift')
            overlay = scratch / name
            header = overlay / relative
            header.parent.mkdir(parents=True)
            header.write_text(original.replace(before, after))
            binary = overlay / 'wrapper'
            command = ['/usr/bin/g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-pthread',
                       '-I', str(overlay / 'cpu/include'), '-I', str(overlay / 'platform/include')]
            for include in ('cpu/include', 'platform/include', 'adapters/include', 'ip/common/include', 'spec/include'):
                command += ['-I', str(ROOT / include)]
            command += ['-isystem', str(SDK / 'include'), f'-DKALAM_EXPECTED_SDK="{SDK}"',
                        str(ROOT / 'tests/platform/main.cpp'), str(args.build_dir.resolve() / 'libkalam_iss.a'),
                        '-L', str(SDK / 'lib'), f'-Wl,-rpath,{SDK / "lib"}', '-lcci', '-lsystemc', '-ldl', '-o', str(binary)]
            compile_result = subprocess.run(command, text=True, capture_output=True)
            assert compile_result.returncode == 0, (name, 'compiler failure is not a caught mutation', compile_result.stderr)
            env = dict(os.environ)
            env.pop('LD_LIBRARY_PATH', None)
            result = subprocess.run([str(binary), case], text=True, capture_output=True, env=env)
            output = result.stdout + result.stderr
            assert result.returncode == 1 and 'WRAPPER_ASSERT:' in output and 'WRAPPER_PASS' not in output, (name, result.returncode, output)
            print('WRAPPER_MUTATION_CAUGHT', name, output.strip().splitlines()[-1], flush=True)
    print(f'WRAPPER_MUTATIONS_PASS {len(cases)}', flush=True)


if __name__ == '__main__':
    main()
