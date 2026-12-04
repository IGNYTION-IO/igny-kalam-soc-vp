#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_generator.py
# Created     : 2026-11-27
# Description : Exercise the wrapper generator with real Verilator.
# =============================================================================
"""Exercise the real generator with the fixture port description and real Verilator."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / 'tests/rtl'
GENERATOR = ROOT / 'adapters/verilator/generate.py'
VERILATOR = Path.home() / 'Crucible/tools/verilator/5.052/tool_bin/verilator'


class GeneratorTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='kalam-rtl-generator-')
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.description = json.loads((FIXTURE / 'probe.json').read_text())
        for name in ('probe_model.sv', 'probe_student.sv'):
            (self.directory / name).write_bytes((FIXTURE / name).read_bytes())

    def run_generator(self, description=None, tool=VERILATOR):
        source = self.directory / 'ports.json'
        source.write_text(json.dumps(description or self.description))
        return subprocess.run([sys.executable, '-B', str(GENERATOR), '--description', str(source),
                               '--output-dir', str(self.directory / 'generated'),
                               '--verilator', str(tool)], capture_output=True, text=True)

    def test_description_generates_shared_clock_wrapper(self):
        result = self.run_generator()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        header = (self.directory / 'generated/probe_wrapper.hpp').read_text()
        self.assertIn('rtl->clk_i(clk_i)', header)
        self.assertNotIn('sc_clock', header)
        manifest = json.loads((self.directory / 'generated/manifest.json').read_text())
        self.assertTrue(manifest['views']['model']['available'])
        self.assertTrue(manifest['views']['student']['available'])

    def test_ports_must_match_real_module(self):
        for field, value in (('width', 7), ('direction', 'in'), ('name', 'invented_o')):
            with self.subTest(field=field):
                description = copy.deepcopy(self.description)
                description['ports'][4][field] = value
                result = self.run_generator(description)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('PORT_CONTRACT_REFUSED', result.stderr)

    def test_missing_student_is_recorded_for_elaboration(self):
        (self.directory / 'probe_student.sv').unlink()
        result = self.run_generator()
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = json.loads((self.directory / 'generated/manifest.json').read_text())
        self.assertFalse(manifest['views']['student']['available'])
        self.assertIn('MISSING_RTL_SOURCE', (self.directory / 'generated/probe_wrapper.hpp').read_text())

    def test_signed_and_unpacked_ports_are_refused(self):
        for declaration in ('logic signed [7:0] step_i', 'logic [7:0] step_i [2]'):
            with self.subTest(declaration=declaration):
                original = (FIXTURE / 'probe_model.sv').read_text()
                (self.directory / 'probe_model.sv').write_text(original.replace('logic [7:0] step_i', declaration))
                result = self.run_generator()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('PORT_CONTRACT_REFUSED', result.stderr)

    def test_non_integral_ports_and_empty_provenance_are_refused(self):
        for kind in ('real', 'time'):
            text = f'module typed(input logic clk_i, input {kind} value_i, output logic q_o); assign q_o = (value_i != 0) ^ clk_i; endmodule\n'
            (self.directory / 'typed.sv').write_text(text)
            description = copy.deepcopy(self.description)
            description['ports'] = [dict(name='clk_i', direction='in', width=1), dict(name='value_i', direction='in', width=1 if kind == 'real' else 64), dict(name='q_o', direction='out', width=1)]
            description['views'] = {v: dict(module='typed', sources=['typed.sv']) for v in ('model', 'student')}
            result = self.run_generator(description)
            self.assertNotEqual(result.returncode, 0, kind)
            self.assertIn('PORT_CONTRACT_REFUSED', result.stderr)
        self.description['provenance'] = '   '
        result = self.run_generator()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('PORT_DESCRIPTION_REFUSED', result.stderr)

    def test_unknown_fields_duplicate_ports_and_bad_clock(self):
        for mutate in (lambda d: d.update(typo=True),
                       lambda d: d['ports'].append(d['ports'][0]),
                       lambda d: d.update(clock='value_o'),
                       lambda d: d['ports'][3].update(width=True)):
            description = copy.deepcopy(self.description)
            mutate(description)
            result = self.run_generator(description)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('PORT_DESCRIPTION_REFUSED', result.stderr)

    def test_unmanaged_tool_is_refused(self):
        result = self.run_generator(tool=Path('/usr/bin/verilator'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('KALAM_PIN_REFUSED', result.stderr)


if __name__ == '__main__':
    unittest.main()
