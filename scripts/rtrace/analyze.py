#!/usr/bin/env python3
"""Read the records of scripts/rtrace/rtrace.c and name what they show.

Usage: scripts/rtrace/analyze.py dump RUN [--from MS] [--to MS] [--ctx PATTERN]
       scripts/rtrace/analyze.py path RUN --out FILE.json
       scripts/rtrace/analyze.py authmgr BOOT_RUN FIRST_RUN [--more BOOT,FIRST ...] --out FILE.json

RUN is build/rtrace/out/run.<n>.bin. Device data of the same boot (scripts/rtrace/collect.sh)
is in build/rtrace/dev (--dev DIR for another copy): kallsyms, threads.txt,
maps/<name>.<pid>.maps and lib/<device path>.
path: the round trip of createOperation (scripts/rtrace/run.sh), for overview/roundtrip.
authmgr: the messages between the trusted apps while the security VM starts (BOOT_RUN) and during
the first createOperation after it (FIRST_RUN), both of scripts/rtrace/run_authmgr.sh, for
overview/authmgr; --more adds the times of further cycles.

Every record gets a context: the exception level, the security state, the VM (VMID of
VTTBR_EL2) and the address space (ASID), and from these the image its addresses belong to:
  EL3                BL31 (TF-A, SPMD)
  S-EL2              Hafnium (SPMC)
  S-EL1, S-EL0       Trusty in the TEE and its apps
  NS-EL2             pKVM (the hypervisor part of the kernel image, __kvm_nvhe_*)
  NS-EL1, NS-EL0     Linux and Android processes (VMID 0), Trusty in the security VM and its apps
Images loaded at a random address (both Trusty kernels, the Trusty apps) are placed from the
vector base the CPU jumped to, or by fitting the recorded addresses to the image's functions.
"""
import argparse, bisect, collections, json, lzma, os, re, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEV = os.path.join(ROOT, 'build/rtrace/dev')
LLVM = os.path.join(ROOT, 'src/trusty/prebuilts/clang/host/linux-x86/clang-r596125/bin')
TT = os.path.join(ROOT, 'src/trusty')
TEE_BUILD = os.path.join(ROOT, 'build/trusty-hafnium/build-msoc-trusty-hafnium')
VM_BUILD = os.path.join(ROOT, 'build/trusty-vm/build-vm-arm64-security-userdebug')
BL31 = os.path.join(ROOT, 'build/tfa/msoc-gicv3-hafnium-ecdsa-p384-trusty/msoc/release/bl31/bl31.elf')

FMT = '<QIIQQQQQQQQQQQQ9QQQQII12Q16s'
SZ = struct.calcsize(FMT)
TYPES = {1: 'SVC', 2: 'HVC', 3: 'SMC', 4: 'ERET', 5: 'EXC', 6: 'IRQ', 7: 'MARK', 8: 'HOSTCALL'}


# ---------------------------------------------------------------- records
def load_run(path):
    d = (lzma.open(path) if path.endswith('.xz') else open(path, 'rb')).read()
    magic, sz, nv, nf = struct.unpack_from('<4I', d, 0)
    if magic != 0x31544352 or sz != SZ:
        sys.exit(f'{path}: not a record file of this layout')
    ev = []
    for off in range(16, len(d) - SZ + 1, SZ):
        f = struct.unpack_from(FMT, d, off)
        e = dict(t=f[0], vcpu=f[1], type=TYPES.get(f[2], str(f[2])), pc=f[3], to=f[4], pstate=f[5],
                 scr=f[6], esr=f[7], spsr=f[8], ttbr0=f[9], ttbr1=f[10], vttbr=f[11], vsttbr=f[12],
                 tpidr=f[13], sp_el0=f[14], x=list(f[15:24]), fp=f[24], lr=f[25], sp=f[26],
                 insn=f[27], frames=list(f[29:29 + f[28]]),
                 comm=f[41].split(b'\0')[0].decode('latin1'))
        e['el'] = (e['pstate'] >> 2) & 3
        e['ns'] = bool(e['scr'] & 1)          # SCR_EL3.NS: the world below EL3
        e['vmid'] = e['vttbr'] >> 48
        ev.append(e)
    ev.sort(key=lambda e: (e['t'], e['vcpu']))
    return ev


# ---------------------------------------------------------------- symbols
class Image:
    """Functions of one binary: sorted start addresses, sizes (0 = up to the next) and names."""

    def __init__(self, name, syms, bias=0):
        syms = sorted(s for s in syms if s[0])
        self.name, self.bias = name, bias
        self.addr = [s[0] for s in syms]
        self.size = [s[1] for s in syms]
        self.names = [s[2] for s in syms]
        self.lo = self.addr[0] if syms else 0
        self.hi = max((a + max(z, 4) for a, z, _ in syms), default=0)

    def lookup(self, va):
        a = va - self.bias
        i = bisect.bisect_right(self.addr, a) - 1
        if i < 0 or a >= self.hi:
            return None
        if self.size[i] and a >= self.addr[i] + self.size[i]:
            return None
        return self.names[i], a - self.addr[i]

    def contains(self, va):
        return self.lo <= va - self.bias < self.hi


def demangle(names):
    """C++ and Rust names, without symbol versions (@@LIBBINDER)."""
    plain = [n.split('@')[0] for n in names]
    todo = sorted({n for n in plain if n.startswith(('_Z', '_R'))})
    if not todo:
        return plain
    r = subprocess.run([os.path.join(LLVM, 'llvm-cxxfilt')], input='\n'.join(todo), capture_output=True,
                       text=True)
    m = dict(zip(todo, r.stdout.splitlines()))
    return [m.get(n, n) for n in plain]


def nm(path, dynamic=False):
    """Function symbols of an ELF file: (address, size, demangled name)."""
    args = [os.path.join(LLVM, 'llvm-nm'), '-C', '-S', '-n', '--defined-only']
    if dynamic:
        args.append('-D')
    r = subprocess.run(args + [path], capture_output=True, text=True)
    out = []
    for line in r.stdout.splitlines():
        m = re.match(r'([0-9a-f]+) (?:([0-9a-f]+) )?([tTwW]) (.+)', line)
        if m:
            out.append((int(m[1], 16), int(m[2] or '0', 16), m[4]))
    names = demangle([n for _, _, n in out])
    return [(a, z, n) for (a, z, _), n in zip(out, names)]


def android_syms(path):
    """Symbols of a device binary: .dynsym and the MiniDebugInfo table (.gnu_debugdata)."""
    syms = nm(path, dynamic=True) + nm(path)
    tmp = path + '.debugdata'
    if not os.path.exists(tmp + '.elf'):
        r = subprocess.run([os.path.join(LLVM, 'llvm-objcopy'), '--dump-section',
                            f'.gnu_debugdata={tmp}', path, '/dev/null'], capture_output=True)
        if r.returncode == 0 and os.path.exists(tmp):
            open(tmp + '.elf', 'wb').write(lzma.decompress(open(tmp, 'rb').read()))
            os.remove(tmp)
    if os.path.exists(tmp + '.elf'):
        syms += nm(tmp + '.elf')
    best = {}
    for a, z, n in syms:
        if a not in best or (z and not best[a][1]):
            best[a] = (a, z, n)
    return list(best.values())


def elf_loads(path):
    """PT_LOAD segments of an ELF64 file: (p_offset, p_vaddr, p_filesz)."""
    with open(path, 'rb') as f:
        h = f.read(64)
        phoff, = struct.unpack_from('<Q', h, 32)
        phentsize, phnum = struct.unpack_from('<HH', h, 54)
        f.seek(phoff)
        ph = f.read(phentsize * phnum)
    segs = []
    for i in range(phnum):
        typ, flags, off, va, pa, fsz, msz, al = struct.unpack_from('<IIQQQQQQ', ph, i * phentsize)
        if typ == 1:
            segs.append((off, va, fsz))
    return segs


class Code:
    """The instructions of an ELF file by link address."""

    def __init__(self, path):
        self.data = open(path, 'rb').read()
        self.segs = elf_loads(path)

    def insn(self, va):
        for off, sva, fsz in self.segs:
            if sva <= va < sva + fsz - 3:
                return struct.unpack_from('<I', self.data, off + va - sva)[0]
        return None

    def is_svc(self, va):
        return self.insn(va) == 0xd4000001

    def after_call(self, va):
        """True when the instruction before va is a call: BL, BLR, BLRAA/AB(Z)."""
        w = self.insn(va - 4)
        return w is not None and ((w & 0xfc000000) == 0x94000000 or (w & 0xfffffc1f) == 0xd63f0000
                                  or (w & 0xfefff800) == 0xd63f0800)


class Kernel:
    """Linux from /proc/kallsyms; pKVM's functions are the __kvm_nvhe_ ones."""

    def __init__(self, path):
        text, hyp = [], []
        self.syms = {}
        for line in open(path):
            p = line.split()
            if len(p) < 3 or p[1] not in 'tTwW':
                continue
            a, name = int(p[0], 16), p[2]
            mod = p[3] if len(p) > 3 else ''
            self.syms[name] = a
            if name.startswith('__kvm_nvhe_'):
                hyp.append((a, 0, name[len('__kvm_nvhe_'):]))
            else:
                text.append((a, 0, name + (' ' + mod if mod else '')))
        self.linux = Image('linux', text)
        self.hyp_syms = hyp

    def hyp(self, vector_va):
        off = vector_va - self.syms['__kvm_nvhe___kvm_hyp_host_vector']
        return Image('pkvm', self.hyp_syms, off)


# ---------------------------------------------------------------- call names
def call_tables():
    t = {'ffa': {}, 'hf': {}, 'pkvm': {}, 'trusty': {}, 'linux': {}}
    for line in open(os.path.join(TT, 'external/hafnium/inc/vmapi/hf/ffa.h')):
        m = re.match(r'\s*(FFA_\w+)\s*=\s*(0x[0-9A-Fa-f]+)', line)
        if m:
            t['ffa'][int(m[2], 16)] = m[1]
    for line in open(os.path.join(TT, 'external/hafnium/inc/vmapi/hf/abi.h')):
        m = re.match(r'#define (HF_\w+)\s+(0x[0-9a-f]+)', line)
        if m:
            t['hf'][int(m[2], 16)] = m[1]
    src = open(os.path.join(ROOT, 'src/kernel/common/arch/arm64/include/asm/kvm_asm.h')).read()
    body = src[src.index('enum __kvm_host_smccc_func'):]
    body = body[:body.index('};')]
    names = re.findall(r'^\s*__KVM_HOST_SMCCC_FUNC_(\w+)\s*(?:,|= __KVM_HOST_SMCCC_FUNC___kvm_hyp_init \+ 1)', body, re.M)
    t['pkvm'] = dict(enumerate(names, 1))
    for line in open(os.path.join(TT, 'trusty/kernel/lib/trusty/include/syscall_table.h')):
        m = re.match(r'DEF_SYSCALL\((0x[0-9a-f]+), (\w+)', line)
        if m:
            t['trusty'][int(m[1], 16)] = m[2]
    uni = os.path.join(ROOT, 'src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot'
                       '/usr/include/asm-generic/unistd.h')
    for line in open(uni):
        m = re.match(r'#define __NR3264_(\w+) (\d+)', line) or re.match(r'#define __NR_(\w+) (\d+)', line)
        if m:
            t['linux'].setdefault(int(m[2]), m[1])
    return t


# ---------------------------------------------------------------- the device
class Device:
    def __init__(self, ev):
        self.calls = call_tables()
        self.kernel = Kernel(os.path.join(DEV, 'kallsyms'))
        self.bl31 = Image('bl31', nm(BL31))
        self.hafnium = Image('hafnium', nm(os.path.join(TEE_BUILD, 'external/hafnium/hafnium.elf')))
        self.tee_syms = nm(os.path.join(TEE_BUILD, 'lk.elf'))
        self.vm_syms = nm(os.path.join(VM_BUILD, 'lk.elf'))
        # vector bases the CPUs entered: pKVM (host vector), Trusty in the TEE and in the VM
        vbar = collections.Counter()
        for e in ev:
            if e['type'] in ('EXC', 'IRQ'):
                vbar[(self.world(e), e['el'], e['vmid'] if e['el'] < 2 and e['ns'] else 0, e['to'] & ~0x7ff)] += 1
        def base(world, el, vmid):
            c = [(n, b) for (w, l, v, b), n in vbar.items() if (w, l, v) == (world, el, vmid)]
            return max(c)[1] if c else None
        self.pkvm = self.kernel.hyp(base('NS', 2, 0))
        def placed(name, syms, vb):
            link = next(a for a, z, n in syms if n == 'arm64_exception_base')
            return Image(name, syms, vb - link)
        self.tee = placed('tee-trusty', self.tee_syms, base('S', 1, 0))
        # the security VM: of the VMs, the one whose vector base and PCs fit its Trusty image
        best = None
        link = next(a for a, z, n in self.vm_syms if n == 'arm64_exception_base')
        for vmid in sorted({v for (w, l, v, b) in vbar if w == 'NS' and l == 1 and v}):
            if (base('NS', 1, vmid) - link) % 4096:
                continue      # not this image's vector table (Linux has its vectors at ...800)
            img = placed('vm-trusty', self.vm_syms, base('NS', 1, vmid))
            pcs = [e['pc'] for e in ev if e['type'] in ('HVC', 'ERET') and e['ns'] and e['el'] == 1
                   and e['vmid'] == vmid][:500]
            fit = sum(1 for p in pcs if img.lookup(p))
            if not best or fit > best[0]:
                best = (fit, vmid, img)
        self.sec_vmid, self.vm = best[1], best[2]
        # Trusty apps: placed per address space by fitting
        self.tee_apps = self.app_images(os.path.join(TEE_BUILD, 'user_tasks'))
        self.vm_apps = self.app_images(os.path.join(VM_BUILD, 'user_tasks'))
        self.placed_apps = {}
        self.fit_apps(ev)
        # Android processes
        self.threads = self.read_threads()
        self.procs = self.read_maps()
        self.files = {}
        self.tls_comm = {}
        self.asid_proc = {}
        self.asid_comm = collections.defaultdict(collections.Counter)
        self.learn_threads(ev)

    @staticmethod
    def world(e):
        return 'NS' if e['ns'] else 'S'

    # Trusty apps --------------------------------------------------------
    def app_images(self, top):
        out = {}
        for d, _, files in os.walk(top):
            for f in files:
                if f.endswith('.syms.elf') and '-test' not in f and 'test' not in d.split('/')[-1]:
                    out[os.path.relpath(os.path.join(d, f), top)] = os.path.join(d, f)
        return out

    def fit_apps(self, ev):
        """Place each Trusty app address space: the image and page offset that hold its PCs."""
        groups = collections.defaultdict(set)
        frames = collections.defaultdict(collections.Counter)
        for e in ev:
            if e['type'] == 'SVC' and e['el'] == 0 and (not e['ns'] or e['vmid'] == self.sec_vmid):
                key = (self.world(e), e['vmid'] if e['ns'] else 0, e['ttbr0'] >> 48)
                groups[key].add(e['pc'])
                for f in e['frames']:
                    frames[key][f & VA48] += 1
        cache = {}
        for key, pcs in groups.items():
            cand = self.tee_apps if key[0] == 'S' else self.vm_apps
            best = None
            for rel, path in cand.items():
                if path not in cache:
                    cache[path] = (Image(rel, nm(path)), Code(path))
                img, code = cache[path]
                if not img.addr:
                    continue
                p0 = max(pcs)
                for a in range(img.lo + (p0 - img.lo) % 4096, img.hi, 4096):
                    bias = p0 - a
                    # each SVC has to be an SVC of the image; the return addresses of the frame
                    # chains have to follow a call (the syscall stubs alone are in every app)
                    if bias % 4096 or not all(code.is_svc(p - bias) for p in pcs):
                        continue
                    fhit = sum(n for f, n in frames[key].items() if code.after_call(f - bias))
                    if not best or fhit > best[0]:
                        best = (fhit, rel, bias)
            if best:
                img = Image(best[1].split('/')[-2] if '/app/' in best[1] else best[1], nm(cand[best[1]]),
                            best[2])
                img.name = self.app_name(best[1])
                self.placed_apps[key] = img

    def app_at(self, world, vmid, va):
        """The placed app whose code holds va (when its address space was not seen in a syscall)."""
        for (w, v, asid), img in self.placed_apps.items():
            if (w, v) == (world, vmid) and img.lookup(strip_pac(va, img)):
                return img
        return None

    @staticmethod
    def app_name(rel):
        parts = rel.split('/')
        for p in ('hwcryptohal', 'authmgr-be', 'authmgr-fe', 'storage', 'keymint', 'gatekeeper',
                  'hwcrypto', 'secretkeeper', 'hwaes', 'hwbcc', 'hwrng', 'hwkey'):
            if p in parts:
                return p
        return parts[-1].replace('.syms.elf', '')

    # Android processes --------------------------------------------------
    def read_threads(self):
        out = {}
        for line in open(os.path.join(DEV, 'threads.txt')):
            p = line.split(None, 3)
            if len(p) == 4 and p[0].isdigit():
                out.setdefault(p[3].strip()[:15], set()).add((int(p[0]), p[2]))
        return out

    def read_maps(self):
        procs = {}
        for f in os.listdir(os.path.join(DEV, 'maps')):
            m = re.match(r'(.+?)\.(\d+)\.maps$', f) or re.match(r'(.+)\.maps$', f)
            maps = []
            for line in open(os.path.join(DEV, 'maps', f)):
                p = line.split()
                if len(p) >= 6 and 'x' in p[1]:
                    lo, hi = (int(x, 16) for x in p[0].split('-'))
                    maps.append((lo, hi, int(p[2], 16), p[5]))
            procs[m[1]] = maps
        return procs

    def learn_threads(self, ev):
        last = {}
        for e in ev:
            if e['type'] == 'SVC' and e['ns'] and e['el'] == 0 and e['vmid'] == 0:
                last[e['vcpu']] = e
            elif e['type'] == 'EXC' and e['comm'] and e['vcpu'] in last:
                s = last.pop(e['vcpu'])
                self.tls_comm[s['tpidr']] = e['comm']
            if e['comm'] and e['ns'] and e['el'] == 1 and e['vmid'] == 0:
                self.asid_comm[e['ttbr1'] >> 48][e['comm']] += 1

    def process_of_comm(self, comm, va=None):
        """The process of a thread name. Several processes can have a thread of one name
        (crosvm's vhost_vsock in every VM): then the one whose code holds va."""
        if comm in self.procs:
            return comm
        cand = sorted({n for _, n in self.threads.get(comm[:15], ())})
        if len(cand) > 1 and va is not None:
            for n in cand:
                for lo, hi, off, path in self.procs.get(n, ()):
                    if lo <= va < hi:
                        return n
            return None
        if cand:
            return cand[0]
        if comm.startswith('binder:'):
            pid = int(comm.split(':')[1].split('_')[0])
            for c, s in self.threads.items():
                for p, n in s:
                    if p == pid:
                        return n
        return None

    def user_sym(self, proc, va):
        maps = self.procs.get(proc)
        if not maps:
            return None
        for lo, hi, off, path in maps:
            if lo <= va < hi:
                local = os.path.join(DEV, 'lib', path.lstrip('/'))
                if not os.path.exists(local):
                    return (os.path.basename(path), None)
                if local not in self.files:
                    self.files[local] = (elf_loads(local), Image(path, android_syms(local)))
                segs, img = self.files[local]
                fo = va - lo + off
                for so, sva, sz in segs:
                    if so <= fo < so + sz:
                        r = img.lookup(sva + fo - so)
                        return (os.path.basename(path), r[0] if r else None)
                return (os.path.basename(path), None)
        return None

    # contexts -----------------------------------------------------------
    def ctx(self, e, el=None):
        """Where a record's own (caller's) code runs: a short label and the image."""
        el = e['el'] if el is None else el
        if el == 3:
            return 'EL3 BL31', self.bl31
        if not e['ns']:
            if el == 2:
                return 'S-EL2 Hafnium', self.hafnium
            if el == 1:
                return 'S-EL1 Trusty (TEE)', self.tee
            app = self.placed_apps.get(('S', 0, e['ttbr0'] >> 48)) or \
                self.app_at('S', 0, e['to'] if e['type'] == 'ERET' else e['pc'])
            return f'S-EL0 {app.name if app else "TEE app"}', app
        if el == 2:
            return 'NS-EL2 pKVM', self.pkvm
        if e['vmid'] not in (0, self.sec_vmid):
            return f'NS-EL{el} other VM {e["vmid"]}', None
        if e['vmid'] != 0:
            if el == 1:
                return 'NS-EL1 Trusty (VM)', self.vm
            app = self.placed_apps.get(('NS', e['vmid'], e['ttbr0'] >> 48)) or \
                self.app_at('NS', e['vmid'], e['to'] if e['type'] == 'ERET' else e['pc'])
            return f'NS-EL0 VM {app.name if app else "app"}', app
        if el == 1:
            return f'NS-EL1 Linux [{e["comm"]}]', self.kernel.linux
        comm = self.tls_comm.get(e['tpidr'])
        if not comm:
            c = self.asid_comm.get(e['ttbr1'] >> 48)
            comm = c.most_common(1)[0][0] if c else '?'
        asid = e['ttbr1'] >> 48
        proc = self.asid_proc.get(asid)
        if not proc:
            va = e['to'] if e['type'] == 'ERET' else e['pc']
            proc = self.process_of_comm(comm, strip_pac(va, ('user',)))
            if proc:
                self.asid_proc[asid] = proc
        return f'NS-EL0 {proc or "?"} [{comm}]', ('user', comm, proc)

    def sym(self, img, va):
        if img is None:
            return f'{va:#x}'
        if isinstance(img, tuple):
            proc = img[2]
            r = self.user_sym(proc, strip_pac(va, img)) if proc else None
            if not r:
                return f'{va:#x}'
            return f'{r[1] or hex(va)} ({r[0]})'
        r = img.lookup(strip_pac(va, img))
        return r[0] if r else f'{va:#x}'

    def call_name(self, e):
        x0, x8 = e['x'][0], e['x'][8]
        if e['type'] == 'SVC':
            if e['ns'] and e['vmid'] == 0:
                return self.calls['linux'].get(x8, f'syscall {x8}')
            return 'svc'      # Trusty: the number is in x12; the stub's name (_trusty_*) tells it
        if (x0 >> 24) == 0xc6 and e['el'] == 1 and e['ns'] and e['vmid'] == 0:
            return 'pkvm ' + self.calls['pkvm'].get(x0 & 0xffff, f'{x0 & 0xffff}')
        if x0 in self.calls['ffa']:
            return self.calls['ffa'][x0]
        if x0 in self.calls['hf']:
            return self.calls['hf'][x0]
        return f'{x0:#x}'


VA48 = (1 << 48) - 1


def strip_pac(va, img):
    """Clear a pointer authentication code: Linux uses 39-bit addresses, the others 48."""
    bits = 39 if (isinstance(img, tuple) or getattr(img, 'name', '') == 'linux') else 48
    if va >> 55 & 1:
        return va | ~((1 << bits) - 1) & ((1 << 64) - 1)
    return va & ((1 << bits) - 1)


# ---------------------------------------------------------------- output
def describe(dev, e, t0):
    ctx, img = dev.ctx(e)
    t = (e['t'] - t0) / 1e6
    head = f'{t:10.3f} v{e["vcpu"]} {e["type"]:4} {ctx:34}'
    if e['type'] in ('SVC', 'HVC', 'SMC'):
        fr = ' < '.join(dev.sym(img, f) for f in e['frames'][:6])
        return f'{head} {dev.call_name(e):28} at {dev.sym(img, e["pc"])} < {fr}'
    if e['type'] == 'ERET':
        sp = e['spsr']
        tel = (sp >> 2) & 3
        tctx, timg = dev.ctx(e, tel)
        return f'{head} -> {tctx}: {dev.sym(timg, e["to"])}'
    if e['type'] in ('EXC', 'IRQ'):
        ec = e['esr'] >> 26
        return f'{head} from {e["pc"]:#x} to {dev.sym(img, e["to"])}' + \
               (f' EC={ec:#x}' if e['type'] == 'EXC' else '')
    if e['type'] == 'MARK':
        return f'{head} mark {e["x"][0]} {e["to"]}'
    return head


# ---------------------------------------------------------------- the round trip
# Anchors of the path, in order: id, follow, same vCPU, pattern[, pattern of the next ERET].
# Each is the first record after the previous anchor whose description (as in dump) matches
# (and, with same=True, on the previous anchor's vCPU). Skipped: a send that the channel
# refused (a negative return value) and the read of an RPC message's 16 byte header.
# The page (overview/roundtrip) has the text per id.
# follow: 'none'; 'sys' = the exception entry it causes and the return to the same level;
# 'entry' = only the exception entry; 'chain' = every level change on that vCPU until it is
# back at the anchor's level.
KM, HAL, HWK, AMB = r'NS-EL0 VM keymint', r'S-EL0 hwcryptohal', r'S-EL0 hwcrypto', r'S-EL0 authmgr-be'
VMK, TEEK = r'NS-EL1 Trusty \(VM\)', r'S-EL1 Trusty \(TEE\)'
KS = r'NS-EL0 keystore2 \[keystore2\]'
CV = r'NS-EL0 crosvm_security_vm \[vhost_vsock\]'
SEND, READ = r' +svc +at _trusty_send_msg < ', r' +svc +at _trusty_read_msg < '
SPEC = [
    ('start', 'none', False, r'MARK .*mark 3 1'),
    # app -> keystore2
    ('app_ioctl', 'entry', True, r'SVC  NS-EL0 rtrace_app .* ioctl .*IPCThreadState::transact'),
    ('ks_recv', 'none', False, r'ERET NS-EL1 Linux \[keystore2\] +-> ' + KS + ': __ioctl'),
    ('ks_db', 'sys', True, r'SVC  ' + KS + r' +pread64 .*sqlite3'),
    ('ks_perm', 'sys', True, r'SVC  ' + KS + r' +openat .*check_key_permission'),
    # keystore2 -> KeyMint TA in the security VM
    ('ks_send', 'sys', True, r'SVC  ' + KS + r' +sendmsg .*RpcTransportRaw'),
    ('cv_read', 'sys', False, r'SVC  ' + CV + ' read'),
    ('cv_irq', 'sys', True, r'SVC  ' + CV + ' write'),
    ('vm_enter', 'chain', False, r'HVC  NS-EL1 Linux \[vcpu\d\] +pkvm __kvm_vcpu_run .*kvm_arm_vcpu_enter_exit',
     r'ERET NS-EL2 pKVM +-> ' + VMK),
    ('vm_irq', 'none', False, r'IRQ  ' + VMK),
    ('km_wait', 'none', False, r'ERET ' + VMK + ' +-> ' + KM + ': _trusty_wait'),
    ('km_read', 'sys', True, r'SVC  ' + KM + READ + r'android::RpcState::rpcRec'),
    ('km_begin', 'sys', True, r'SVC  ' + KM + r' +svc +at _trusty_gettime < .*BBinder::transact'),
    # KeyMint TA -> TEE Trusty
    ('km_rpc1', 'sys', True, r'SVC  ' + KM + SEND + r'.*AIBinder_transact'),
    ('ffa_tx', 'chain', True, r'HVC  ' + VMK + ' +FFA_MSG_SEND_DIRECT_REQ2_64'),
    # the host runs the TEE's vCPU
    ('notif', 'chain', False, r'SMC  NS-EL1 Linux \[kworker[^]]*\] +FFA_NOTIFICATION_INFO_GET'),
    ('ffa_run', 'chain:6', False, r'SMC  NS-EL1 Linux \[trusty-nop-\d\] +FFA_RUN_32'),
    ('hal_wait', 'none', False, r'ERET ' + TEEK + ' +-> ' + HAL + ': _trusty_wait'),
    ('hal_read', 'sys', True, r'SVC  ' + HAL + READ + r'android::RpcState::rpcRec'),
    # key derivation in the TEE
    ('hk1_req', 'sys', False, r'SVC  ' + HAL + SEND + r'<hwkey::Hwkey>::derive'),
    ('hk1_wait', 'none', False, r'ERET ' + TEEK + ' +-> ' + HWK + ': _trusty_wait'),
    ('hk1_rep', 'sys', False, r'SVC  ' + HWK + SEND),
    ('hk1_read', 'sys', False, r'SVC  ' + HAL + READ + r'<hwkey::Hwkey>::derive'),
    ('am_req', 'sys', False, r'SVC  ' + HAL + SEND + r'.*AIBinder_transact'),
    ('am_wait', 'none', False, r'ERET ' + TEEK + ' +-> ' + AMB + ': _trusty_wait'),
    ('am_rep', 'sys', False, r'SVC  ' + AMB + SEND + r'(?!.*DecStrong)'),
    ('hk2_req', 'sys', False, r'SVC  ' + HAL + SEND + r'<hwkey::Hwkey>::derive'),
    ('hk2_rep', 'sys', False, r'SVC  ' + HWK + SEND),
    ('hk2_wait', 'none', False, r'ERET ' + TEEK + ' +-> ' + HAL + ': _trusty_wait'),
    # TEE -> KeyMint TA
    ('hal_rep', 'sys', False, r'SVC  ' + HAL + SEND + r'(?!.*DecStrong)'),
    ('vm_rx', 'none', False, r'IRQ  ' + VMK),
    ('ffa_rx', 'chain', True, r'HVC  ' + VMK + ' +FFA_MSG_SEND_DIRECT_REQ2_64'),
    ('km_wait2', 'none', False, r'ERET ' + VMK + ' +-> ' + KM + ': _trusty_wait'),
    ('km_read2', 'sys', True, r'SVC  ' + KM + READ + r'android::RpcState::rpcRec'),
    ('km_rpc2', 'sys', False, r'SVC  ' + KM + SEND + r'.*AIBinder_transact'),
    ('km_rpc3', 'sys', False, r'SVC  ' + KM + SEND + r'.*AIBinder_transact'),
    ('km_read3', 'sys', False, r'SVC  ' + KM + READ + r'android::RpcState::rpcRec'),
    # KeyMint TA -> app
    ('km_rep', 'sys', False, r'SVC  ' + KM + SEND + r'(?!.*DecStrong).*processTransactInternal'),
    ('vm_notify', 'chain', True, r'EXC  NS-EL2 pKVM .*EC=0x24'),
    ('ks_poll', 'none', False, r'ERET NS-EL1 Linux \[keystore2\] +-> ' + KS + ': __ppoll'),
    ('ks_read', 'sys', True, r'SVC  ' + KS + r' +recvmsg .*receiveMessageFromSocket'),
    ('ks_rep', 'sys', True, r'SVC  ' + KS + r' +ioctl .*(sendReply|IPCThreadState)'),
    ('app_ret', 'none', False, r'ERET NS-EL1 Linux \[rtrace_app\] +-> NS-EL0 rtrace_app'),
    ('end', 'none', False, r'MARK .*mark 3 2'),
]


def lane(dev, e, el=None):
    """A short lane id for the page: world/VM, exception level, component."""
    label, img = dev.ctx(e, el)
    el = e['el'] if el is None else el
    if el == 3:
        return 'el3', 'EL3 · BL31 (SPMD)'
    if not e['ns']:
        if el == 2:
            return 's-el2', 'S-EL2 · Hafnium (SPMC)'
        if el == 1:
            return 's-el1', 'S-EL1 · Trusty (TEE)'
        name = img.name if img is not None and not isinstance(img, tuple) else 'app'
        return f's-el0-{name}', f'S-EL0 · {name} TA'
    if el == 2:
        return 'el2', 'EL2 · pKVM'
    if e['vmid'] and e['vmid'] != dev.sec_vmid:
        return f'vm{e["vmid"]}-el{el}', f'EL{el} · other VM'
    if e['vmid']:
        if el == 1:
            return 'vm-el1', 'EL1 · Trusty (security VM)'
        name = img.name if img is not None and not isinstance(img, tuple) else 'app'
        return f'vm-el0-{name}', f'EL0 · {name} TA (security VM)'
    if el == 1:
        return 'host-el1', 'EL1 · Linux (host)'
    proc = label.split()[1]
    short = {'rtrace_app': 'app', 'keystore2': 'keystore2', 'crosvm_security_vm': 'crosvm'}.get(proc, 'other')
    return f'host-el0-{short}', f'EL0 · {proc}'


def source_el(dev, e):
    """The exception level an exception or interrupt was taken from, by its address."""
    pc, el = e['pc'], e['el']
    kernel = pc >> 55 & 1
    if el == 3:
        if dev.bl31.contains(pc):
            return 3
        if e['ns']:
            return 2 if dev.pkvm.contains(pc) else (1 if kernel else 0)
        return 2 if dev.hafnium.contains(pc) else (1 if dev.tee.contains(pc) else 0)
    if el == 2:
        if (dev.pkvm.contains(pc) if e['ns'] else dev.hafnium.contains(pc)):
            return 2
        return 1 if kernel else 0
    return 1 if kernel else 0


def source_lane(dev, e):
    return lane(dev, e, source_el(dev, e))


def step_of(dev, e, t0):
    ctx, img = dev.ctx(e)
    src = lane(dev, e)
    rec = {'t': round((e['t'] - t0) / 1e6, 3), 'vcpu': e['vcpu'], 'kind': e['type'],
           'from': src[0], 'from_label': src[1], 'ctx': ctx}
    if e['type'] in ('SVC', 'HVC', 'SMC'):
        rec['call'] = dev.call_name(e)
        rec['func'] = dev.sym(img, e['pc'])
        rec['frames'] = [dev.sym(img, f) for f in e['frames'][:8]]
    elif e['type'] == 'ERET':
        tel = (e['spsr'] >> 2) & 3
        dst = lane(dev, e, tel)
        tctx, timg = dev.ctx(e, tel)
        rec.update(to=dst[0], to_label=dst[1], func=dev.sym(timg, e['to']))
    elif e['type'] in ('EXC', 'IRQ'):
        # recorded after the entry: the context is the target; the source is found from the
        # address it was taken at
        rec.update(to=src[0], to_label=src[1], func=dev.sym(img, e['to']))
        rec['from'], rec['from_label'] = source_lane(dev, e)
        rec['ec'] = e['esr'] >> 26
        rec['at'] = dev.sym(dev.ctx(e, source_el(dev, e))[1], e['pc'])
    else:
        rec['func'] = 'mark'
    return rec


EC_NAMES = {0x01: 'WFI/WFE', 0x15: 'SVC', 0x16: 'HVC', 0x17: 'SMC', 0x18: 'MSR/MRS trap',
            0x20: 'instruction abort (lower EL)', 0x24: 'data abort (lower EL)', 0x25: 'data abort'}


def short(name):
    """A function name without its parameter list and long template arguments."""
    if not name:
        return name
    out, depth = [], 0
    for ch in name:
        if ch == '(' and depth == 0 and out and out[-1] not in '<':
            # parameter list of the function: drop it, keep a suffix like (.cfi)
            depth = 1
            continue
        if depth:
            if ch == '(':
                depth += 1
            elif ch == ')':
                depth -= 1
            continue
        out.append(ch)
    s = ''.join(out)
    s = re.sub(r' \(\.(cfi|llvm\.\d+|__uniq\.\d+)\)', '', s)
    return s if len(s) <= 150 else s[:147] + '...'


def finish_steps(steps):
    """Fill the target of each call from the exception it causes; shorten names."""
    for i, st in enumerate(steps):
        if st['kind'] in ('SVC', 'HVC', 'SMC') and 'to' not in st:
            nxt = next((x for x in steps[i + 1:i + 6] if x['vcpu'] == st['vcpu'] and x['kind'] == 'EXC'), None)
            st['to'], st['to_label'] = (nxt['to'], nxt['to_label']) if nxt else (st['from'], st['from_label'])
        if st['kind'] == 'MARK':
            st['to'], st['to_label'] = st['from'], st['from_label']
        for k in ('func', 'at'):
            if k in st:
                st[k] = short(st[k])
        if 'frames' in st:
            # the frame chain ends in the thread's start; what follows is not a frame
            fr = [short(f) for f in st['frames']]
            while fr and re.match(r'0x[0-9a-f]+$', fr[-1]):
                fr.pop()
            st['frames'] = fr
        if 'ec' in st and st['kind'] == 'EXC':
            st['ec_name'] = EC_NAMES.get(st['ec'], f'EC {st["ec"]:#x}')
    return steps


def brief(name):
    """A Rust or C++ function name without module paths: the type and the method."""
    s = re.sub(r' \(\.[\w.]+\)$', '', name.strip())
    def tail(path, n=2):
        path = re.sub(r'<[^<>]*>', '', re.sub(r'<[^<>]*>', '', path))
        return '::'.join(p for p in path.split('::')[-n:] if p)
    m = re.match(r'<(.+?) as .+>::(\w+)$', s) or re.match(r'<(.+)>::(\w+)$', s)
    if m:
        return f'{tail(m[1], 1)}::{m[2]}'
    if '(' in s or s.startswith('<'):
        return short(s)
    return tail(s, 3)


def ret_of(ev, i):
    """The return value of the system call recorded at i: x0 at the return to the next instruction."""
    e = ev[i]
    for x in ev[i + 1:i + 4000]:
        if x['type'] == 'ERET' and ((x['spsr'] >> 2) & 3) == 0 and x['to'] == e['pc'] + 4 \
                and x['ns'] == e['ns'] and x['vmid'] == e['vmid']:
            v = x['x'][0]
            return v - (1 << 64) if v >> 63 else v
    return None


def virtio_msg(e):
    """What an FFA_MSG_SEND_DIRECT_REQ2 of the VM carries: the virtio-msg request in x4, x5."""
    if e['type'] != 'HVC' or e['x'][0] != 0xc400008d or (e['x'][2], e['x'][3]) != VIRTIO_MSG_FFA_UUID:
        return None
    msg = e['x'][4] >> 8 & 0xff
    if msg != 0x41:
        return f'virtio-msg {msg:#x}'
    return 'EVENT_AVAIL, queue %d (%s)' % (e['x'][5], {0: 'RX', 1: 'TX'}.get(e['x'][5], '?'))


# c66028b5-2498-4aa1-9de7-77da6122abf0 as the two registers of FF-A 1.2
VIRTIO_MSG_FFA_UUID = (0xa14a9824b52860c6, 0xf0ab2261da77e79d)


def build_path(ev, dev):
    t0 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 1)
    lines = [describe(dev, e, t0) for e in ev]
    steps, prev = [], None
    for item in SPEC:
        hop, follow, same, pat = item[:4]
        then = re.compile(item[4]) if len(item) > 4 else None
        rx = re.compile(pat)
        start = prev + 1 if prev is not None else 0
        hit = None
        for i in range(start, len(ev)):
            if same and prev is not None and ev[i]['vcpu'] != ev[prev]['vcpu']:
                continue
            if rx.search(lines[i]):
                if then:
                    nxt = next((j for j in range(i + 1, min(len(ev), i + 400))
                                if ev[j]['vcpu'] == ev[i]['vcpu'] and ev[j]['type'] == 'ERET'), None)
                    if nxt is None or not then.search(lines[nxt]):
                        continue
                if ev[i]['type'] == 'SVC' and re.search(r'at (_trusty_send_msg|_trusty_read_msg|__recvmsg)', lines[i]):
                    r = ret_of(ev, i)
                    if r is not None and (r < 0 or r == 16 and 'send_msg' not in lines[i]):
                        continue
                hit = i
                break
        if hit is None:
            print(f'anchor not found: {hop}', file=sys.stderr)
            continue
        group = [hit]
        a = ev[hit]
        follow, _, lim = follow.partition(':')
        limit = int(lim) if lim else 60
        if follow in ('sys', 'chain', 'entry'):
            # the level the anchor's code runs at (for an exception: the level it was taken from)
            depth_el = source_el(dev, a) if a['type'] in ('EXC', 'IRQ') else a['el']
            for j in range(hit + 1, min(len(ev), hit + 4000)):
                e = ev[j]
                if e['vcpu'] != a['vcpu'] or e['type'] == 'MARK':
                    continue
                if e['type'] == 'IRQ' and follow != 'chain':
                    continue
                # a call that blocks (binder, poll) returns much later: only its entry
                if follow == 'sys' and e['t'] - a['t'] > 2e6:
                    break
                # returns inside one level (interrupts of the kernel itself) are not on the path
                if follow != 'chain' and e['type'] == 'ERET' and ((e['spsr'] >> 2) & 3) == e['el']:
                    continue
                group.append(j)
                if follow == 'entry':
                    break
                # the call has returned: an ERET from above to the anchor's level or below, in
                # the anchor's world
                if e['type'] == 'ERET' and e['el'] > depth_el and ((e['spsr'] >> 2) & 3) <= depth_el \
                        and e['ns'] == a['ns']:
                    break
                if len(group) > limit:
                    break
        for k, j in enumerate(group):
            rec = step_of(dev, ev[j], t0)
            rec['hop'] = hop
            if k == 0 and a['type'] == 'SVC' and follow == 'sys':
                rec['ret'] = ret_of(ev, j)
            if virtio_msg(ev[j]):
                rec['carries'] = virtio_msg(ev[j])
            steps.append(rec)
        prev = max(group) if follow == 'none' else hit
    return steps


def transitions(steps):
    """One entry per level change: a call and the exception entry it causes are one, and the
    trap of an ID register read in Trusty's exception entry (in and out) is a flag on the call."""
    out = []
    i = 0
    while i < len(steps):
        s = steps[i]
        n = steps[i + 1] if i + 1 < len(steps) else None
        same = n is not None and n['hop'] == s['hop'] and n['vcpu'] == s['vcpu']
        if s['kind'] == 'EXC' and s.get('ec') == 0x18 and same and n['kind'] == 'ERET' and out:
            out[-1]['idtrap'] = s['to']
            i += 2
            continue
        t = dict(s)
        if s['kind'] in ('SVC', 'HVC', 'SMC') and same and n['kind'] == 'EXC':
            t['entry'] = n['func']
            i += 1
        for k in ('ctx', 'from_label', 'to_label'):
            t.pop(k, None)
        out.append(t)
        i += 1
    return out


METHOD = re.compile(r'(deriveDicePolicyBoundKey|deriveKey|getInterfaceDescriptor|matchPolicy|Hwkey>::derive'
                    r'|maybeSendDecStrong|setupPreconnectedClient)')


def messages(ev, dev):
    """The TIPC messages between the trusted apps during createOperation: time, sender,
    bytes (the return value of send_msg), and the method in the sender's frames."""
    t0 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 1)
    t1 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 2)
    out = []
    for i, e in enumerate(ev):
        if not t0 <= e['t'] <= t1 or e['type'] != 'SVC' or e['el'] != 0:
            continue
        if e['ns'] and e['vmid'] != dev.sec_vmid:
            continue
        ctx, img = dev.ctx(e)
        if img is None or isinstance(img, tuple):
            continue
        call = dev.sym(img, e['pc'])
        if call not in ('_trusty_send_msg', '_trusty_read_msg'):
            continue
        ret = ret_of(ev, i)
        if ret is None or ret < 0:
            continue
        frames = [dev.sym(img, f) for f in e['frames']]
        m = next((METHOD.search(f).group(1) for f in frames if METHOD.search(f)), '')
        out.append({'t': round((e['t'] - t0) / 1e6, 3), 'who': lane(dev, e)[0],
                    'op': call[8:12], 'bytes': ret, 'method': m.replace('Hwkey>', 'Hwkey')})
    return out


def mark(ev, n):
    """The time of the program's mark n (HINT #122 with x0 = 3, x1 = n)."""
    return next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == n)


def summary(ev, dev, t0=None, t1=None):
    """Counts over createOperation, or over t0 .. t1."""
    t0 = mark(ev, 1) if t0 is None else t0
    t1 = mark(ev, 2) if t1 is None else t1
    c = collections.Counter()
    for e in ev:
        if not t0 <= e['t'] <= t1:
            continue
        line = describe(dev, e, t0)
        for key, pat in (('host_ffa_run', r'FFA_RUN_32 +at arm_smccc_1_2_smc'),
                         ('notif_get', r'SMC  NS-EL1 .*FFA_NOTIFICATION_INFO_GET'),
                         ('el3_entries', r'EXC  EL3 BL31'), ('s_el2_entries', r'EXC  S-EL2 Hafnium'),
                         ('el2_entries', r'EXC  NS-EL2 pKVM')):
            if re.search(pat, line):
                c[key] += 1
        v = virtio_msg(e)
        if v and e['el'] == 1:
            c['vm_ffa_' + ('tx' if 'TX' in v else 'rx' if 'RX' in v else 'other')] += 1
    c['ms'] = round((t1 - t0) / 1e6, 1)
    return dict(c)


# ---------------------------------------------------------------- AuthMgr
TA_CALLS = ('_trusty_send_msg', '_trusty_read_msg', '_trusty_connect', '_trusty_dup', '_trusty_close',
            '_trusty_accept', '_trusty_accept2', '_trusty_port_create')
# frames that every binder RPC message has: not what tells one message from another
PLUMBING = re.compile(r'RpcState::(rpcRec|rpcSend|getAndExecuteCommand|drainCommands|processCommand|'
                      r'transactInternal|processTransact\w*|waitForReply)|RpcSession::transact|'
                      r'BpBinder::transact|AIBinder_transact|ARpcServerTrusty_handleMessage|'
                      r'RpcServerTrusty::handleMessage|run_event_loop|EventLoop<|main_loop|'
                      r'interruptableWriteFully|interruptableReadFully|lang_start|libc_start|'
                      r'^(main|0x[0-9a-f]+)$|_app::main|chan_event_handler_proc|on_transact|'
                      r'InterfaceClassMethods|ABBinder::onTransact|BBinder::transact|Manager<')
SETUP = re.compile(r'setupPreconnectedClient|initAndAddConnection|addOutgoingConnection|'
                   r'getRemoteMaxThreads|RpcSession::readId|handleConnect|preJoinSetup')


def ta_calls(ev, dev):
    """The system calls of the trusted apps (VM and TEE) that open, pass or use a channel."""
    out = []
    for i, e in enumerate(ev):
        if e['type'] != 'SVC' or e['el'] != 0 or (e['ns'] and e['vmid'] != dev.sec_vmid):
            continue
        ctx, img = dev.ctx(e)
        if img is None or isinstance(img, tuple):
            continue
        call = dev.sym(img, e['pc'])
        if call not in TA_CALLS:
            continue
        ret = ret_of(ev, i)
        if call in ('_trusty_send_msg', '_trusty_read_msg') and (ret is None or ret < 0):
            continue
        out.append({'t': e['t'], 'who': lane(dev, e)[0], 'call': call[8:], 'ret': ret,
                    'vcpu': e['vcpu'], 'frames': [dev.sym(img, f).strip() for f in e['frames']]})
    return out


def log_time(ev, dev, t0, t1):
    """Per trusted app: the number of log writes (writev) and the time from each call to its
    return (ms). A line goes out character by character through the console of its kernel."""
    out = collections.defaultdict(lambda: [0, 0.0])
    for i, e in enumerate(ev):
        if not t0 <= e['t'] <= t1 or e['type'] != 'SVC' or e['el'] != 0 or (e['ns'] and e['vmid'] != dev.sec_vmid):
            continue
        ctx, img = dev.ctx(e)
        if img is None or isinstance(img, tuple) or dev.sym(img, e['pc']) != '_trusty_writev':
            continue
        for x in ev[i + 1:i + 60000]:
            if x['type'] == 'ERET' and ((x['spsr'] >> 2) & 3) == 0 and x['to'] == e['pc'] + 4 \
                    and x['ns'] == e['ns'] and x['vmid'] == e['vmid'] and x['ttbr0'] == e['ttbr0']:
                o = out[lane(dev, e)[0]]
                o[0] += 1
                o[1] += (x['t'] - e['t']) / 1e6
                break
    return {k: [v[0], round(v[1], 1)] for k, v in out.items()}


def rpc_method(frames):
    """Interface.method of the AIDL proxy (Rust or C++) in a client's frames, or a known call."""
    for f in frames:
        m = re.search(r'::I(\w+)::Bp\w+ as .*>::(\w+)(?: \(\.[\w.]+\))?$', f) or re.search(r'\bBp(\w+)::(\w+)\(', f)
        if m and m[2] not in ('transact', 'getInterfaceDescriptor'):
            return f'I{m[1]}.{m[2]}' if not m[1].startswith('I') else f'{m[1]}.{m[2]}'
    for f in frames:
        if 'Hwkey>::derive' in f:
            return 'Hwkey.derive'
    return ''


def classify(c):
    fr = c['frames']
    if any('maybeSendDecStrong' in f for f in fr):
        return 'decstrong'
    if any('getInterfaceDescriptor' in f for f in fr):
        return 'descriptor'
    if any(SETUP.search(f) for f in fr):
        return 'setup'
    return ''


def ta_messages(calls, t0):
    """Every message a trusted app sent: the app that read it, the bytes, what it is.
    The reader is the app that next reads a message of that size (a binder RPC message is read
    as its 16 byte header, then the rest)."""
    reads = [c for c in calls if c['call'] == 'read_msg']
    used = set()
    msgs = []
    for c in calls:
        if c['call'] != 'send_msg':
            continue
        n = c['ret']
        hit = None
        for k, r in enumerate(reads):
            if r['t'] <= c['t'] or k in used or r['who'] == c['who']:
                continue
            if r['t'] - c['t'] > 400e6:
                break
            rpc = any('RpcState' in f or 'RpcSession' in f for f in c['frames'][:5])
            if r['ret'] == n - 16 and n >= 24 and rpc:
                # the header read of this message: the 16 byte read of the same app just before
                h = next((j for j in range(k - 1, max(k - 6, -1), -1) if reads[j]['who'] == r['who']
                          and reads[j]['ret'] == 16 and j not in used and reads[j]['t'] > c['t']), None)
                if h is not None:
                    used.add(h)
                hit = k
                break
            if r['ret'] == n and n < 24:
                hit = k
                break
            if r['ret'] == n and n >= 24 and not rpc:
                hit = k      # not binder RPC: the token of a raw connection, a hwkey request
                break
        if hit is None:
            continue
        used.add(hit)
        r = reads[hit]
        fn = [brief(f) for f in c['frames'] if not PLUMBING.search(f)][:5]
        msgs.append({'t': round((c['t'] - t0) / 1e6, 3), 'rt': round((r['t'] - t0) / 1e6, 3),
                     'from': c['who'], 'to': r['who'], 'bytes': n, 'kind': classify(c),
                     'method': rpc_method(c['frames']), 'vcpu': c['vcpu'], 'fn': fn,
                     'rfn': [brief(f) for f in r['frames'] if not PLUMBING.search(f)][:3]})
    # a request and its reply: the next message back, before the sender's next message there
    for i, m in enumerate(msgs):
        if m['method'] and not m['kind']:
            m['kind'] = 'call'
        if m['kind'] not in ('call', 'descriptor', 'setup') or m.get('re'):
            continue
        for x in msgs[i + 1:]:
            if x['kind'] == 'decstrong':
                continue
            if x['from'] == m['to'] and x['to'] == m['from'] and not x['kind']:
                x['kind'], x['method'], x['re'] = 'reply' if m['kind'] == 'call' else m['kind'], m['method'], 1
                break
            if x['from'] == m['from'] and x['to'] == m['to']:
                break
    return msgs


def ta_events(calls, t0):
    """connect, dup, accept, port_create of the trusted apps: where channels come from."""
    out = []
    for c in calls:
        if c['call'] in ('send_msg', 'read_msg', 'close'):
            continue
        fn = [brief(f) for f in c['frames'] if not PLUMBING.search(f)][:4]
        out.append({'t': round((c['t'] - t0) / 1e6, 3), 'who': c['who'], 'call': c['call'],
                    'ret': c['ret'], 'fn': fn})
    return out


def find(msgs, method, kind='call', frm=None, to=None, after=0.0, nth=0):
    hits = [m for m in msgs if m['method'].endswith(method) and m['kind'] == kind and m['t'] >= after
            and (frm is None or frm in m['from']) and (to is None or to in m['to'])]
    return hits[nth] if len(hits) > nth else None


def authmgr_times(boot, first):
    """The spans the page reports, from the messages of one cycle (ms)."""
    out = {}
    a, b = find(boot, 'initAuthentication'), find(boot, 'completeAuthentication', 'reply')
    if a and b:
        out['phase1'] = round(b['rt'] - a['t'], 1)
    for key, msgs, hal in (('boot_conn', boot, 'hwcryptohal'), ('first_conn', first, 'storage')):
        add = find(msgs, 'addConnection', frm='keymint')
        fd = find(msgs, 'addConnection', 'reply', to='keymint')
        az = find(msgs, 'authorizeAndConnectClientToTrustedService', after=add['t'] if add else 0)
        azr = find(msgs, 'authorizeAndConnectClientToTrustedService', 'reply', after=add['t'] if add else 0)
        if add and fd and az and azr:
            out[key] = {'total': round(fd['rt'] - add['t'], 1), 'fe_before': round(az['t'] - add['rt'], 1),
                        'be': round(azr['t'] - az['rt'], 1), 'fe_after': round(fd['t'] - azr['rt'], 1)}
    return out


def authmgr_scene(path, kind):
    ev = load_run(path)
    dev = Device(ev)
    if kind == 'boot':
        t0, t1 = mark(ev, 10), mark(ev, 13)
    else:
        t0, t1 = mark(ev, 1), mark(ev, 2)
    calls = ta_calls(ev, dev)
    msgs = [m for m in ta_messages(calls, t0) if 0 <= m['t'] <= (t1 - t0) / 1e6]
    events = [x for x in ta_events(calls, t0) if 0 <= x['t'] <= (t1 - t0) / 1e6]
    placed = sorted(f'{k[0]} {v.name}' for k, v in dev.placed_apps.items())
    return {'run': os.path.basename(path), 'ms': round((t1 - t0) / 1e6, 1), 'msgs': msgs,
            'events': events, 'summary': summary(ev, dev, t0, t1), 'apps': placed,
            'log': log_time(ev, dev, t0, t1)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['dump', 'path', 'authmgr'])
    ap.add_argument('--out')
    ap.add_argument('--dev')
    ap.add_argument('--more', action='append', default=[])
    ap.add_argument('run')
    ap.add_argument('run2', nargs='?')
    ap.add_argument('--from', dest='t_from', type=float, default=0)
    ap.add_argument('--to', dest='t_to', type=float, default=1e12)
    ap.add_argument('--ctx', default='')
    ap.add_argument('--skip-eret', action='store_true')
    a = ap.parse_args()
    if a.dev:
        global DEV
        DEV = a.dev
    if a.cmd == 'authmgr':
        boot, first = authmgr_scene(a.run, 'boot'), authmgr_scene(a.run2, 'first')
        cycles = [dict(authmgr_times(boot['msgs'], first['msgs']), boot=boot['run'], first=first['run'],
                       create=first['ms'], ffa=[first['summary'].get('vm_ffa_tx'), first['summary'].get('vm_ffa_rx')])]
        for pair in a.more:
            b, f = (authmgr_scene(p, k) for p, k in zip(pair.split(','), ('boot', 'first')))
            cycles.append(dict(authmgr_times(b['msgs'], f['msgs']), boot=b['run'], first=f['run'],
                               create=f['ms'], ffa=[f['summary'].get('vm_ffa_tx'), f['summary'].get('vm_ffa_rx')]))
        out = {'boot': boot, 'first': first, 'cycles': cycles}
        json.dump(out, open(a.out, 'w') if a.out else sys.stdout, ensure_ascii=False, indent=0)
        print(f"boot {len(boot['msgs'])} messages, first {len(first['msgs'])} messages", file=sys.stderr)
        return
    ev = load_run(a.run)
    dev = Device(ev)
    t0 = next((e['t'] for e in ev if e['type'] == 'MARK'), ev[0]['t'])
    print('# placed:', ', '.join(f'{k}={v.name}@{v.bias:#x}' for k, v in dev.placed_apps.items()))
    print(f'# pkvm bias {dev.pkvm.bias:#x}, tee {dev.tee.bias:#x}, vm {dev.vm.bias:#x}')
    if a.cmd == 'path':
        steps = transitions(finish_steps(build_path(ev, dev)))
        out = {'run': os.path.basename(a.run), 'steps': steps, 'messages': messages(ev, dev),
               'summary': summary(ev, dev)}
        json.dump(out, open(a.out, 'w') if a.out else sys.stdout, ensure_ascii=False, indent=0)
        print(f'{len(steps)} steps', file=sys.stderr)
        return
    rx = re.compile(a.ctx) if a.ctx else None
    for e in ev:
        t = (e['t'] - t0) / 1e6
        if t < a.t_from or t > a.t_to:
            continue
        if a.skip_eret and e['type'] == 'ERET':
            continue
        line = describe(dev, e, t0)
        if rx and not rx.search(line):
            continue
        print(line)


if __name__ == '__main__':
    main()
