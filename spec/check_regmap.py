#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : check_regmap.py
# Created     : 2026-11-12
# Description : Check the register contract's structure.
# =============================================================================
"""Check the register contract's structure; this does not prove IP behavior."""

import argparse
import copy
import json
from pathlib import Path
import sys
import unittest
import source_oracle


class ContractError(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise ContractError(message)


def integer(value):
    return type(value) is int


def unique_object(pairs):
    obj = {}
    for key, value in pairs:
        require(key not in obj, f"duplicate key: {key}")
        obj[key] = value
    return obj


def load(path):
    return json.loads(Path(path).read_text(), object_pairs_hook=unique_object)


def validate(data):
    require(data['schema_version'] == 1, 'unsupported schema version')
    require(data['product'] == 'Kalam-SoC', 'unexpected product')
    require(data['source_version'].get('label') == 'Spec v1.2.1', 'source baseline must be Spec v1.2.1')
    require(data['source_version']['selection'] == 'document_title', 'Spec v1.2.1 title must govern')
    require(data['source_version']['title_blocks'] == 'v1.2.1' and
            data['source_version']['page_headers'] == 'absent',
            'Spec v1.2.1 title/header identity changed')
    require(data['spec_default_label'] == 'Kalam v1.2.1', 'wrong spec-default label')
    require(data['contract_status'] == 'audit_candidate', 'candidate status changed')
    counts = dict(TOP=3, MAP=7, CORE=13, KSB=5, MEM=4, BOOT=5, GPIO=2,
                  CNT=6, SIM=1, SPIM=7, SPIS=9, I2CM=8, I2CS=9, CLK=1, RST=4)
    expected_ids = {f'{prefix}-{i:02}' for prefix, count in counts.items() for i in range(1, count + 1)}
    entries = data['requirements']
    require(len(entries) == len(expected_ids) and {r['id'] for r in entries} == expected_ids,
            'Spec v1.2.1 requirement set changed')
    require(all(r['classification'] == ('undefined' if r['id'] == 'MAP-03' else 'specified')
                for r in entries), 'source requirement classification changed')
    question_ids = [q['id'] for q in data['open_questions']]
    require(len(set(question_ids)) == len(question_ids), 'duplicate question')
    known_questions = set(question_ids)
    classifications = set(data['policies']['classification'])
    names, slots, bases = set(), set(), set()
    count = 0
    unknown_resets = 0
    unknown_widths = 0
    for bank in data['banks']:
        name, slot, base = bank['name'], bank['slot'], bank['base']
        require(name not in names, f'duplicate bank: {name}')
        names.add(name)
        require(integer(slot) and 0 <= slot <= 15, f'{name}: invalid slot')
        require(slot not in slots, f'{name}: duplicate slot')
        slots.add(slot)
        require(integer(base) and base == 0x20000000 + 256 * slot,
                f'{name}: base does not match decoder slot')
        require(base not in bases, f'{name}: duplicate base')
        bases.add(base)
        require(bank['access_bytes'] == [4], f'{name}: peripheral must be word only')
        require(bank['window_bytes'] == 256, f'{name}: invalid window')
        offsets, register_names = set(), set()
        for reg in bank['registers']:
            label = f"{name}.{reg['name']}"
            require(reg['name'] not in register_names, f'{label}: duplicate register')
            register_names.add(reg['name'])
            offset = reg['offset']
            require(integer(offset) and offset % 4 == 0 and 0 <= offset <= 252,
                    f'{label}: unaligned or out-of-window offset')
            require(offset not in offsets, f'{label}: duplicate offset')
            offsets.add(offset)
            require(reg['width_bits'] == 32, f'{label}: invalid register width')
            require(reg['access'] in ('rw', 'ro', 'wo', 'mixed'), f'{label}: invalid access')
            require(reg['classification'] in classifications, f'{label}: invalid classification')
            questions = reg['questions']
            require(set(questions) <= known_questions, f'{label}: unknown question reference')
            require(bool(questions) == (reg['classification'] == 'needs_clarification'),
                    f'{label}: classification disagrees with open questions')
            require(bool(reg['references']), f'{label}: missing source reference')
            reset = reg['reset']
            require(reset['kind'] in ('specified', 'unspecified', 'not_storage'),
                    f'{label}: invalid reset kind')
            value = reset['value']
            if reset['kind'] == 'specified':
                require(integer(value) and 0 <= value < 2**32, f'{label}: invalid reset value')
            else:
                require(value is None, f'{label}: unknown/non-storage reset replaced by value')
                if reset['kind'] == 'unspecified':
                    unknown_resets += 1
                    require(bool(questions), f'{label}: unknown reset without question')
                else:
                    require(reg['access'] == 'wo', f'{label}: storage register marked non-storage')
            used, field_names = 0, set()
            require(bool(reg['fields']), f'{label}: no fields')
            for field in reg['fields']:
                require(field['name'] not in field_names, f'{label}: duplicate field')
                field_names.add(field['name'])
                lsb, width = field['lsb'], field['width']
                require(integer(lsb) and 0 <= lsb < 32, f'{label}: invalid field position')
                require(field['access'] in ('rw', 'ro', 'wo', 'w1c'), f'{label}: invalid field access')
                require(reg['access'] == 'mixed' or field['access'] == reg['access'],
                        f'{label}: field access disagrees with register')
                if width is None:
                    unknown_widths += 1
                    require(bool(questions), f'{label}: unknown field width without question')
                    continue
                require(integer(width) and 0 < width <= 32 and lsb + width <= 32,
                        f'{label}: field outside register')
                mask = ((1 << width) - 1) << lsb
                require(used & mask == 0, f'{label}: overlapping fields')
                used |= mask
            if reset['kind'] == 'specified' and all(f['width'] is not None for f in reg['fields']):
                require(reset['value'] & ~used == 0, f'{label}: reset sets unnamed bits')
            require(bool(reg['read_effect']) and bool(reg['write_effect']), f'{label}: missing access effects')
            count += 1
    parameter_names = [p['name'] for p in data['parameters']]
    require(len(parameter_names) == len(set(parameter_names)), 'duplicate parameter')
    for param in data['parameters']:
        require(param['parameter_class'] in ('spec', 'structural', 'behavioral'), 'invalid parameter class')
        allowed = param['allowed_values']
        require(allowed is None or (isinstance(allowed, list) and allowed and
                len(allowed) == len(set(allowed)) and param['default'] in allowed),
                'invalid parameter domain')
        require(set(param.get('questions', [])) <= known_questions, 'unknown parameter question')
    parameters = {p['name']: p for p in data['parameters']}
    require(parameters['IMEM_BYTES']['allowed_values'] == [256, 512, 1024], 'MAP-05 IMEM domain changed')
    require(parameters['DMEM_BYTES']['allowed_values'] == [256, 512, 1024, 2048, 4096],
            'MAP-05 DMEM domain changed')
    require(parameters['IMEM_BYTES']['specified_maximum'] == 1024, 'MAP-05 IMEM maximum changed')
    require(parameters['DMEM_BYTES']['specified_maximum'] == 4096, 'MAP-05 DMEM maximum changed')
    free = sorted(set(range(16)) - slots)
    require(data['address_decode']['free_instance_slots'] == free, 'free slots disagree with bank slots')
    require(data['address_decode']['unselected_peripheral_slots'] == free,
            'unselected slots disagree with bank slots')
    require(data['address_decode']['unselected_top_nibbles'] == list(range(3, 16)),
            'unselected top nibbles changed')
    require(data['address_decode']['ignored_peripheral_bits'] == [27, 12], 'MAP-01 alias bits changed')
    require(data['policies']['peripheral_subword']['classification'] == 'undefined',
            'undefined subword access given behavior')
    require(data['policies']['unmapped'] == dict(classification='specified', read=0, write='ignore',
                                               halts=False, references=['MAP-02']),
            'MAP-02 unmapped behavior changed')
    require(data['policies']['registerless_offsets'] == dict(classification='specified', read=0,
            write='ignore', halts=False, references=['MAP-06']), 'MAP-06 hole behavior changed')
    imem = next(m for m in data['memories'] if m['name'] == 'imem')
    require(imem['load_store'] is False and imem['load_store_result'] == dict(
        classification='specified', read=0, write='ignore', halts=False,
        references=['MAP-07', 'MAP-02']), 'MAP-07 IMEM data access changed')
    require(data['policies']['access']['ro'] == 'read_only_writes_ignored_without_read_effect',
            'Spec v1.2.1 RO access rule changed')
    require(data['policies']['access']['wo'] == 'write_only_reads_zero', 'Spec v1.2.1 WO access rule changed')
    for bank in data['banks']:
        require(bank['reserved_bits'] == 'read_zero_ignore_write', 'chip-wide reserved-bit rule changed')
        require(bank['undefined_offsets'] == 'read_zero_ignore_write_no_halt', 'MAP-06 bank holes changed')
        for reg in bank['registers']:
            if reg['access'] == 'wo':
                require(reg['read_effect'] == 'zero', 'WO read must return zero')
            if reg['access'] == 'ro':
                require(reg['write_effect'] == 'ignore_without_read_effect', 'RO write must have no effect')
    source_oracle.check(data, require)
    return dict(banks=len(names), registers=count, unknown_resets=unknown_resets,
                unknown_field_widths=unknown_widths)


class Checks(unittest.TestCase):
    def setUp(self):
        self.data = load(Path(__file__).with_name('regmap.yaml'))

    def test_candidate(self):
        self.assertEqual(validate(self.data)['registers'], 51)

    def test_mutations_are_rejected(self):
        mutations = {
            'duplicate slot': lambda d: d['banks'][1].update(slot=0),
            'wrong base': lambda d: d['banks'][0].update(base=0x20001000),
            'duplicate offset': lambda d: d['banks'][0]['registers'][1].update(offset=0),
            'unaligned offset': lambda d: d['banks'][0]['registers'][0].update(offset=1),
            'out-of-window offset': lambda d: d['banks'][0]['registers'][0].update(offset=256),
            'field overlap': lambda d: d['banks'][2]['registers'][0]['fields'][1].update(lsb=0),
            'field overflow': lambda d: d['banks'][0]['registers'][0]['fields'][0].update(width=33),
            'negative reset': lambda d: d['banks'][0]['registers'][0]['reset'].update(value=-1),
            'answered reset made unknown': lambda d: d['banks'][1]['registers'][0]['reset'].update(kind='unspecified', value=None),
            'stale question': lambda d: d['banks'][2]['registers'][1].update(questions=['Q04']),
            'unknown question': lambda d: d['banks'][0]['registers'][2].update(questions=['Q999']),
            'subword defined': lambda d: d['policies']['peripheral_subword'].update(classification='specified'),
            'unmapped fault': lambda d: d['policies']['unmapped'].update(halts=True),
            'invalid field access': lambda d: d['banks'][0]['registers'][0]['fields'][0].update(access='ro'),
            'selected slot listed free': lambda d: d['address_decode']['free_instance_slots'].append(5),
            'selected slot listed unselected': lambda d: d['address_decode']['unselected_peripheral_slots'].append(5),
            'lost alias bits': lambda d: d['address_decode'].update(ignored_peripheral_bits=[27,16]),
            'oversize IMEM': lambda d: next(p for p in d['parameters'] if p['name']=='IMEM_BYTES').update(allowed_values=[256,512,1024,2048]),
            'IMEM readable by LSU': lambda d: d['memories'][0].update(load_store=True),
            'unknown WO read restored': lambda d: d['banks'][2]['registers'][2].update(read_effect='needs_clarification'),
            'lost clarified requirement': lambda d: d['requirements'].pop(),
            'duplicate requirement': lambda d: d['requirements'].append(copy.deepcopy(d['requirements'][0])),
        }
        for name, mutate in mutations.items():
            with self.subTest(name=name):
                candidate = copy.deepcopy(self.data)
                mutate(candidate)
                with self.assertRaises(ContractError):
                    validate(candidate)

    def test_duplicate_json_keys_are_rejected(self):
        with self.assertRaisesRegex(ContractError, 'duplicate key'):
            json.loads('{"offset": 0, "offset": 4}', object_pairs_hook=unique_object)

    def test_stale_title_or_running_header_is_rejected(self):
        for field, value in [('title_blocks', 'v1.1'), ('page_headers', 'v0.1')]:
            candidate = copy.deepcopy(self.data)
            candidate['source_version'][field] = value
            with self.subTest(field=field), self.assertRaisesRegex(ContractError, 'Spec v1.2.1'):
                validate(candidate)

    def test_superseded_source_baseline_is_rejected(self):
        candidate = copy.deepcopy(self.data)
        candidate['source_version']['label'] = 'Spec v1.0'
        with self.assertRaisesRegex(ContractError, 'Spec v1.2.1'):
            validate(candidate)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path', nargs='?', default=Path(__file__).with_name('regmap.yaml'))
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args()
    if args.selftest:
        result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(Checks))
        return 0 if result.wasSuccessful() else 1
    try:
        result = validate(load(args.path))
    except (ContractError, KeyError, TypeError, ValueError, OSError) as error:
        print(f'INVALID CONTRACT: {error}', file=sys.stderr)
        return 1
    print(json.dumps(dict(result='STRUCTURE_VALID', **result), sort_keys=True))
    print('Spec v1.2.1 metadata only. No executable IP claim.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
