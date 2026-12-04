#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_identity.py
# Created     : 2026-11-13
# Description : Tests for the generated chip identity.
# =============================================================================
import copy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_regmap import ContractError, load
from configuration import resolve, identifier


class IdentityTests(unittest.TestCase):
    def setUp(self):
        self.data = load(Path(__file__).resolve().parents[1]/'regmap.yaml')
        self.defaults = resolve(self.data)

    def test_default_and_all_default_added_instance_golden(self):
        self.assertFalse(self.defaults['canonical'].endswith('\n'))
        self.assertEqual(self.defaults['canonical'], 'Spec v1.2\nkalam-config-1')
        self.assertEqual(self.defaults['config_sha256'], '31204429221fb132cdc5788ec0886decdcebeaeabfd5829eba6ea1e77aa43026')
        records = copy.deepcopy(self.defaults['values']['soc.instances'])
        records.append(dict(name='soc.spim1', ip='spi_master', slot=6))
        result = resolve(self.data, {'parameters':{'soc.instances':records}})
        self.assertTrue(result['variant'])
        self.assertEqual(result['config_sha256'], 'fac1fdd95ffe8bdffbee327191a11541bc1829112c8e09bdbf6e5bad37f55f17')
        self.assertEqual(result['label'], 'Kalam v1.2 variant fac1fdd9')
        self.assertEqual(len(result['records']), 1)
        self.assertTrue(result['records'][0].startswith('soc.instances='))
        self.assertFalse(result['canonical'].endswith('\n'))
        self.assertEqual(resolve(self.data, {'parameters':{'soc.instances':list(reversed(records))}}), result)

    def test_two_non_default_records_golden(self):
        records = copy.deepcopy(self.defaults['values']['soc.instances'])
        records.append(dict(name='soc.spim1', ip='spi_master', slot=6))
        # Literal vector: independent of compact(), inventory() and the emitter.
        expected_records = [
            'soc.dmem_bytes=512',
            'soc.instances=[{"ip":"counters","name":"soc.cnt0","slot":1},'
            '{"ip":"rv32i","name":"soc.cpu0","slot":null},'
            '{"ip":"decoder","name":"soc.decoder","slot":null},'
            '{"ip":"dmem","name":"soc.dmem","slot":null},'
            '{"ip":"gpio","name":"soc.gpio0","slot":0},'
            '{"ip":"i2c_master","name":"soc.i2cm0","slot":4},'
            '{"ip":"i2c_slave","name":"soc.i2cs0","slot":5},'
            '{"ip":"imem","name":"soc.imem","slot":null},'
            '{"ip":"simctl","name":"soc.simctl0","slot":15},'
            '{"ip":"spi_master","name":"soc.spim0","slot":2},'
            '{"ip":"spi_master","name":"soc.spim1","slot":6},'
            '{"ip":"spi_slave","name":"soc.spis0","slot":3}]',
        ]
        expected_canonical = 'Spec v1.2\nkalam-config-1\n' + '\n'.join(expected_records)
        # Reverse parameter insertion, instance order and object-key insertion too.
        reordered = [dict(slot=r['slot'], name=r['name'], ip=r['ip']) for r in reversed(records)]
        for params in [dict([('soc.instances', records), ('soc.dmem_bytes', 512)]),
                       dict([('soc.dmem_bytes', 512), ('soc.instances', reordered)])]:
            with self.subTest(parameters=list(params)):
                result = resolve(self.data, {'parameters':params})
                self.assertEqual(result['records'], expected_records)
                self.assertEqual(result['canonical'], expected_canonical)
                self.assertEqual(result['config_sha256'],
                    '4d79a7df0f87e83fd1c96b4251d5f9746241b39ce21e01f0b44ff4e986fdfd5e')
                self.assertEqual(result['label'], 'Kalam v1.2 variant 4d79a7df')
                self.assertTrue(result['variant'])

    def test_three_non_default_records_golden(self):
        records = copy.deepcopy(self.defaults['values']['soc.instances'])
        records.append(dict(name='soc.spim1', ip='spi_master', slot=6))
        expected_records = [
            'soc.dmem_bytes=512',
            'soc.imem_bytes=512',
            'soc.instances=[{"ip":"counters","name":"soc.cnt0","slot":1},'
            '{"ip":"rv32i","name":"soc.cpu0","slot":null},'
            '{"ip":"decoder","name":"soc.decoder","slot":null},'
            '{"ip":"dmem","name":"soc.dmem","slot":null},'
            '{"ip":"gpio","name":"soc.gpio0","slot":0},'
            '{"ip":"i2c_master","name":"soc.i2cm0","slot":4},'
            '{"ip":"i2c_slave","name":"soc.i2cs0","slot":5},'
            '{"ip":"imem","name":"soc.imem","slot":null},'
            '{"ip":"simctl","name":"soc.simctl0","slot":15},'
            '{"ip":"spi_master","name":"soc.spim0","slot":2},'
            '{"ip":"spi_master","name":"soc.spim1","slot":6},'
            '{"ip":"spi_slave","name":"soc.spis0","slot":3}]',
        ]
        # This order differs from both sorted and reverse-sorted record order.
        params = {'soc.instances': list(reversed(records)), 'soc.dmem_bytes': 512, 'soc.imem_bytes': 512}
        result = resolve(self.data, {'parameters': params})
        self.assertEqual(result['records'], expected_records)
        self.assertEqual(result['canonical'], 'Spec v1.2\nkalam-config-1\n' + '\n'.join(expected_records))
        self.assertEqual(result['config_sha256'],
                         'e95f9fd4f6979fab4e97879462678b7c962678a9413c6ef3c27efbb908905789')
        self.assertEqual(result['label'], 'Kalam v1.2 variant e95f9fd4')
        self.assertTrue(result['variant'])

    def test_remove_move_memory_and_simulation(self):
        records = copy.deepcopy(self.defaults['values']['soc.instances'])
        removed = [r for r in records if r['name']!='soc.spim0']
        moved = copy.deepcopy(records)
        next(r for r in moved if r['name']=='soc.spim0')['slot'] = 6
        results = [resolve(self.data, {'parameters':{'soc.instances':r}}) for r in [removed,moved]]
        self.assertEqual(len({self.defaults['config_sha256'], *(r['config_sha256'] for r in results)}), 3)
        self.assertTrue(all(r['variant'] for r in results))
        for name, domain in [('soc.imem_bytes',[256,512,1024]), ('soc.dmem_bytes',[256,512,1024,2048,4096])]:
            for value in domain:
                with self.subTest(name=name,value=value):
                    r = resolve(self.data, {'parameters':{name:value}})
                    self.assertEqual(r['variant'], value!=self.defaults['values'][name])
        sim = dict(abstraction='rtl', quantum_cycles=17, trace_tx=True, trace_wave=False)
        result = resolve(self.data, {'simulation':sim})
        self.assertEqual(result['simulation'],sim) # Reporting selection is not execution/RTL admission.
        self.assertEqual(result['config_sha256'], self.defaults['config_sha256'])
        self.assertFalse(result['variant'])

    def test_invalid_configuration_refused_before_hash(self):
        records = self.defaults['values']['soc.instances']
        bad = [
            {'parameters':{'soc.imem_bytes':2048}}, {'parameters':{'soc.dmem_bytes':384}},
            {'parameters':{'soc.imem_bytes':True}}, {'parameters':{'soc.clock_hz':25_000_000.0}},
            {'parameters':{'soc.clock_hz':50_000_000}}, {'parameters':{'soc.unknown':0}},
            {'parameters':{'soc.x=1\nsoc.imem_bytes':256}},
            {'parameters':{'soc.instances':records+[dict(records[0])]}},
            {'parameters':{'soc.instances':records+[dict(name='soc.extra',ip='spi_master',slot=2)]}},
            {'parameters':{'soc.instances':records+[dict(name='soc.extra',ip='unknown',slot=6)]}},
            {'parameters':{'soc.instances':records+[dict(name='soc.extra',ip='spi_master',slot=True)]}},
            {'parameters':{'soc.instances':records+[dict(name='soc.bad=1\nx',ip='spi_master',slot=6)]}},
            {'parameters':{'soc.instances':[r for r in records if r['name']!='soc.cpu0']}},
            {'parameters':{'soc.instances':records+[dict(name='soc.SPIM0',ip='spi_master',slot=6)]}},
            {'simulation':{'quantum_cycles':True}}, {'simulation':{'trace_tx':1}},
            {'simulation':{'unknown':True}}, {'parameters':[]}, {'unknown':{}},
        ]
        for i, config in enumerate(bad):
            with self.subTest(i=i), self.assertRaises(ContractError):
                resolve(self.data,config)

    def test_identifier_grammar_refuses_record_delimiters(self):
        for name in ['soc.imem_bytes','soc.spim1','_valid.name_2']:
            identifier(name)
        for name in ['soc.x=1', 'soc.x\nsoc.y', 'soc.é', 'soc..x', 'soc.x-', '', 1]:
            with self.subTest(name=name), self.assertRaises(ContractError):
                identifier(name)


if __name__ == '__main__':
    unittest.main()
