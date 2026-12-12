#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run.py
# Created     : 2026-11-14
# Description : Build and prove CCI readiness against the pinned SystemC kernel.
# =============================================================================
"""Build and prove CCI readiness against the SystemC kernel igny installs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

SOURCE=Path(__file__).resolve().parent
ROOT=SOURCE.parents[2]
TOOLS=Path.home()/'Crucible/tools'
SDK=TOOLS/'systemc/3.0.2/systemc'
CMAKE=TOOLS/'cmake/4.4.5/tool_bin/cmake'
MAKE=TOOLS/'make/4.4.1/tool_bin/make'


def digest(path): return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def require(condition,message):
    if not condition: raise ValueError(message)


def linked_paths(output):
    found={}
    for line in output.splitlines():
        name=line.strip().split()[0] if line.strip() else ''
        kind='systemc' if name.startswith('libsystemc') else 'cci' if name.startswith('libcci.') else None
        if kind:
            require(kind not in found and '=>' in line and 'not found' not in line,'unexpected/missing/duplicate runtime library')
            found[kind]=str(Path(line.split('=>',1)[1].strip().split()[0]).resolve())
    require(set(found)=={'cci','systemc'},'expected both dynamic CCI and SystemC dependencies')
    return found


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir',required=True,type=Path)
    parser.add_argument('--cmake',type=Path,default=CMAKE)
    parser.add_argument('--make',type=Path,default=MAKE)
    parser.add_argument('--systemc-root',type=Path,default=SDK)
    parser.add_argument('--cxx',type=Path,default=Path('/usr/bin/g++'))
    args=parser.parse_args()
    build=args.build_dir.resolve()
    try:
        require(args.cmake.resolve()==CMAKE.resolve(),'G1_TOOL_REFUSED: select CMake 4.4.5 as igny installs it')
        require(args.make.resolve()==MAKE.resolve(),'G1_TOOL_REFUSED: select Make 4.4.1 as igny installs it')
        require(args.systemc_root.resolve()==SDK.resolve(),'G1_TOOL_REFUSED: select the SystemC SDK igny installs')
        for p in [args.cmake,args.make,args.cxx,SDK/'lib/libcci.so.1.0.2',SDK/'lib/libsystemc.so.3.0.2']:
            require(p.is_file(),f'missing prerequisite: {p}')
        require(build.is_relative_to(Path('/tmp')) and not build.exists(),'build directory must be new and under /tmp')
    except ValueError as error:
        print(error,file=sys.stderr)
        return 2
    build.mkdir(parents=True)
    report=dict(result='G1_PROBE_FAILED',scope='CCI_consumer_readiness_linux_only',source_baseline='Spec v1.2',
                source_hashes={str(p.relative_to(ROOT)):digest(p) for p in sorted(SOURCE.iterdir()) if p.is_file()},
                commands=[],cases=[])
    report['source_hashes']['cmake/KalamSystemC.cmake']=digest(ROOT/'cmake/KalamSystemC.cmake')

    def command(argv,*,env=None):
        argv=[str(p) for p in argv]
        result=subprocess.run(argv,capture_output=True,text=True,env=env,timeout=60)
        report['commands'].append(dict(argv=argv,returncode=result.returncode,stdout=result.stdout,stderr=result.stderr))
        return result

    def success(argv):
        result=command(argv)
        require(result.returncode==0,f'command failed: {argv[0]}\n{result.stdout}\n{result.stderr}')
        return result.stdout

    def expect(name,argv,exit_code,marker,*,env=None):
        result=command(argv,env=env)
        good=(result.returncode!=0 if exit_code=='nonzero' else result.returncode==exit_code)
        good=good and marker in result.stdout+result.stderr
        if exit_code!=0: good=good and '"result":"G1_PASS"' not in result.stdout
        report['cases'].append(dict(name=name,returncode=result.returncode,expected_exit=exit_code,marker=marker,verified=good))
        require(good,f'case {name} failed\n{result.stdout}\n{result.stderr}')
        print(f'{name}: exit={result.returncode}, expected={exit_code}, {marker}',flush=True)
        return result

    def configure(directory,*extra):
        return [args.cmake,'-S',SOURCE,'-B',directory,'-G','Unix Makefiles',
                '-DCMAKE_BUILD_TYPE=Release','-DCMAKE_PREFIX_PATH='+str(SDK),
                '-DCMAKE_MAKE_PROGRAM='+str(args.make),'-DCMAKE_CXX_COMPILER='+str(args.cxx),
                '-DKALAM_PYTHON='+sys.executable,*extra]

    try:
        provenance=(SDK/'share/IGNYTION-PROVENANCE.txt').read_text()
        require('\nbuild: 1\n' in provenance and '\ncci: 1.0.2 ' in provenance,'expected SystemC build 1 / CCI 1.0.2 provenance')
        report['provenance_sha256']=digest(SDK/'share/IGNYTION-PROVENANCE.txt')
        report['tool_versions']={key:success([path,'--version']).splitlines()[0] for key,path in
                                 [('cmake',args.cmake),('make',args.make),('compiler',args.cxx)]}
        require(report['tool_versions']['cmake']=='cmake version 4.4.5','wrong CMake version')
        require(report['tool_versions']['make']=='GNU Make 4.4.1','wrong Make version')
        report['tool_sha256']={str(p):digest(p) for p in [args.cmake,args.make,args.cxx,
            TOOLS/'cmake/4.4.5/cmake/bin/cmake',Path(sys.executable)]}
        positive=build/'positive'
        success(configure(positive))
        success([args.cmake,'--build',positive,'--parallel','2','--verbose'])
        pins=dict(line.split('=',1) for line in (positive/'pinning.txt').read_text().splitlines())
        require(Path(pins['sdk']).resolve()==SDK.resolve() and Path(pins['include']).resolve()==(SDK/'include').resolve(),'wrong configure SDK/include')
        require(Path(pins['compiler']).resolve()==args.cxx.resolve() and Path(pins['make']).resolve()==args.make.resolve(),'wrong compiler/Make path')
        require(Path(pins['cmake']).resolve()==(TOOLS/'cmake/4.4.5/cmake/bin/cmake').resolve(),'wrong configured CMake binary')
        headers=json.loads((positive/'header-audit.json').read_text())
        require(headers['result']=='G1_HEADERS_PINNED','header origin audit failed')
        report.update(configured_paths=pins,header_audit=headers)
        exe=positive/'kalam_g1'
        expected={'cci':str((SDK/'lib/libcci.so.1.0.2').resolve()),'systemc':str((SDK/'lib/libsystemc.so.3.0.2').resolve())}
        linked=linked_paths(success(['/usr/bin/ldd',exe]))
        require(linked==expected,'runtime loader selected a foreign kernel/CCI')
        report['library_sha256']={p:digest(p) for p in expected.values()}
        report['executable_sha256']=digest(exe)
        for name,options,value in [('default',[],7),('preset-19',['--value','19'],19),('preset-zero',['--value','0'],0)]:
            result=expect(name,[exe,*options],0,'"result":"G1_PASS"')
            rows=[json.loads(line) for line in result.stdout.splitlines() if line.startswith('{')]
            require(len(rows)==1 and rows[0]['value']==value and rows[0]['libraries']==expected,'wrong observed preset/runtime paths')
            require(rows[0]['time_ns']==2 and rows[0]['unconsumed']==0,'probe did not run through its timed process')
            report.setdefault('observations',[]).append(rows[0])
        success([TOOLS/'cmake/4.4.5/tool_bin/ctest','--test-dir',positive,'--output-on-failure'])
        expect('unconsumed-preset',[exe,'--misnamed-preset'],3,'UNCONSUMED_PRESET probe.typo')
        expect('unmanaged-cmake',[sys.executable,'-B',SOURCE/'run.py','--build-dir',build/'unmanaged','--cmake','/usr/bin/cmake'],2,'G1_TOOL_REFUSED')
        expect('host-sdk-prefix',configure(build/'host-prefix','-DKALAM_SYSTEMC_PREFIX=/usr'), 'nonzero','KALAM_PIN_REFUSED')
        # A second SystemC 3.0.2 outside the pinned SDK, as a distribution package would install it.
        # It is a byte-identical copy made here, so the negatives do not depend on the host; the
        # version is the SAME, so version checks alone cannot catch it.
        second=build/'second-systemc'; (second/'include').mkdir(parents=True); (second/'lib').mkdir()
        for name in ('systemc','systemc.h','sysc','tlm','tlm.h','tlm_core','tlm_utils'):
            source=SDK/'include'/name
            (shutil.copytree if source.is_dir() else shutil.copy2)(source,second/'include'/name)
        second_header=second/'include/systemc'
        second_library=second/'lib/libsystemc.so.3.0.2'; shutil.copy2(SDK/'lib/libsystemc.so.3.0.2',second_library)
        for name,property_name,path in [('configured-host-include','INTERFACE_INCLUDE_DIRECTORIES',second/'include'),
                                        ('configured-host-library','IMPORTED_LOCATION_RELEASE',second_library)]:
            override=build/(name+'.cmake')
            override.write_text('find_package(SystemCCCI CONFIG REQUIRED)\n'
                f'set_property(TARGET SystemC::systemc PROPERTY {property_name} "{path}")\n')
            expect(name,configure(build/name,'-DCMAKE_PROJECT_INCLUDE='+str(override)),'nonzero','KALAM_PIN_REFUSED')
        header_build=build/'compiled-host-headers'
        success(configure(header_build,'-DCMAKE_CXX_FLAGS=-I'+str(second/'include')))
        expect('compiled-host-headers',[args.cmake,'--build',header_build,'--parallel','2'],'nonzero','G1_HEADER_REFUSED')
        bad_headers=json.loads((header_build/'header-audit.json').read_text())
        require(str(second_header.resolve()) in bad_headers['foreign_headers'],'negative did not actually select the second header tree')
        report['host_header_negative']=bad_headers
        for kind,source,soname in [('systemc',SDK/'lib/libsystemc.so.3.0.2','libsystemc.so.3.0'),
                                   ('cci',SDK/'lib/libcci.so.1.0.2','libcci.so.1.0')]:
            foreign=build/('runtime-foreign-'+kind); foreign.mkdir()
            library=foreign/soname; shutil.copy2(source,library)
            env=dict(os.environ,LD_LIBRARY_PATH=str(foreign)+':'+str(SDK/'lib'))
            paths=linked_paths(command(['/usr/bin/ldd',exe],env=env).stdout)
            require(paths[kind]==str(library.resolve()),'negative runtime library was not selected')
            expect('runtime-foreign-'+kind,[exe],2,'G1_RUNTIME_LIBRARY_REFUSED',env=env)
            report.setdefault('negative_runtime_paths',{})[kind]=paths
        report['result']='G1_PROBE_PASSED'
        print('G1_PROBE_PASSED: managed CCI presets, exact headers and loaded libraries, all negative controls',flush=True)
        return 0
    except (OSError,ValueError,subprocess.TimeoutExpired) as error:
        report['failure']=str(error)
        print(error,file=sys.stderr)
        return 1
    finally:
        (build/'evidence.json').write_text(json.dumps(report,indent=2)+'\n')
        print('evidence='+str(build/'evidence.json'),flush=True)


if __name__=='__main__': raise SystemExit(main())
