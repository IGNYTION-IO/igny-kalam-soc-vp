#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : reference.py
# Created     : 2026-11-13
# Description : Differential test against an installed RISC-V reference simulator.
# =============================================================================
"""Differential test against GNU's installed RISC-V simulator, not shipped IP."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import subprocess
import tempfile

FORMS = ['lui','auipc','jal','jalr','beq','bne','blt','bge','bltu','bgeu',
         'lb','lh','lw','lbu','lhu','sb','sh','sw','addi','slti','sltiu','xori','ori','andi',
         'slli','srli','srai','add','sub','sll','slt','sltu','xor','srl','sra','or','and']


class ReferenceUnavailable(RuntimeError):
    pass


def case(seed,odd_jalr):
    rng = random.Random(seed)
    assembly, names = [], []

    def emit(text,name):
        assembly.append(text); names.append(name)

    for rd in range(1,32):
        value = 0x10000000 if rd==20 else rng.getrandbits(32)
        low = value & 4095
        if low>=2048: low-=4096
        emit(f'lui x{rd}, {((value+0x800)>>12)&0xfffff}','lui')
        emit(f'addi x{rd}, x{rd}, {low}','addi')
    # Every form first occurs in straight-line control flow, then a random CFG.
    forms = list(FORMS)
    rng.shuffle(forms)
    start_random = len(assembly)+len(forms)
    forms += [rng.choice(FORMS) for _ in range(100)]
    for form in forms:
        index = len(assembly)
        rd = rng.choice([n for n in range(32) if n!=20])
        a,b = rng.randrange(32),rng.randrange(32)
        random_cfg = index>=start_random
        if form in ('lui','auipc'):
            text = f'{form} x{rd}, {rng.randrange(1<<20)}'
        elif form in ('jal','jalr'):
            target = (rng.randrange(start_random,start_random+100)*4 if random_cfg and form=='jalr'
                      else index*4+(rng.choice([-4,4,8]) if random_cfg else 4))
            text = (f'jal x{rd}, {target-index*4}' if form=='jal' else f'jalr x{rd}, {target|int(odd_jalr)}(x0)')
        elif form in ('beq','bne','blt','bge','bltu','bgeu'):
            text = f'{form} x{a}, x{b}, {rng.choice([-4,4,8]) if random_cfg else 4}'
        elif form in ('lb','lh','lw','lbu','lhu','sb','sh','sw'):
            width = 4 if form.endswith('w') else 2 if form in ('lh','lhu','sh') else 1
            offset = rng.randrange(256//width)*width
            text = f'{form} x{rd if form.startswith("l") else b}, {offset}(x20)'
        elif form in ('slli','srli','srai'):
            text = f'{form} x{rd}, x{a}, {rng.randrange(32)}'
        elif form.endswith('i') or form=='sltiu':
            text = f'{form} x{rd}, x{a}, {rng.randrange(-2048,2048)}'
        else:
            text = f'{form} x{rd}, x{a}, x{b}'
        emit(text,form)
    for _ in range(3):
        index=len(assembly)
        emit(f'jal x0, {start_random*4-index*4}','jal')
    # Absolute immediate branch/jump syntax in GAS is an address, not an offset.
    # Put explicit labels at each address and use them for JAL/branches.
    source=[]
    for index,text in enumerate(assembly):
        form=text.split()[0]
        if form=='jal' or form in ('beq','bne','blt','bge','bltu','bgeu'):
            head,offset=text.rsplit(' ',1)
            target=index*4+int(offset)
            assert target%4==0 and 0<=target//4<len(assembly)
            text=head+' label_'+str(target//4)
        source.append('label_'+str(index)+': '+text)
    ram=[rng.getrandbits(32) for _ in range(64)]
    asm='.option norvc\n.option norelax\n.text\n.globl _start\n_start:\n'+'\n'.join(source)
    asm+='\n.data\n'+''.join(f'.word 0x{word:08x}\n' for word in ram)
    return asm,names,ram


def parse(output,steps):
    trace=[tuple(int(v,16) for v in line.split()[1:]) for line in output.splitlines() if line.startswith('TRACE ')]
    memories=[tuple(int(v,16) for v in line.split()[1:]) for line in output.splitlines() if line.startswith('MEM ')]
    assert len(trace)==steps and all(len(row)==33 for row in trace),'missing/truncated reference trace'
    assert len(memories)==1 and len(memories[0])==64,'missing/truncated memory result'
    return trace,memories[0]


def call(command,**kwargs):
    result=subprocess.run(command,capture_output=True,text=True,**kwargs)
    if result.returncode:
        raise RuntimeError(f'{command[0]} exited {result.returncode}\n{result.stderr}\n{result.stdout[-2000:]}')
    return result


def reference_capabilities(tools,root):
    # Reject a defective reference before using it to certify the candidate.
    (root/'capability.S').write_text('''.option norvc
.option norelax
.text
.globl _start
_start:
lui x2,0x80000
srli x3,x2,1
addi x4,x0,1
srl x5,x2,x4
jalr x1,25(x0)
nop
nop
''')
    call([tools['as'],'-march=rv32i','-mabi=ilp32',str(root/'capability.S'),'-o',str(root/'capability.o')])
    call([tools['ld'],'-m','elf32lriscv','-Ttext=0','-e','_start',str(root/'capability.o'),'-o',str(root/'capability.elf')])
    script=f'''set confirm off
set pagination off
file {root}/capability.elf
target sim --model RV32I
load
break *_start
run
delete breakpoints
stepi
stepi
stepi
stepi
printf "QUAL_SHIFT %x %x\\n", $x3, $x5
stepi
printf "QUAL_JALR %x %x\\n", $pc, $x1
quit
'''
    (root/'capability.gdb').write_text(script)
    result=call([tools['gdb'],'-nx','-nh','-q','-batch','-x',str(root/'capability.gdb')])
    actual={line.split()[0]:[int(v,16) for v in line.split()[1:]]
            for line in result.stdout.splitlines() if line.startswith(('QUAL_SHIFT ','QUAL_JALR '))}
    expected={'QUAL_SHIFT':[0x40000000,0x40000000],'QUAL_JALR':[24,20]}
    assert actual.keys()==expected.keys(),'truncated reference qualification output'
    failed={name:dict(actual=actual[name],expected=expected[name]) for name in expected if actual[name]!=expected[name]}
    if failed:
        print(json.dumps(dict(result='REFERENCE_BLOCKED',failed_qualifications=failed),sort_keys=True),flush=True)
        raise ReferenceUnavailable('GNU reference fails normative RV32I probes; no random differential PASS is claimed')


def run(args):
    tools={name:str(args.riscv_tools/('riscv-none-elf-'+name)) for name in ['as','ld','objcopy','gdb']}
    executed=set()
    with tempfile.TemporaryDirectory(prefix='kalam-isa-reference-') as tmp:
        root=Path(tmp)
        reference_capabilities(tools,root)
        for seed in range(args.seeds):
            asm,names,ram=case(seed,True)
            (root/'program.S').write_text(asm)
            subprocess.run([tools['as'],'-march=rv32i','-mabi=ilp32',str(root/'program.S'),'-o',str(root/'program.o')],check=True,capture_output=True)
            subprocess.run([tools['ld'],'-m','elf32lriscv','-Ttext=0','-Tdata=0x10000000','-e','_start',
                            str(root/'program.o'),'-o',str(root/'program.elf')],check=True,capture_output=True)
            subprocess.run([tools['objcopy'],'-O','binary','--only-section=.text',str(root/'program.elf'),str(root/'text.bin')],check=True,capture_output=True)
            raw=(root/'text.bin').read_bytes()
            assert len(raw)==len(names)*4 and len(raw)<=1024,'assembler relaxation or oversized fixture'
            words=[int.from_bytes(raw[n:n+4],'little') for n in range(0,len(raw),4)]
            fixture=f'{args.steps} {len(words)}\n'+' '.join(f'{w:x}' for w in words+ram)+'\n'
            actual=subprocess.run([str(args.iss_trace)],input=fixture,capture_output=True,text=True,check=True)
            actual_trace,actual_mem=parse(actual.stdout,args.steps)
            registers=['$pc']+[f'$x{n}' for n in range(32)]
            memory=[f'*(unsigned int*)0x{0x10000000+4*n:x}' for n in range(64)]
            trace_cmd='printf "TRACE'+' %08x'*len(registers)+'\\n", '+', '.join(registers)
            memory_cmd='printf "MEM'+' %08x'*len(memory)+'\\n", '+', '.join(memory)
            commands=['set confirm off','set pagination off',f'file {root}/program.elf',
                      'target sim --model RV32I --memory-region 0x10000000,0x100','load','break *_start','run','delete breakpoints']
            commands += [f'set $x{n}=0' for n in range(1,32)]
            commands += ['stepi\n'+trace_cmd for _ in range(args.steps)]
            commands += [memory_cmd,'quit']
            (root/'trace.gdb').write_text('\n'.join(commands)+'\n')
            ref=call([tools['gdb'],'-nx','-nh','-q','-batch','-x',str(root/'trace.gdb')])
            ref_trace,ref_mem=parse(ref.stdout,args.steps)
            for index,(observed,expected) in enumerate(zip(actual_trace,ref_trace)):
                assert observed==expected,f'seed {seed}, step {index}: ISS {observed}, GNU {expected}'
                pc_before=0 if index==0 else ref_trace[index-1][0]
                executed.add(names[pc_before//4])
            assert actual_mem==ref_mem,f'seed {seed}: DMEM mismatch'
            print(f'GNU_REFERENCE_SEED_OK {seed}: {args.steps} steps',flush=True)
    assert executed==set(FORMS),f'unexecuted forms: {set(FORMS)-executed}'
    receipt=dict(result='GNU_RV32I_DIFFERENTIAL_OK',seeds=args.seeds,steps_per_seed=args.steps,
                 compared_steps=args.seeds*args.steps,forms=sorted(executed),
                 reference_exclusions=[],
                 tool_sha256={n:hashlib.sha256(Path(p).read_bytes()).hexdigest() for n,p in tools.items()})
    print(json.dumps(receipt,sort_keys=True))
    return receipt


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--riscv-tools',required=True,type=Path)
    parser.add_argument('--iss-trace',required=True,type=Path)
    parser.add_argument('--seeds',type=int,default=50)
    parser.add_argument('--steps',type=int,default=256)
    args=parser.parse_args()
    if args.seeds<=0 or args.steps<128: parser.error('positive seeds and at least 128 steps required')
    try:
        run(args)
    except ReferenceUnavailable as error:
        print(str(error))
        return 2
    return 0


if __name__=='__main__':
    raise SystemExit(main())
