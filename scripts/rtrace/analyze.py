#!/usr/bin/env python3
"""Read the records of scripts/rtrace/rtrace.c and name what they show.

Usage: scripts/rtrace/analyze.py dump RUN [--from MS] [--to MS] [--ctx PATTERN]
       scripts/rtrace/analyze.py path RUN --out FILE.json

RUN is build/rtrace/out/run.<n>.bin. Device data of the same boot (scripts/rtrace/collect.sh)
is in build/rtrace/dev: kallsyms, threads.txt, maps/<name>.<pid>.maps and lib/<device path>.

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
    d = open(path, 'rb').read()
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
    n = 0
    for m in re.finditer(r'__KVM_HOST_SMCCC_FUNC_(\w+)', body):
        if m.start() > 0 and body[m.start() - 3:m.start()] == '/* ':
            continue
        n += 1
        t['pkvm'][n] = m[1]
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
# Anchors of the path, in order. Each is the first record after the previous anchor whose
# description (as in dump) matches `m` (and, with same=True, on the previous anchor's vCPU).
# follow: 'none'; 'sys' = the exception entry it causes and the return to the same level;
# 'chain' = every level change on that vCPU until it is back at the anchor's level.
SPEC = [
    # phase, follow, same vCPU, pattern, title, note
    ('app', 'none', False, r'MARK .*mark 3 1', 'createOperation 시작',
     '시험 앱이 keystore2에 서명 연산을 연다. 이 표시부터 기록이 켜져 있다.'),
    ('app', 'entry', True, r'SVC  NS-EL0 rtrace_app .* ioctl .*IPCThreadState::transact',
     'binder transaction',
     'BpKeystoreSecurityLevel::createOperation → AIBinder_transact → IPCThreadState::transact → ioctl(BINDER_WRITE_READ). 앱 스레드는 여기서 답을 기다린다.'),
    ('keystore2', 'none', False, r'ERET NS-EL1 Linux \[keystore2\] +-> NS-EL0 keystore2 \[keystore2\]: __ioctl',
     'keystore2가 요청을 받음', 'binder driver(Rust binder)가 keystore2의 binder 스레드를 깨워 transaction을 넘긴다.'),
    ('keystore2', 'sys', True, r'SVC  NS-EL0 keystore2 \[keystore2\] +pread64 .*sqlite3',
     'key entry 읽기', 'keystore2가 SQLite DB에서 key blob과 key 정보를 읽는다(pread64).'),
    ('keystore2', 'sys', True, r'SVC  NS-EL0 keystore2 \[keystore2\] +openat .*check_key_permission',
     '권한 확인', 'check_key_permission → getcon: 호출자의 SELinux context를 읽어 key 사용 권한을 본다.'),
    ('vsock', 'sys', True, r'SVC  NS-EL0 keystore2 \[keystore2\] +sendmsg .*RpcTransportRaw',
     'KeyMint begin 전송', 'IKeyMintDevice는 binder RPC over vsock(CID 200)이다. RpcTransportRaw::interruptableWriteFully → sendmsg.'),
    ('vsock', 'sys', False, r'SVC  NS-EL0 crosvm_security_vm \[vhost_vsock\] read',
     'crosvm vhost-vsock 깨어남', 'host kernel의 vhost-vsock이 데이터를 VM의 virtqueue에 넣고 eventfd로 알린다. crosvm의 vhost worker(Worker<Vsock>) 스레드가 그 eventfd를 읽는다.'),
    ('vsock', 'sys', True, r'SVC  NS-EL0 crosvm_security_vm \[vhost_vsock\] write',
     'VM에 인터럽트', '같은 worker가 VM의 인터럽트 eventfd에 써서 가상 인터럽트를 건다.'),
    ('vm', 'chain', False, r'HVC  NS-EL1 Linux \[vcpu\d\] +pkvm __kvm_adjust_pc .*kvm_arm_vcpu_enter_exit',
     'VM vCPU 실행', 'crosvm vCPU 스레드: KVM_RUN ioctl → kvm_arch_vcpu_ioctl_run → kvm_arm_vcpu_enter_exit(HVC). pKVM이 가상 인터럽트를 걸어 VM으로 들어간다(ERET).',
     r'ERET NS-EL2 pKVM +-> NS-EL1 Trusty \(VM\)'),
    ('vm', 'none', False, r'IRQ  NS-EL1 Trusty \(VM\)',
     'VM Trusty가 인터럽트 처리', 'VM의 Trusty kernel이 virtio-vsock 인터럽트를 받고, vsock_rx_loop가 데이터를 TIPC 채널로 넘긴다.'),
    ('vm', 'none', False, r'ERET NS-EL1 Trusty \(VM\) +-> NS-EL0 VM keymint: _trusty_wait',
     'VM KeyMint TA가 깨어남', 'wait()가 돌아온다. KeyMint TA는 binder RPC 서버(RpcState::drainCommands)로 요청을 읽는다.'),
    ('vm', 'sys', True, r'SVC  NS-EL0 VM keymint +svc +at _trusty_read_msg < android::RpcState::rpcRec',
     'RPC 요청 읽기', 'read_msg: begin 요청의 parcel을 TIPC 메시지에서 꺼낸다.'),
    ('vm', 'sys', True, r'SVC  NS-EL0 VM keymint +svc +at _trusty_gettime < .*BBinder::transact',
     'IKeyMintDevice::begin 실행', 'BBinder::transact → begin. key blob을 열려면 key 암호화 key가 필요하고, 그 key는 TEE의 hwcrypto가 DICE 정책으로 유도한다.'),
    ('tee', 'sys', True, r'SVC  NS-EL0 VM keymint +svc +at _trusty_send_msg < android::RpcState::rpcSend',
     'TEE hwcrypto에 RPC', 'IHwCryptoKey로 가는 binder RPC. 연결은 AuthMgr로 인증된 vsock이고, 전송로는 virtio-msg over FF-A다.'),
    ('tee', 'chain', True, r'HVC  NS-EL1 Trusty \(VM\) +FFA_MSG_SEND_DIRECT_REQ2_64',
     'FF-A direct request', 'VM의 vsock::msg driver가 FFA_MSG_SEND_DIRECT_REQ2를 낸다. pKVM(kvm_guest_ffa_handler) → SMC → EL3 SPMD → Hafnium → TEE Trusty. TEE는 메시지를 받아 두고(handle_req_callback) 처리할 thread를 깨우려 HF_INTERRUPT_SEND_IPI를 부른 뒤 바로 응답한다. 응답이 pKVM에 돌아왔을 때 host에 인터럽트가 와 있어 pKVM은 VM 대신 host로 나간다.'),
    ('tee', 'chain', False, r'SMC  NS-EL1 Linux \[kworker[^]]*\] +FFA_NOTIFICATION_INFO_GET',
     'host가 TEE 일거리를 확인', 'Hafnium이 올린 schedule receiver 인터럽트를 host가 받는다. crosvm의 vCPU 스레드가 밀려나고, kworker의 ffa_sched_recv_irq_work_fn이 FFA_NOTIFICATION_INFO_GET으로 어느 TEE CPU에 일이 있는지 묻는다.'),
    ('tee', 'chain:6', False, r'SMC  NS-EL1 Linux \[trusty-nop-\d\] +FFA_RUN_32',
     'host가 TEE에 CPU를 줌', 'host Trusty driver의 nop 스레드: trusty_std_call → ffa_run. pKVM이 SMC를 EL3로 넘기고 Hafnium이 Trusty vCPU를 돌린다.'),
    ('tee', 'none', False, r'ERET S-EL1 Trusty \(TEE\) +-> S-EL0 hwcryptohal: _trusty_wait',
     'hwcrypto HAL TA가 깨어남', 'TEE Trusty가 vsock 메시지를 hwcryptohal TA의 채널에 넣고 wait()를 돌려준다.'),
    ('tee', 'sys', True, r'SVC  S-EL0 hwcryptohal +svc +at _trusty_read_msg < android::RpcState::rpcRec',
     'RPC 요청 읽기 (TEE)', 'hwcryptohal TA도 binder RPC 서버다. 요청 parcel을 읽는다.'),
    ('tee', 'sys', True, r'SVC  S-EL0 hwcryptohal +svc +at _trusty_connect < .*derive_caller_unique_key',
     'DICE 정책에 묶인 key 유도', 'TrustyDeviceKeys::derive_caller_unique_key: 호출자(VM KeyMint)의 DICE 정책으로 key를 유도하려고 HWKEY 서비스에 연결한다.'),
    ('tee', 'sys', False, r'SVC  S-EL0 hwcrypto +svc +at _trusty_accept2',
     'HWKEY TA가 연결을 받음', 'hwcrypto TA(HWKEY 제공자)가 연결을 받는다. 장치 고유 key(HBK)는 이 TA 안에만 있다.'),
    ('tee', 'sys', False, r'SVC  S-EL0 hwcryptohal +svc +at _trusty_send_msg < <hwkey::Hwkey>::derive',
     'Hwkey::derive 요청', 'hwcryptohal이 key 유도 요청을 HWKEY에 보낸다.'),
    ('tee', 'sys', False, r'SVC  S-EL0 hwcrypto +svc +at _trusty_send_msg',
     'HWKEY가 유도한 key를 돌려줌', 'hwkey_chan_handle_msg: HBK와 요청의 context로 key를 유도해 답한다.'),
    ('tee', 'sys', False, r'SVC  S-EL0 hwcryptohal +svc +at _trusty_read_msg < <hwkey::Hwkey>::derive',
     '유도 결과 수신', 'hwcryptohal이 HWKEY의 답을 읽는다.'),
    ('tee', 'sys', False, r'SVC  S-EL0 hwcryptohal +svc +at _trusty_connect < rpcbinder::session::request_fd_wrapper',
     'AuthMgr-BE에 연결', 'RpcSession::setupPreconnectedClient: hwcryptohal이 AuthMgr-BE에 binder RPC 연결을 연다.'),
    ('tee', 'sys', False, r'SVC  S-EL0 authmgr-be +svc +at _trusty_accept2',
     'AuthMgr-BE가 연결을 받음', 'authmgr_be_app::main → accept2 → ARpcServerTrusty_handleConnect.'),
    ('tee', 'sys', False, r'SVC  S-EL0 hwcryptohal +svc +at _trusty_send_msg < android::RpcTransportTipcTrusty::interruptableWriteFully',
     'hwcryptohal이 RPC를 보냄', 'RpcTransportTipcTrusty::interruptableWriteFully → send_msg.'),
    ('tee', 'chain', False, r'HVC  NS-EL1 Trusty \(VM\) +FFA_MSG_SEND_DIRECT_REQ2_64',
     'VM이 TEE의 답을 가져옴', 'pKVM은 FF-A notification을 VM에 넘기지 않아 VM의 virtio-msg driver는 poll로 동작한다. 보낼 것이 있을 때, 그리고 vsock_rx_loop가 10 ms 대기에서 깰 때 direct request로 TEE에 쌓인 메시지를 가져간다.'),
    ('tee', 'none', False, r'ERET NS-EL1 Trusty \(VM\) +-> NS-EL0 VM keymint: _trusty_wait',
     'KeyMint가 hwcrypto의 첫 답을 받음', '첫 RPC는 연결 준비부터 한다: AuthMgr로 VM의 DICE 인증서를 확인하고 hwcrypto 세션을 연다. 그동안 VM과 TEE가 FF-A로 여러 번 주고받는다(아래 요약).'),
    ('tee', 'sys', True, r'SVC  NS-EL0 VM keymint +svc +at _trusty_read_msg < android::RpcState::rpcRec',
     'TEE의 답 읽기 (VM)', 'read_msg: hwcrypto의 답 parcel을 읽는다.'),
    ('reply', 'sys', False, r'SVC  NS-EL0 VM keymint +svc +at _trusty_send_msg < android::RpcState::rpcSend\(.* < android::RpcState::processTransactInternal',
     'KeyMint가 begin 결과를 보냄', '여러 번의 TEE 왕복(아래 요약) 뒤, begin의 답(operation 핸들)을 keystore2로 보낸다.'),
    ('reply', 'chain', True, r'EXC  NS-EL2 pKVM .*EC=0x24',
     'virtqueue 알림이 pKVM에 trap', 'VM의 virtio-vsock(PCI)이 notify 레지스터에 쓴다. 이 쓰기는 stage-2 data abort(EC 0x24)로 pKVM에 들어오고, pKVM은 host로 나가 KVM이 처리한다.'),
    ('reply', 'none', False, r'ERET NS-EL1 Linux \[keystore2\] +-> NS-EL0 keystore2 \[keystore2\]: __ppoll',
     'keystore2가 깨어남', 'host 쪽 vhost-vsock이 virtqueue의 데이터를 keystore2의 vsock 소켓에 넣는다(kernel 안이라 EL 전환이 없다). 기다리던 ppoll이 돌아온다.'),
    ('reply', 'sys', True, r'SVC  NS-EL0 keystore2 \[keystore2\] +recvmsg .*receiveMessageFromSocket',
     'keystore2가 답을 읽음', 'receiveMessageFromSocket → recvmsg로 begin의 답을 읽는다.'),
    ('reply', 'sys', True, r'SVC  NS-EL0 keystore2 \[keystore2\] +ioctl .*(sendReply|IPCThreadState)',
     'keystore2가 앱에 답함', 'CreateOperationResponse(IKeystoreOperation 핸들)를 binder reply로 보낸다.'),
    ('app', 'none', False, r'ERET NS-EL1 Linux \[rtrace_app\] +-> NS-EL0 rtrace_app',
     '앱이 깨어남', '앱 스레드의 ioctl이 binder reply와 함께 돌아온다.'),
    ('app', 'none', False, r'MARK .*mark 3 2', 'createOperation 끝', '앱으로 돌아왔다. 이어서 update, finish가 같은 길로 간다(VM KeyMint 안에서 끝나며 TEE는 부르지 않음).'),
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


def step_of(dev, e, t0, prev_to=None):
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


def build_path(ev, dev):
    t0 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 1)
    lines = [describe(dev, e, t0) for e in ev]
    steps, prev, last_lane = [], None, {}
    for n, item in enumerate(SPEC):
        phase, follow, same, pat, title, note = item[:6]
        then = re.compile(item[6]) if len(item) > 6 else None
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
                hit = i
                break
        if hit is None:
            print(f'anchor {n} not found: {title}', file=sys.stderr)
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
            e = ev[j]
            rec = step_of(dev, e, t0, last_lane.get(e['vcpu']))
            last_lane[e['vcpu']] = (rec.get('to') or rec['from'], rec.get('to_label') or rec['from_label'])
            rec['phase'] = phase
            rec['anchor'] = n
            if k == 0:
                rec['title'], rec['note'] = title, note
            steps.append(rec)
        prev = max(group) if follow == 'none' else hit
    return steps


BORING = re.compile(r'^(_trusty|android::|std::|core::|<std::|<core::|<tipc::|tipc::|<alloc::|alloc::|'
                    r'libc_start|main$|AIBinder|ARpc|rpcbinder::|<rpcbinder::|<binder::|binder::|0x|'
                    r'<android_|android_|<dyn |hwcryptohal_common::|<hwcryptohal_common::|'
                    r'<kmr_wire|kmr_wire|<keymint::security_vm::ipc_manager|keymint::security_vm::ipc_manager|'
                    r'authmgr_be_app::main|chan_event_handler_proc|port_event_handler_proc|hwkey_chan_handle_msg|'
                    r'<tipc|<vsock|log::)')


def middle(ev, dev, t_a, t_b):
    """What the TEE and the VM's KeyMint do between two times: per TA syscall the first frame
    that is not IPC plumbing, with repeats folded."""
    t0 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 1)
    out = []
    for e in ev:
        t = (e['t'] - t0) / 1e6
        if not t_a <= t <= t_b or e['type'] != 'SVC' or e['el'] != 0:
            continue
        if e['ns'] and e['vmid'] != dev.sec_vmid:
            continue
        ctx, img = dev.ctx(e)
        if img is None or isinstance(img, tuple):
            continue
        frames = [dev.sym(img, f) for f in e['frames']]
        what = next((f for f in frames if not BORING.search(f)), None)
        if not what:
            continue
        who = lane(dev, e)[0]
        call = dev.sym(img, e['pc']).replace('_trusty_', '')
        if out and out[-1]['who'] == who and out[-1]['what'] == what:
            out[-1]['n'] += 1
            out[-1]['t1'] = round(t, 3)
            continue
        out.append({'t': round(t, 3), 't1': round(t, 3), 'who': who, 'what': what, 'call': call, 'n': 1})
    return out


def summary(ev, dev):
    """What happens between the first TEE round trip and the reply: counts per kind."""
    t0 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 1)
    t1 = next(e['t'] for e in ev if e['type'] == 'MARK' and e['x'][0] == 3 and e['to'] == 2)
    c = collections.Counter()
    for e in ev:
        if not t0 <= e['t'] <= t1:
            continue
        line = describe(dev, e, t0)
        for key, pat in (('vm_ffa_req', r'HVC  NS-EL1 Trusty \(VM\) +FFA_MSG_SEND_DIRECT_REQ2'),
                         ('host_ffa_run', r'FFA_RUN_32 +at arm_smccc_1_2_smc'),
                         ('notif_get', r'SMC  NS-EL1 .*FFA_NOTIFICATION_INFO_GET'),
                         ('hwcryptohal_rpc', r'S-EL0 hwcryptohal +svc +at _trusty_read_msg < android::RpcState::rpcRec'),
                         ('hwkey_derive', r'S-EL0 hwcryptohal +svc +at _trusty_send_msg < <hwkey::Hwkey>::derive'),
                         ('authmgr_accept', r'S-EL0 authmgr-be +svc +at _trusty_accept2'),
                         ('vm_keymint_tee_rpc', r'VM keymint +svc +at _trusty_send_msg < android::RpcState::rpcSend'),
                         ('pkvm_share', r'HVC  NS-EL1 Trusty \(VM\) +0xc600000[34]'),
                         ('el3_entries', r'EXC  EL3 BL31'), ('s_el2_entries', r'EXC  S-EL2 Hafnium'),
                         ('el2_entries', r'EXC  NS-EL2 pKVM')):
            if re.search(pat, line):
                c[key] += 1
    c['ms'] = round((t1 - t0) / 1e6, 1)
    return dict(c)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['dump', 'path'])
    ap.add_argument('--out')
    ap.add_argument('run')
    ap.add_argument('--from', dest='t_from', type=float, default=0)
    ap.add_argument('--to', dest='t_to', type=float, default=1e12)
    ap.add_argument('--ctx', default='')
    ap.add_argument('--skip-eret', action='store_true')
    a = ap.parse_args()
    ev = load_run(a.run)
    dev = Device(ev)
    t0 = next((e['t'] for e in ev if e['type'] == 'MARK'), ev[0]['t'])
    print('# placed:', ', '.join(f'{k}={v.name}@{v.bias:#x}' for k, v in dev.placed_apps.items()))
    print(f'# pkvm bias {dev.pkvm.bias:#x}, tee {dev.tee.bias:#x}, vm {dev.vm.bias:#x}')
    if a.cmd == 'path':
        steps = finish_steps(build_path(ev, dev))
        anchors = {s['title']: s['t'] for s in steps if 'title' in s}
        mid = middle(ev, dev, anchors.get('VM이 TEE의 답을 가져옴', 0), anchors.get('KeyMint가 begin 결과를 보냄', 0))
        for m in mid:
            m['what'] = short(m['what'])
        out = {'run': os.path.basename(a.run), 'steps': steps, 'summary': summary(ev, dev), 'middle': mid}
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
