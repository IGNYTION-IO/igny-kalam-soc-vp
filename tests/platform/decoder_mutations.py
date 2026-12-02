#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : decoder_mutations.py
# Created     : 2026-11-27
# Description : Planted faults in the decoded platform graph.
# =============================================================================
"""Require compiled, assertion-producing faults in the actual decoded graph."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from ip_mutations import compile_consumer, replace
from run_decoder_checks import ROOT

GRAPH = 'platform/include/kalam/platform/decoded_platform.hpp'
MUTATIONS = (
    ('wrong_dmem_mask', GRAPH, 'lt16', 'address_map map(dmem_bytes.get_value(), slots)',
     'address_map map(imem_bytes.get_value(), slots)'),
    ('omit_gpio_model', GRAPH, 'lt16', '{"gpio", [this, kind]', '{"unavailable_gpio", [this, kind]'),
    ('omit_ut_peripheral_binding', GRAPH, 'ut', 'bindings.add(dynamic_cast<ip::ut_view_base&>(*view));', '(void)view;'),
    ('omit_lt_peripheral_binding', GRAPH, 'lt16', 'bindings.add(dynamic_cast<ip::lt_view_base&>(*view));', '(void)view;'),
    ('omit_decoder_binding', GRAPH, 'ut', 'bindings.add(*decoder_ut_);', '(void)decoder_ut_;'),
    ('omit_lt_decoder_binding', GRAPH, 'lt16', 'bindings.add(*decoder_lt_);', '(void)decoder_lt_;'),
    ('successful_missing_model', GRAPH, 'lt16_unavailable',
     'gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);', 'gp.set_response_status(tlm::TLM_OK_RESPONSE);'),
    ('missing_model_reports_success', GRAPH, 'ut_unavailable',
     'status->result = kalam::access_status::category::blocked;', 'status->result = kalam::access_status::category::ok;'),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='kalam-decoder-mutants-') as tmp:
        for name, relative, case, before, after in MUTATIONS:
            overlay = Path(tmp) / name
            replace(ROOT / relative, overlay / relative, before, after)
            binary = compile_consumer(args.build_dir.resolve(), 'tests/platform/decoder/main.cpp', 'kalam_decoder_test', overlay,
                                      includes=(overlay / 'platform/include',))
            result = subprocess.run([str(binary), case], capture_output=True, text=True)
            output = result.stdout + result.stderr
            assert result.returncode == 1 and 'PLATFORM_DECODER_ASSERT:' in output and 'PLATFORM_DECODER_PASS' not in output, (name, result.returncode, output)
            print('PLATFORM_DECODER_MUTATION_CAUGHT', name, output.strip().splitlines()[-1], flush=True)
    print('PLATFORM_DECODER_MUTATIONS_PASS 8', flush=True)


if __name__ == '__main__':
    main()
