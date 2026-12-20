"""Inspect the built msoc and run a separate tiny ROM. Does not use cvd."""
import re
import sys
import subprocess as sp
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / 'build'
QEMU = [str(BUILD / 'qemu/qemu-system-aarch64'), '-machine', 'msoc,gic-version=3',
        '-accel', 'tcg', '-cpu', 'max,sme=off', '-m', '4096', '-nodefaults',
        '-display', 'none', '-net', 'none']


def reset_view():
    args = QEMU + ['-smp', '4', '-S', '-serial', 'null', '-monitor', 'stdio',
                   '-bios', str(BUILD / 'msoc/rom.bin'), '-drive',
                   f'if=pflash,unit=1,format=raw,readonly=on,file={BUILD}/msoc/boot0.img']
    report = sp.run(args, input='info registers\ninfo mtree -f\nquit\n',
                    text=True, capture_output=True, check=True, timeout=10).stdout
    # HMP may enumerate the two CPU address spaces in either order.
    header, *views = report.split('FlatView #')
    cpu_views = [v for v in views if re.search(r' AS "cpu-(secure-)?memory-0"', v)]
    if len(cpu_views) != 2:
        raise RuntimeError('expected separate secure and normal CPU views')
    for line in (header + ''.join(sorted(cpu_views, key=lambda v: 'cpu-secure' not in v))).splitlines():
        if re.search(r'^ PC=|^PSTATE=| AS "cpu-(secure-)?memory-0"|'
                     r': (virt\.flash|virt\.secure-ram|mach-virt.ram|msoc[.-](chipid|pmu|mailbox)|msoc\.\w+\.sram|msoc\.rtc0|'
                     r'pl011|gicv3_dist|gicv3_redist)|10001000-.*msoc.sfr', line):
            print(line.strip())
    if 'PC=0000000000000000' not in report or 'EL3h' not in report:
        raise RuntimeError('unexpected initial CPU state')
    sys.stdout.flush()
    sp.run(['aarch64-linux-gnu-objdump', '-D', '-b', 'binary', '-m', 'aarch64',
            '--stop-address=0x10', 'build/msoc/rom.bin'], cwd=ROOT, check=True)


def run_rom(tmp, no_reboot):
    uart = tmp / ('cold' if no_reboot else 'warm')
    trace = tmp / 'trace'
    args = QEMU + ['-smp', '1', '-bios', 'probe.bin', '-serial', f'file:{uart}',
                   '-monitor', 'stdio', '-d', 'unimp,guest_errors', '-D', str(trace),
                   '-trace', 'enable=memory_region_ops_*']
    if no_reboot:
        args.append('-no-reboot')
    with sp.Popen(args, cwd=tmp, stdin=sp.PIPE, stdout=sp.DEVNULL) as proc:
        try:
            end = time.monotonic() + 10
            while proc.poll() is None:
                if not no_reboot and uart.exists() and uart.read_bytes().endswith(b'!'):
                    proc.communicate(b'quit\n', timeout=3)
                    break
                if time.monotonic() > end:
                    raise TimeoutError('probe did not finish')
                time.sleep(.02)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        if proc.returncode:
            raise RuntimeError(f'QEMU exited with status {proc.returncode}')
    words = uart.read_text().split('!')[0].strip().splitlines()
    print('\n'.join(words))
    if 'PL011 data written to disabled UART' not in trace.read_text():
        raise RuntimeError('expected disabled PL011 warning')
    if not no_reboot:
        print('MMIO trace (UART traffic omitted)')
        for line in trace.read_text().splitlines():
            if re.search(r'msoc[.-]', line) or 'disabled UART' in line:
                print(re.sub(r' mr 0x[0-9a-f]+', '', line))
    return words


if __name__ == '__main__':
    print('1. Project ROM, 4 CPUs, paused before first instruction', flush=True)
    reset_view()
    with tempfile.TemporaryDirectory() as d:
        temp = Path(d)
        sp.run(['aarch64-linux-gnu-as', '-o', 'probe.o', HERE / 'probe.S'], cwd=d, check=True)
        sp.run(['aarch64-linux-gnu-objcopy', '-O', 'binary', '-j', '.text',
                'probe.o', 'probe.bin'], cwd=d, check=True)
        print('2. Probe ROM, 1 CPU, in-process reset')
        warm = run_rom(temp, False)
        print('3. Fresh process, same probe ROM, -no-reboot')
        cold = run_rom(temp, True)
        expected = '''10000000 e9965000
14860404 00010000
14860800 00000000
14860c00 00000000
14863c00 00000000
81000000 00000000
14860404 00010000
14860800 12345678
14860c00 12345678
10001000 00000000
81000000 12345678'''.splitlines()
        retained = '''10000000 e9965000
14860404 20000000
14860800 12345678
14860c00 12345678
14863c00 00000000
81000000 12345678'''.splitlines()
        if cold != expected or warm != expected + retained:
            raise RuntimeError('model behavior changed, inspect UART observations')
        print('PASS: observations match this msoc model (not a silicon specification)')
