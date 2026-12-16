#!/usr/bin/env python3
"""Account a crosvm vCPU thread's time in an ftrace text dump.

usage: vcpu_time.py TRACE[.gz] TID T0 T1   (logs/354)
States: guest (kvm_entry..kvm_exit), host (exit..next entry, thread running), wfi
(kvm_wfx_arm64..kvm_vcpu_wakeup), off-cpu (sched_switch away..back, not in WFI).
Also counts exits by reason and userspace exits.
"""
import re, sys, gzip, collections

path, tid, t0, t1 = sys.argv[1], sys.argv[2], float(sys.argv[3]), float(sys.argv[4])
op = gzip.open if path.endswith('.gz') else open
line_re = re.compile(r'^\s*(.+?)-(\d+)\s+\[(\d+)\]\s+\S+\s+([0-9.]+):\s+(\w+):\s*(.*)$')
state, since = None, None
acc = collections.Counter()
exits = collections.Counter()
mmio = collections.Counter()
def switch(new, t):
    global state, since
    if state is not None and since is not None:
        a, b = max(since, t0), min(t, t1)
        if b > a:
            acc[state] += b - a
    state, since = new, t
in_wfi = False
for line in op(path, 'rt', errors='replace'):
    m = line_re.match(line)
    if not m:
        continue
    comm, pid, cpu, ts, ev, rest = m.groups()
    t = float(ts)
    if t > t1 + 1:
        break
    if ev == 'sched_switch':
        if f'prev_pid={tid} ' in rest:
            switch('wfi' if in_wfi else 'off-cpu', t)
        elif f'next_pid={tid} ' in rest:
            switch('wfi' if in_wfi else 'host', t)
        continue
    if pid != tid:
        continue
    if ev == 'kvm_entry':
        in_wfi = False
        switch('guest', t)
    elif ev == 'kvm_exit':
        switch('host', t)
        if t0 <= t <= t1:
            r = re.search(r'(TRAP|IRQ|\w+): HSR_EC: (0x[0-9a-f]+) \((\w+)\)', rest)
            exits[r.group(3) if r else rest[:30]] += 1
    elif ev == 'kvm_wfx_arm64':
        in_wfi = True
        switch('wfi', t)
    elif ev == 'kvm_vcpu_wakeup':
        in_wfi = False
        switch('host', t)
    elif ev == 'kvm_userspace_exit' and t0 <= t <= t1:
        exits['userspace'] += 1
    elif ev == 'kvm_mmio' and t0 <= t <= t1:
        g = re.search(r'gpa (0x[0-9a-f]+)', rest)
        mmio[(rest.split()[1], g.group(1) if g else '?')] += 1
switch(None, t1)
tot = t1 - t0
print(f'window {t0:.6f} .. {t1:.6f} = {tot*1000:.1f} ms, tid {tid}')
for k, v in acc.most_common():
    print(f'  {k:8s} {v*1000:8.1f} ms  {100*v/tot:5.1f} %')
print('  exits:', dict(exits))
print('  mmio :', dict(mmio))
