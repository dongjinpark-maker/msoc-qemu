"""Standalone transaction-level experiment. No writes to the QEMU build or source tree."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re
import shlex
import subprocess as sp
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
QBUILD = ROOT / 'build/qemu'
SCENARIOS = [
    # model, firmware, RTL for replay
    ('A', 'A', 'A'), ('A', 'A', 'B'), ('B', 'A', 'B'), ('B', 'B', 'B'),
]
CLOCK = [1, 2, 4, 6, 99]   # 99 means absent throughout the six polls


def run(args, cwd, env=None):
    return sp.run(args, cwd=cwd, check=True, timeout=60, env=env,
                  stdout=sp.PIPE, text=True).stdout


def link_experiment(tmp):
    # Read only Ninja's recorded commands and existing objects. No ninja build.
    db = json.loads((QBUILD/'compile_commands.json').read_text())
    msoc = next(d for d in db if d['file'].endswith('/hw/arm/msoc.c'))
    flags = shlex.split(msoc['command'])
    flags = flags[:flags.index('-MD')]
    text = (QBUILD/msoc['file']).read_text()
    entry = 'static void msoc_init(MachineState *machine)'
    if text.count(entry) != 1 or text.count('    virt_machine_init(machine);') != 1:
        raise RuntimeError('check msoc_init in this source revision')
    text = text.replace(entry, (HERE/'isp_model.c').read_text() + '\n' + entry)
    text = text.replace('    virt_machine_init(machine);',
                        '    virt_machine_init(machine);\n    brief_attach(sysmem, machine);')
    (tmp/'lab.c').write_text(text)
    run(flags + ['-o', tmp/'lab.o', '-c', tmp/'lab.c'], QBUILD)
    db = json.loads(run(['ninja', '-t', 'compdb', '-x', 'c_LINKER_RSP', 'c_LINKER'], QBUILD))
    entry = next(d for d in db if d['output'] == 'qemu-system-aarch64')
    cmd = shlex.split(entry['command'])
    cmd[cmd.index(msoc['output'])] = str(tmp/'lab.o')
    cmd[cmd.index('-o')+1] = str(tmp/'lab-qemu')
    if cmd.count('-o') != 1 or any(v.startswith('@') for v in cmd):
        raise RuntimeError('unsupported linker invocation')
    run(cmd, QBUILD)


def models(tmp):
    masks = {}
    hashes = {}
    for rev in ['A', 'B']:
        defs = ['-DREV_A'] if rev == 'A' else []
        sources = [HERE/'isp_gate.sv', HERE/'replay.sv']
        run(['iverilog','-g2012',*defs,'-s','tb','-o','test'+rev,*sources], tmp)
        # Intentionally narrow extractor. No claim of arbitrary RTL translation.
        body = run(['iverilog','-g2012',*defs,'-E','-o','-',sources[0]],tmp)
        mask, = re.findall(r"START_MASK\s*=\s*2'b([01]{2})\s*;", body)
        masks[rev] = int(mask, 2)
        rom = 'sw'+rev
        run(['aarch64-linux-gnu-gcc', '-ffreestanding', '-nostdlib', '-fno-pie', '-no-pie',
             '-fno-stack-protector', '-Os', '-Wl,--build-id=none,-Ttext=0,-e,_start',
             '-DFW_MASK='+str(masks[rev]), HERE/'start.c','-o',rom+'.elf'], tmp)
        run(['aarch64-linux-gnu-objcopy','-O','binary','-j','.text',rom+'.elf',rom+'.bin'],tmp)
        hashes[rev] = hashlib.sha256((tmp/(rom+'.bin')).read_bytes()).hexdigest()
    if masks != {'A':1,'B':3}:
        raise RuntimeError('the example RTL no longer has the expected revision change')
    return masks, hashes


def execute(tmp, model, fw, clk_slot):
    env = {**os.environ, 'DEMO_START_MASK':str(model), 'DEMO_CLOCK_SLOT':str(clk_slot)}
    run([tmp/'lab-qemu','-machine','msoc,gic-version=3','-cpu','max,sme=off',
         '-accel','tcg','-smp','1','-m','512','-nodefaults','-net','none','-display','none',
         '-no-reboot','-monitor','none','-serial','file:result.txt','-bios','sw'+fw+'.bin',
         '-trace','enable=memory_region_ops_*','-D','access.log'], tmp, env)
    result = {'S':'active','T':'timeout','R':'rejected'}[(tmp/'result.txt').read_text()]
    logs = (tmp/'access.log').read_text().splitlines()
    events = []
    for line in logs:
        if "'briefing.isp'" not in line:
            continue
        op, addr, val = re.search(r"ops_(read|write).*addr (0x\w+) value (0x\w+) size 4 ",line).groups()
        events.append([op[0].upper(),int(addr,16)-0x10900000,int(val,16)])
    if not events or events[0] != ['W',0,1]:
        raise RuntimeError('missing ISP transactions')
    return result, events


def replay(tmp, rtl, clk_slot, events):
    tx = ''.join(f"{int(op=='W')} {addr:02x} {v if op=='W' else 0:08x}\n" for op,addr,v in events)
    (tmp/'accesses.txt').write_text(tx)
    out = run(['vvp','test'+rtl,'+clk_slot='+str(clk_slot)],tmp)
    observed = {int(k):int(v,16) for k,v in re.findall(r'^READ (\d+) (\w+)$',out,re.M)}
    expected = {i:v for i,(op,_,v) in enumerate(events) if op=='R'}
    if expected.keys() != observed.keys():
        raise RuntimeError('incomplete replay')
    active = int(re.search(r'^ACTIVE (\d)$',out,re.M)[1])
    start = any(op=='W' and addr==8 for op,addr,_ in events)
    # The firmware owns the timeout. In that case the RTL never received START.
    return ('active' if active else 'rejected' if start else 'no_start'),observed,expected==observed


def experiment(tmp):
    link_experiment(tmp)
    masks, hashes = models(tmp)
    results = []
    for model,fw,rtl in SCENARIOS:
        for pos in CLOCK:
            effect, events = execute(tmp, masks[model], fw, pos)
            response, reads, match = replay(tmp, rtl, pos, events)
            # Consistency checks for the constructed scenarios, not independent DV.
            if fw=='B' and pos==99:
                expected = 'no_start'
                if any(off==8 for _,off,_ in events) or len(events)!=7:
                    raise RuntimeError('timeout did not suppress START')
            elif fw=='A' and rtl=='B' and pos>2:
                expected = 'rejected'
            else:
                expected = 'active'
            expected_sw = 'timeout' if expected == 'no_start' else (
                'active' if model == 'A' else expected)
            if response!=expected or match!=(model==rtl or pos<=2) or effect!=expected_sw:
                raise RuntimeError((model,fw,rtl,pos,effect,response,reads,events))
            results.append(dict(model=model, fw=fw, rtl=rtl, clock=pos, swResult=effect,
                                rtlResult=response, same=match,
                                trace=[[op,off,val,reads.get(i)] for i,(op,off,val) in enumerate(events)]))
    return dict(firmwareSHA256=hashes, startMask=masks, trials=results)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true',
                        help='check all results and firmware SHA-256 against observed.json')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='isp-demo-') as location:
        result = experiment(Path(location))
    if args.check:
        reference = json.loads((HERE/'observed.json').read_text())
        if result != reference:
            raise SystemExit('Capture changed. Compare toolchains, firmware hashes, and traces.')
        print('PASS  20/20 cases, all MMIO values and both firmware digests reproduced')
    else:
        print('{')
        for key in ('firmwareSHA256', 'startMask'):
            print(f'  "{key}": {json.dumps(result[key])},')
        print('  "trials": [')
        print(',\n'.join('    '+json.dumps(t) for t in result['trials']))
        print('  ]\n}')
