#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : simctl_mutations.py
# Created     : 2026-11-27
# Description : Planted faults in console, barrier and settlement paths.
# =============================================================================
"""Isolated host, barrier and settlement faults must fail real graph assertions."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from ip_mutations import compile_consumer, replace
from run_simctl_checks import ROOT

HOST = 'platform/include/kalam/platform/simulation_control.hpp'
GRAPH = 'platform/include/kalam/platform/decoded_platform.hpp'
DOMAIN = 'platform/include/kalam/platform/skeleton.hpp'
POLICY = '''domain.add_commit_barrier([this, index = bank.slot](const cpu::memory_request& request) {
                    const auto route = address_map().select(request.address);
                    return route.to == ip::ksb_decoder::target::peripheral && route.slot == index;
                });'''
MUTATIONS = (
    ('omit_host_wakeup', HOST, 'host_timing',
     'wake_.notify(pending_.begin()->first - now);', '(void)now;'),
    ('omit_final_host_drain', GRAPH, 'host_final_drain',
     'console.settle(); exit.settle();', '(void)this;'),
    ('omit_stop', HOST, 'lt16', 'if (!domain_.stop_requested()) domain_.request_stop(code);', '(void)code;'),
    ('truncate_code', HOST, 'lt16_fail', 'domain_.request_stop(code);', 'domain_.request_stop(code & 0xff);'),
    ('last_exit_wins', HOST, 'host_timing', 'if (!domain_.stop_requested()) domain_.request_stop(code);', 'domain_.request_stop(code);'),
    ('early_host_effect', HOST, 'host_timing', 'sc_core::sc_time_stamp() + delay, value', 'sc_core::sc_time_stamp() + delay * 0, value'),
    ('collapse_equal_time', HOST, 'host_timing', 'pending_.emplace(sc_core::sc_time_stamp() + delay, value);',
     'pending_.erase(sc_core::sc_time_stamp() + delay); pending_.emplace(sc_core::sc_time_stamp() + delay, value);'),
    ('omit_commit_policy', GRAPH, 'lt16_alias', POLICY, '(void)bank;'),
    ('canonical_only_barrier', GRAPH, 'lt16_alias', POLICY, 'domain.add_commit_barrier(bank.base, std::uint64_t(bank.base) + 256);'),
    ('skip_stopped_settlement', DOMAIN, 'ut', '// All participants finish the edge, including counters, before stop is observed.',
     'if (stopped_) return;'),
    ('late_commit_policy', DOMAIN, 'lt16', 'if (frozen_ || !guard)', 'if (!guard)'),
    ('omit_console_byte', HOST, 'lt16', 'stream_.put(static_cast<char>(character));', '(void)character;'),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='kalam-simctl-mutants-') as tmp:
        for name, relative, case, before, after in MUTATIONS:
            overlay = Path(tmp) / name
            replace(ROOT / relative, overlay / relative, before, after)
            binary = compile_consumer(args.build_dir.resolve(), 'tests/platform/simctl/main.cpp', 'kalam_simctl_integration_test', overlay,
                                      includes=(overlay / 'platform/include',))
            result = subprocess.run([str(binary), case], capture_output=True, text=True)
            output = result.stdout + result.stderr
            assert result.returncode == 1 and 'PLATFORM_SIMCTL_ASSERT:' in output and 'PLATFORM_SIMCTL_PASS' not in output, (name, result.returncode, output)
            print('PLATFORM_SIMCTL_MUTATION_CAUGHT', name, output.strip().splitlines()[-1], flush=True)
    print('PLATFORM_SIMCTL_MUTATIONS_PASS 12', flush=True)


if __name__ == '__main__':
    main()
