#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : generate.py
# Created     : 2026-11-27
# Description : Generate a CCI-selectable SystemC wrapper and verify its ports.
# =============================================================================
"""Generate a CCI-selectable SystemC wrapper; verify ports with managed Verilator."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


def require(condition, message, kind='PORT_DESCRIPTION_REFUSED'):
    if not condition:
        raise ValueError(f'{kind}: {message}')


def identifier(value):
    # Use names safely as both SV and C++ identifiers. Reserved names are refused
    # again by the compilers; these names collide with generated wrapper members.
    require(isinstance(value, str) and re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*', value)
            and value not in {'view', 'model_', 'student_', 'name', 'final', 'rtl'},
            f'unsupported identifier {value!r}')
    return value


def fields(value, expected):
    require(isinstance(value, dict) and set(value) == set(expected),
            f'expected fields {expected}, got {value!r}')


def load_description(path):
    data = json.loads(path.read_text())
    fields(data, ('schema', 'wrapper', 'provenance', 'clock', 'ports', 'views'))
    require(type(data['schema']) is int and data['schema'] == 1, 'schema must be 1')
    identifier(data['wrapper'])
    require(isinstance(data['provenance'], str) and data['provenance'].strip(), 'port provenance is required')
    require(isinstance(data['ports'], list) and data['ports'], 'ports must be a nonempty list')
    names = set()
    for port in data['ports']:
        fields(port, ('name', 'direction', 'width'))
        name = identifier(port['name'])
        require(name not in names and name != data['wrapper'], f'duplicate or colliding port {name}')
        names.add(name)
        require(port['direction'] in ('in', 'out'), f'{name}: only input/output ports are supported')
        require(type(port['width']) is int and 1 <= port['width'] <= 64, f'{name}: width must be 1..64')
    require(any(p == dict(name=data['clock'], direction='in', width=1) for p in data['ports']),
            'clock must name a one-bit input')
    fields(data['views'], ('model', 'student'))
    for view in data['views'].values():
        fields(view, ('module', 'sources'))
        identifier(view['module'])
        require(isinstance(view['sources'], list) and view['sources'], 'each view needs source paths')
        for source in view['sources']:
            require(isinstance(source, str) and source and not any(c in source for c in '\n\r;'), 'invalid source path')
    return data


def managed_verilator(tool):
    expected = Path.home() / 'Crucible/tools/verilator/5.052/tool_bin/verilator'
    require(tool.is_file() and tool.resolve() == expected.resolve(), 'select the managed Verilator 5.052 shim', 'KALAM_PIN_REFUSED')
    version = subprocess.run([str(tool), '--version'], text=True, capture_output=True, check=True)
    require(version.stdout.startswith('Verilator 5.052 '), 'Verilator version must be 5.052', 'KALAM_PIN_REFUSED')


def parsed_ports(tool, view, output):
    tree = output / (view['prefix'] + '.tree.json')
    env = os.environ.copy()
    # The managed shim supplies its own VERILATOR_ROOT. No host compiler search
    # is involved in the JSON-only frontend.
    result = subprocess.run([str(tool), '--json-only', '-Wall', '--top-module', view['module'],
                             '--json-only-output', str(tree), '--Mdir', str(output), *view['sources']],
                            text=True, capture_output=True, env=env, timeout=30)
    require(result.returncode == 0, result.stdout + result.stderr, 'PORT_CONTRACT_REFUSED')
    root = json.loads(tree.read_text())
    modules = [m for m in root['modulesp'] if m.get('name') == view['module']]
    require(len(modules) == 1, f'cannot identify top {view["module"]}', 'PORT_CONTRACT_REFUSED')
    types = {t['addr']: t for table in root['miscsp'] if table['type'] == 'TYPETABLE' for t in table['typesp']}
    ports = []
    for var in modules[0]['stmtsp']:
        if var.get('isPrimaryIO'):
            dtype = types[var['dtypep']]
            require(dtype['type'] == 'BASICDTYPE' and dtype.get('keyword') in ('logic', 'bit')
                    and not dtype.get('signed') and var.get('direction') in ('INPUT', 'OUTPUT'),
                    f'unsupported port type: {var["name"]}', 'PORT_CONTRACT_REFUSED')
            bounds = dtype.get('range', '0:0').split(':')
            require(len(bounds) == 2 and all(x.isdigit() for x in bounds), 'unsupported packed range', 'PORT_CONTRACT_REFUSED')
            width = abs(int(bounds[0]) - int(bounds[1])) + 1
            ports.append(dict(name=var['name'], direction={'INPUT': 'in', 'OUTPUT': 'out'}[var['direction']], width=width))
    return ports


def render(data):
    wrapper = data['wrapper']
    lines = ['// Generated from a checked port description. Do not edit.', '#pragma once',
             '#include <kalam/verilator/selection.hpp>', '#include <memory>']
    for view in data['views'].values():
        if view['available']:
            lines.append(f'#include "{view["prefix"]}.h"')
    lines += ['namespace kalam::rtl {', f'class {wrapper} final : public selected_module {{', 'public:']
    for port in data['ports']:
        kind = 'bool' if port['width'] == 1 else f'sc_dt::sc_uint<{port["width"]}>'
        name = port['name']
        lines.append(f'    sc_core::sc_{port["direction"]}<{kind}> {name}{{"{name}"}};')
    model, student = (str(data['views'][v]['available']).lower() for v in ('model', 'student'))
    lines += [f'    explicit {wrapper}(sc_core::sc_module_name name)',
              f'        : selected_module(name, {model}, {student}) {{']
    for key, view in data['views'].items():
        if view['available']:
            lines += [f'        if (view.get_value() == "{key}") {{',
                      f'            auto rtl = std::make_unique<{view["prefix"]}>("rtl");']
            lines += [f'            rtl->{p["name"]}({p["name"]});' for p in data['ports']]
            lines += [f'            {key}_ = std::move(rtl);', '        }']
    lines += ['    }', f'    ~{wrapper}() override {{']
    for key, view in data['views'].items():
        if view['available']:
            lines.append(f'        if ({key}_) {key}_->final();')
    lines += ['    }', 'private:']
    for key, view in data['views'].items():
        if view['available']:
            lines.append(f'    std::unique_ptr<{view["prefix"]}> {key}_;')
    lines += ['};', '}']
    # This comment also makes the missing-source policy visible in generated assets.
    lines.insert(1, '// Unavailable selected view: MISSING_RTL_SOURCE at elaboration.')
    return '\n'.join(lines) + '\n'


def generate(description, output, tool):
    managed_verilator(tool)
    data = load_description(description)
    output.mkdir(parents=True, exist_ok=True)
    for key, view in data['views'].items():
        view['sources'] = [str((description.parent / s).resolve()) for s in view['sources']]
        view['available'] = all(Path(s).is_file() for s in view['sources'])
        view['prefix'] = 'V' + data['wrapper'] + '_' + key
        if view['available']:
            actual = parsed_ports(tool, view, output)
            require(sorted(actual, key=lambda p: p['name']) == sorted(data['ports'], key=lambda p: p['name']),
                    f'{key}: description differs from parsed ports: {actual}', 'PORT_CONTRACT_REFUSED')
        view['source_sha256'] = {s: hashlib.sha256(Path(s).read_bytes()).hexdigest() for s in view['sources'] if Path(s).is_file()}
    data['description_sha256'] = hashlib.sha256(description.read_bytes()).hexdigest()
    (output / (data['wrapper'] + '.hpp')).write_text(render(data))
    (output / 'main.cpp').write_text(f'#include "{data["wrapper"]}.hpp"\n')
    (output / 'manifest.json').write_text(json.dumps(data, indent=2, sort_keys=True) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--description', type=Path, required=True)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--verilator', type=Path, required=True)
    args = parser.parse_args()
    try:
        generate(args.description.resolve(), args.output_dir.resolve(), args.verilator)
    except (ValueError, OSError, KeyError, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
