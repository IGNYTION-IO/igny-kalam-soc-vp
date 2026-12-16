# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : configuration.py
# Created     : 2026-11-13
# Description : Build-time composition validation and chip identity.
# =============================================================================
"""Shared build-time composition validation and chip identity (no CCI runtime)."""
import hashlib
import json
import re

from check_regmap import require

NAME = re.compile(r'[A-Za-z_][A-Za-z0-9_]*(?:\.[A-Za-z_][A-Za-z0-9_]*)*', re.ASCII)
DOMAIN = 'Spec v1.2.1\nkalam-config-1'


def compact(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=False, allow_nan=False, separators=(',', ':'))


def identifier(name):
    require(type(name) is str and NAME.fullmatch(name) is not None, 'invalid dotted identifier')


def inventory(records, profile):
    require(type(records) is list and records, 'instance inventory must be a nonempty list')
    names, slots, result = set(), set(), []
    fixed = {r['name']: r for r in profile['default_instances'] if r['slot'] is None}
    for r in records:
        require(type(r) is dict and set(r) == {'name', 'ip', 'slot'}, 'invalid instance record')
        identifier(r['name'])
        # A physical instance is one direct child; prevents emitted macro-name collisions.
        require(r['name'].startswith('soc.') and r['name'].count('.') == 1, 'instance must be soc.<name>')
        require(r['name'] not in names, 'duplicate instance name')
        names.add(r['name'])
        require(type(r['ip']) is str, 'invalid IP kind')
        if r['slot'] is None:
            require(r['name'] in fixed and r == fixed[r['name']], 'unsupported non-peripheral instance')
        else:
            require(r['ip'] in profile['ip_banks'], 'unsupported peripheral IP kind')
            require(type(r['slot']) is int and 0 <= r['slot'] <= 15, 'invalid peripheral slot')
            require(r['slot'] not in slots, 'peripheral slot collision')
            slots.add(r['slot'])
        result.append(dict(r))
    require(all(name in names for name in fixed), 'required CPU/memory/decoder instance missing')
    require(len({r['name'].upper() for r in result}) == len(result), 'generated identifier collision')
    return sorted(result, key=lambda r: r['name'])


def resolve(data, config=None):
    config = {} if config is None else config
    require(type(config) is dict and set(config) <= {'parameters', 'simulation'}, 'unknown configuration section')
    params = config.get('parameters', {})
    require(type(params) is dict, 'parameters must be a map')
    for name in params:
        identifier(name)  # Validate before any serialization, including unknown names.
    profile = data['generation']
    require(profile['schema_version'] == 1 and profile['serializer_revision'] == 1, 'unsupported generation schema')
    require(set(params) <= set(profile['global_parameters']) | {'soc.instances'}, 'unknown/unconsumed parameter')
    definitions = {p['name']: p for p in data['parameters']}
    defaults, values = {}, {}
    for name, symbol in profile['global_parameters'].items():
        identifier(name)
        definition = definitions[symbol]
        defaults[name] = definition['default']
        value = params.get(name, defaults[name])
        require(type(value) is type(defaults[name]), f'{name}: wrong type')
        allowed = definition['allowed_values'] or [defaults[name]]
        require(value in allowed, f'{name}: outside admitted domain')
        values[name] = value
    defaults['soc.instances'] = inventory(profile['default_instances'], profile)
    values['soc.instances'] = inventory(params.get('soc.instances', defaults['soc.instances']), profile)
    simulation = config.get('simulation', {})
    require(type(simulation) is dict and set(simulation) <= {'abstraction', 'quantum_cycles', 'trace_tx', 'trace_wave'},
            'unknown simulation control')
    for key, value in simulation.items():
        if key == 'abstraction':
            require(type(value) is str and value in ('ut', 'lt', 'cx', 'rtl'), 'invalid abstraction')
        elif key == 'quantum_cycles':
            require(type(value) is int and value > 0, 'invalid quantum')
        else:
            require(type(value) is bool, 'trace control must be boolean')
    records = [f'{name}={compact(values[name])}' for name in sorted(values) if values[name] != defaults[name]]
    canonical = DOMAIN + ('\n' + '\n'.join(records) if records else '')
    digest = hashlib.sha256(canonical.encode('utf-8')).hexdigest()
    variant = values != defaults
    label = data['spec_default_label'] + (f' variant {digest[:8]}' if variant else '')
    return dict(label=label, variant=variant, config_sha256=digest, canonical=canonical,
                records=records, values=values, defaults=defaults, simulation=simulation)
