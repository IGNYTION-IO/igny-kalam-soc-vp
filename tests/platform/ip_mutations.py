#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : ip_mutations.py
# Created     : 2026-11-26
# Description : Planted faults in platform binding and identity.
# =============================================================================
"""Require real assertion failures for isolated platform-binding and identity faults."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import tempfile

import run_ip_checks as proof

ROOT = proof.ROOT
BINDINGS = 'platform/include/kalam/platform/ip_bindings.hpp'
MUTATIONS = (
    ('omit_publication', 'platform/include/kalam/platform/skeleton.hpp', 'ut',
     'for (const auto& observer : publication_observers_) observer(cycle, state);', '(void)state;'),
    ('omit_initial_reset', BINDINGS, 'ut', 'participant.view->reset();', '(void)participant.view;'),
    ('omit_retirement', BINDINGS, 'ut', 'participant.retired(1);', 'participant.retired(0);'),
    ('ignore_hold', BINDINGS, 'ut_hold', 'participant.view->set_boot_hold(ctrl.boot_hold);',
     'participant.view->set_boot_hold(false);'),
    ('omit_lt_settlement', BINDINGS, 'lt16', 'for (auto* view : timed_) view->settle(time);', '(void)time;'),
    ('omit_lt_rearm', BINDINGS, 'lt_rearm',
     'for (auto* view : timed_) view->settle(sc_core::sc_time_stamp());', '(void)cycle;'),
    ('ignore_sticky_fault', BINDINGS, 'fault', 'if (!faults_.empty()) {', 'if (false && !faults_.empty()) {'),
    ('settle_before_wait', 'cpu/include/kalam/cpu/views.hpp', 'lt16',
     'if (time > sc_core::sc_time_stamp()) wait(time - sc_core::sc_time_stamp());',
     'services_.settle(result_.cycles); if (time > sc_core::sc_time_stamp()) wait(time - sc_core::sc_time_stamp());'),
)


def replace(path, destination, before, after):
    text = path.read_text()
    assert text.count(before) == 1, (path, 'mutation anchor drift')
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(text.replace(before, after))


def checked(command, cwd):
    result = subprocess.run(command, cwd=cwd, text=True, capture_output=True)
    assert result.returncode == 0, ('compiler/linker failure is not a caught fault', command, result.stdout, result.stderr)


def compile_consumer(build, relative_source, target, destination, *, includes=(), audit=False):
    entries = json.loads((build / 'compile_commands.json').read_text())
    chosen = [e for e in entries if Path(e['file']).resolve() == ROOT / relative_source]
    assert len(chosen) == 1
    entry = chosen[0]
    original = entry.get('arguments') or shlex.split(entry['command'])
    destination.mkdir(parents=True, exist_ok=True)
    obj, binary = destination / 'main.o', destination / 'test'
    command = [original[0], *('-I' + str(path) for path in includes), *original[1:]]
    command[command.index('-o') + 1] = str(obj)
    if audit:
        import importlib.util
        spec = importlib.util.spec_from_file_location('consumer_sdk_audit', ROOT / 'adapters/readiness/g1/audit_headers.py')
        auditor = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(auditor)
        (destination / 'compile_commands.json').write_text(json.dumps([dict(directory=entry['directory'], file=entry['file'], arguments=command)]))
        auditor.audit(destination, proof.common.SDK.resolve())
    checked(command, entry['directory'])
    original_link = shlex.split((build / f'CMakeFiles/{target}.dir/link.txt').read_text())
    link = [str(obj) if token.endswith('.o') else token for token in original_link
            if not token.startswith('-Wl,--dependency-file=')]
    link[link.index('-o') + 1] = str(binary)
    checked(link, build)
    return binary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    with tempfile.TemporaryDirectory(prefix='kalam-platform-ip-mutants-') as tmp:
        scratch = Path(tmp)
        for name, relative, case, before, after in MUTATIONS:
            overlay = scratch / name
            replace(ROOT / relative, overlay / relative, before, after)
            binary = compile_consumer(build, 'tests/platform/ip/main.cpp', 'kalam_ip_binding_test', overlay,
                                      includes=(overlay / 'platform/include', overlay / 'cpu/include'))
            result = subprocess.run([str(binary), case], text=True, capture_output=True)
            output = result.stdout + result.stderr
            assert result.returncode == 1 and 'PLATFORM_IP_ASSERT:' in output and 'PLATFORM_IP_PASS' not in output, (name, output)
            print('PLATFORM_IP_MUTATION_CAUGHT', name, output.strip().splitlines()[-1], flush=True)

        overlay = scratch / 'identity_variant'
        relative = 'platform/include/kalam/platform/configuration.hpp'
        replace(ROOT / relative, overlay / relative, 'generated::variant};', 'false};')
        try:
            proof.identity_checks(overlay / 'build', overlay=overlay)
        except AssertionError:
            output = overlay / 'build/identity-variant'
            assert (output / 'identity').is_file(), 'identity mutant did not compile'
            manifest = json.loads((output / 'spec/generated/manifest.json').read_text())
            result = subprocess.run([str(output / 'identity'), manifest['label'], manifest['config_sha256'], 'true'],
                                    text=True, capture_output=True)
            assert result.returncode == 1, result
        else:
            raise AssertionError('hardcoded default identity variant survived')
        print('PLATFORM_IP_MUTATION_CAUGHT identity_variant', flush=True)

        overlay = scratch / 'record_order'
        config = overlay / 'configuration.py'
        replace(ROOT / 'spec/configuration.py', config, 'for name in sorted(values) if', 'for name in values if')
        script = '''import importlib.util,sys,unittest
from pathlib import Path
root=Path(sys.argv[1]); sys.path[:0]=[str(root/'spec'),str(root/'spec/tests')]
spec=importlib.util.spec_from_file_location('configuration',sys.argv[2])
module=importlib.util.module_from_spec(spec);sys.modules['configuration']=module;spec.loader.exec_module(module)
suite=unittest.defaultTestLoader.loadTestsFromName('test_identity.IdentityTests.test_three_non_default_records_golden')
result=unittest.TextTestRunner().run(suite);sys.exit(0 if result.wasSuccessful() else 1)
'''
        result = subprocess.run([str(proof.common.PYTHON), '-B', '-c', script, str(ROOT), str(config)],
                                text=True, capture_output=True)
        assert result.returncode == 1 and 'AssertionError:' in result.stderr and 'FAILED (failures=1)' in result.stderr, result.stderr
        print('PLATFORM_IP_MUTATION_CAUGHT record_order', flush=True)
    print('PLATFORM_IP_MUTATIONS_PASS 10', flush=True)


if __name__ == '__main__':
    main()
