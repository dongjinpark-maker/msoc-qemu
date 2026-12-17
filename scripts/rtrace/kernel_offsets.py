#!/usr/bin/env python3
"""Print the plugin arguments comm=<o>,entry_task=<o> for the running device's kernel.

  scripts/rtrace/kernel_offsets.py

comm: offset of comm in struct task_struct (from /sys/kernel/btf/vmlinux).
entry_task: address of the per-CPU variable __entry_task minus that of vectors (from
/proc/kallsyms). Both are fixed for one kernel image; KASLR moves them together.
"""
import os, shlex, struct, subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ADB = [os.path.join(ROOT, 'cf/arm64/bin/adb'), '-s', '127.0.0.1:6620', 'shell']


def sh(cmd):
    return subprocess.run(ADB + ['su 0 sh -c ' + shlex.quote(cmd)], capture_output=True,
                          stdin=subprocess.DEVNULL).stdout


def btf_member(d, struct_name, member):
    magic, ver, flags, hlen, toff, tlen, soff, slen = struct.unpack_from('<HBBIIIII', d, 0)
    types, strs = d[hlen + toff:hlen + toff + tlen], d[hlen + soff:hlen + soff + slen]
    name = lambda o: strs[o:strs.index(b'\0', o)].decode()
    extra = {1: lambda v: 4, 3: lambda v: 12, 4: lambda v: 12 * v, 5: lambda v: 12 * v,
             6: lambda v: 8 * v, 13: lambda v: 8 * v, 14: lambda v: 4, 15: lambda v: 12 * v,
             17: lambda v: 4, 19: lambda v: 12 * v}
    i = 0
    while i < len(types):
        no, info, sz = struct.unpack_from('<III', types, i)
        kind, vlen, kflag = (info >> 24) & 0x1f, info & 0xffff, info >> 31
        i += 12
        if kind == 4 and name(no) == struct_name:
            for m in range(vlen):
                mn, mt, mo = struct.unpack_from('<III', types, i + 12 * m)
                if name(mn) == member:
                    return ((mo & 0xffffff) if kflag else mo) // 8
        i += extra.get(kind, lambda v: 0)(vlen)
    raise SystemExit(f'{struct_name}.{member} not in BTF')


comm = btf_member(sh('cat /sys/kernel/btf/vmlinux'), 'task_struct', 'comm')
k = sh('cat /proc/sys/kernel/kptr_restrict').decode().strip()
syms = sh(f'echo 0 > /proc/sys/kernel/kptr_restrict; grep -wE "vectors|__entry_task" /proc/kallsyms;'
          f' echo {k} > /proc/sys/kernel/kptr_restrict').decode().split('\n')
addr = {l.split()[2]: int(l.split()[0], 16) for l in syms if len(l.split()) >= 3}
print(f"comm={comm},entry_task={addr['__entry_task'] - addr['vectors']:#x}")
