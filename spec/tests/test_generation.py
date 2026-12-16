#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_generation.py
# Created     : 2026-11-13
# Description : Exercise the generation command, including output isolation.
# =============================================================================
"""Exercise the public generation command, including output isolation."""
import json
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import re
import zipfile
import os

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from source_oracle import expected_registers, LAYOUT

ROOT = Path(__file__).resolve().parents[2]
CXX = os.environ.get('KALAM_TEST_CXX','g++')
CC = os.environ.get('KALAM_TEST_CC','gcc')


class GenerationTests(unittest.TestCase):
    def test_compiled_peripheral_inventory_matches_resolved_profile(self):
        defaults = json.loads((ROOT/'spec/regmap.yaml').read_text())['generation']['default_instances']
        moved = [dict(r, slot=6) if r['name'] == 'soc.gpio0' else r for r in defaults]
        moved.append(dict(name='soc.gpio1', ip='gpio', slot=0))
        for instances in (defaults, moved, [r for r in defaults if r['slot'] is None]):
            with self.subTest(instances=instances), tempfile.TemporaryDirectory() as tmp:
                tmp = Path(tmp)
                config = tmp/'config.json'
                config.write_text(json.dumps({'parameters': {'soc.instances': instances}}))
                subprocess.run([sys.executable, '-B', str(ROOT/'spec/generate.py'), '--config', str(config), '--out', str(tmp)],
                               check=True, capture_output=True)
                manifest = json.loads((tmp/'spec/generated/manifest.json').read_text())
                source = tmp/'inspect.cpp'
                source.write_text('''#include <kalam/regs/generated/banks.hpp>
#include <iostream>
int main() {
    for (const auto* bank : kalam::regs::generated::peripheral_banks)
        std::cout << bank->instance << ' ' << bank->ip << ' ' << bank->slot << ' ' << bank->base << '\\n';
}
''')
                binary = tmp/'inspect'
                subprocess.run([CXX, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I'+str(ROOT/'spec/include'),
                                '-I'+str(tmp/'spec/generated/include'), str(source), '-o', str(binary)], check=True, capture_output=True)
                actual = subprocess.run([str(binary)], check=True, text=True, capture_output=True).stdout.splitlines()
                expected = [f"{r['name']} {r['ip']} {r['slot']} {0x20000000+r['slot']*256}"
                            for r in manifest['values']['soc.instances'] if r['slot'] is not None]
                self.assertEqual(actual, expected)

    def test_cpp_variant_flag_matches_generated_identity(self):
        for variant in (False, True):
            with self.subTest(variant=variant), tempfile.TemporaryDirectory() as tmp:
                config = Path(tmp) / 'config.json'
                config.write_text(json.dumps({'parameters': {'soc.dmem_bytes': 512}} if variant else {}))
                result = subprocess.run([sys.executable, '-B', str(ROOT / 'spec/generate.py'),
                                         '--config', str(config), '--out', str(Path(tmp) / 'out')],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                header = (Path(tmp) / 'out/spec/generated/include/kalam/regs/generated/banks.hpp').read_text()
                self.assertIn('inline constexpr bool variant = ' + str(variant).lower() + ';', header)
                self.assertIn('peripheral_banks', header)
                manifest = json.loads((Path(tmp) / 'out/spec/generated/manifest.json').read_text())
                for name in ('imem_bytes', 'dmem_bytes', 'clock_hz'):
                    self.assertIn(f'inline constexpr unsigned {name} = {manifest["values"]["soc." + name]}u;', header)

    def test_default_generation_and_staleness(self):
        with tempfile.TemporaryDirectory() as tmp:
            cmd = [sys.executable, '-B', str(ROOT / 'spec/generate.py'), '--out', tmp]
            result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            manifest = json.loads((Path(tmp) / 'spec/generated/manifest.json').read_text())
            self.assertEqual(manifest['label'], 'Kalam v1.2.1')
            self.assertFalse(manifest['variant'])
            self.assertEqual(subprocess.run(cmd + ['--check'], capture_output=True).returncode, 0)
            header = Path(tmp) / 'fw/kalam.h'
            header.write_text(header.read_text() + '// stale\n')
            result = subprocess.run(cmd + ['--check'], capture_output=True, text=True)
            self.assertEqual(result.returncode, 1)
            self.assertIn('STALE fw/kalam.h', result.stderr)

    def test_variant_outputs_do_not_overwrite_default(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = Path(tmp)/'variant.json'
            config.write_text(json.dumps({'parameters':{'soc.dmem_bytes':512}}))
            baseline = (ROOT/'fw/kalam.h').read_bytes()
            base_cmd = [sys.executable,'-B',str(ROOT/'spec/generate.py'),'--config',str(config)]
            result = subprocess.run(base_cmd, capture_output=True, text=True)
            self.assertEqual(result.returncode,1)
            self.assertIn('explicit build directory',result.stderr)
            cmd = base_cmd+['--out',str(Path(tmp)/'build')]
            result = subprocess.run(cmd,capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            manifest = json.loads((Path(tmp)/'build/spec/generated/manifest.json').read_text())
            self.assertTrue(manifest['variant'])
            self.assertEqual(manifest['records'], ['soc.dmem_bytes=512'])
            self.assertIn('variant', (Path(tmp)/'build/fw/kalam.h').read_text())
            self.assertEqual((ROOT/'fw/kalam.h').read_bytes(),baseline)

    def test_all_emitted_fields_against_spec_oracle(self):
        header = (ROOT/'fw/kalam.h').read_text()
        sv = (ROOT/'rtl/pkg/kalam_regmap_pkg.sv').read_text()
        c_values = {k:int(v,16) for k,v in re.findall(r'^#define (\w+) (0x[0-9a-f]+)u$',header,re.M)}
        sv_values = {k:int(v,16) for k,v in re.findall(r"^localparam logic \[31:0\] (\w+) = 32'h([0-9a-f]+);$",sv,re.M)}
        self.assertEqual(c_values,sv_values)
        layout = {bank:(name,slot) for bank,name,_,slot in LAYOUT}
        for bank,name,offset,access,reset,fields in expected_registers():
            instance,slot = layout[bank]
            prefix = 'SOC_'+instance.upper()+'_'+name
            self.assertEqual(c_values[prefix+'_ADDR'],0x20000000+slot*256+offset)
            self.assertEqual(c_values[prefix+'_OFFSET'],offset)
            if reset is not None:
                self.assertEqual(c_values[prefix+'_RESET'],reset)
            else:
                self.assertNotIn(prefix+'_RESET',c_values)
            for field,bit,width,_ in fields:
                self.assertEqual(c_values[prefix+'_'+field+'_MASK'], ((1<<width)-1)<<bit)
                self.assertEqual(c_values[prefix+'_'+field+'_SHIFT'],bit)
                self.assertEqual(c_values[prefix+'_'+field+'_WIDTH'],width)
        self.assertEqual(c_values['IMEM_BYTES'],1024)
        self.assertEqual(c_values['DMEM_BYTES'],256)

    def test_compiled_cpp_descriptors_against_spec_oracle(self):
        with tempfile.TemporaryDirectory() as tmp:
            executable = Path(tmp)/'inspect'
            subprocess.run([CXX,'-std=c++17','-Wall','-Wextra','-Werror',
                '-I'+str(ROOT/'spec/include'),'-I'+str(ROOT/'spec/generated/include'),
                str(ROOT/'spec/tests/inspect.cpp'),'-o',str(executable)],check=True,capture_output=True)
            actual = subprocess.run([str(executable)],check=True,capture_output=True,text=True).stdout.splitlines()
        expected = []
        modes = dict(rw=0,ro=1,wo=2,mixed=3,w1c=4)
        layout = {bank:(name,slot) for bank,name,_,slot in LAYOUT}
        for bank,name,offset,access,reset,fields in expected_registers():
            instance,slot = layout[bank]
            masks = [sum(((1<<width)-1)<<bit for _,bit,width,a in fields if pred(a)) for pred in
                     [lambda a:a!='wo', lambda a:a=='rw', lambda a:a=='w1c']]
            expected.append(' '.join(map(str,['soc.'+instance,name,0x20000000+slot*256+offset,
                modes[access],0 if reset is not None else 2,reset or 0,*masks])))
            expected += [' '.join(map(str,['field',f,bit,width,modes[a]])) for f,bit,width,a in fields]
        self.assertEqual(actual,expected)


if __name__ == '__main__':
    unittest.main()
