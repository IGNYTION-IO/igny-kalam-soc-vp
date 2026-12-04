#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_g1.py
# Created     : 2026-11-14
# Description : Exercise the CCI readiness command with the managed tools.
# =============================================================================
"""Exercise the public G1 command with real managed tools."""
from pathlib import Path
import json
import subprocess
import sys
import tempfile
import unittest


class ReadinessTest(unittest.TestCase):
    def test_managed_consumer_and_negative_controls(self):
        with tempfile.TemporaryDirectory(prefix='kalam-g1-test-') as tmp:
            build=Path(tmp)/'build'
            result=subprocess.run([sys.executable,'-B',str(Path(__file__).with_name('run.py')),
                                   '--build-dir',str(build)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            report=json.loads((build/'evidence.json').read_text())
            self.assertEqual(report['result'],'G1_PROBE_PASSED')
            self.assertTrue(all(case['verified'] for case in report['cases']))
            self.assertEqual(len(report['cases']),11)
            self.assertEqual({case['name'] for case in report['cases']},{
                'default','preset-19','preset-zero','unconsumed-preset','unmanaged-cmake','host-sdk-prefix',
                'configured-host-include','configured-host-library','compiled-host-headers',
                'runtime-foreign-systemc','runtime-foreign-cci'})


if __name__=='__main__': unittest.main()
