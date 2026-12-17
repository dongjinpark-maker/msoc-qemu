#!/usr/bin/env python3
"""Write the cargo workspace for the Android side of the security VM (system_ext programs).

Usage: gen_workspace.py ROOT OUT
  ROOT  the repository (sources in ROOT/src/trusty, the Android 17 release tree of Trusty with
        packages/modules/Virtualization, frameworks/native, system/keymint, system/core and
        Android's crate collection)
  OUT   the build directory (scripts/security_vm_android_build.sh: build/security-vm-android)

Programs, as Android 17 builds them with Soong:
  trusty_security_vm_launcher   packages/modules/Virtualization/guest/trusty/security_vm/launcher
                                starts the security VM through the (early) Virtualization service
                                and registers its RPC services as IAccessor binders
  keymint_hal_system_vm         system/core/trusty/keymint, the system_ext KeyMint HAL
                                (android.hardware.security.keymint-service.trusty_system_vm):
                                sends the platform values to the VM's KeyMint and provisions it

Same method as android/keymint-hal/gen_workspace.py (the vendor KeyMint HAL): one small
Cargo.toml per crate pointing at the source in the tree, the features of the Android.bp, the
crate collection as a vendored source. Differences: these are system programs, so binder is the
system variant (no android_vendor cfg); RPC binder (rpcbinder) is added; two Android crates
that Soong generates are stand-ins here (rustutils, platformproperties, see their sources).
"""
import json
import pathlib
import shutil
import sys

ROOT = pathlib.Path(sys.argv[1]).resolve()
OUT = pathlib.Path(sys.argv[2]).resolve()
TT = ROOT / "src/trusty"
A17 = ROOT / "src/a17"
GEN = OUT / "gen"
WS = OUT / "ws"
VENDOR = OUT / "vendor"
CRATES = TT / "external/rust/android-crates-io/crates"
BINDER = TT / "frameworks/native/libs/binder/rust"
KM = TT / "system/keymint"
HAL = TT / "system/core/trusty/keymint"
VIRT = TT / "packages/modules/Virtualization"
KMHAL_DIR = ROOT / "android/keymint-hal"
HERE = ROOT / "android/security-vm"

# third-party crates: dependency line as cargo wants it (features as the Android.bp enables them)
DEP = {
    "android_logger": '{ version = "*", default-features = false, features = ["regex"] }',
    "anyhow": '{ version = "*", features = ["std"] }',
    "base64": '{ version = "*", features = ["alloc", "std"] }',
    "der": '{ version = "*", features = ["alloc", "derive", "flagset", "oid", "std", "zeroize"] }',
    "async-trait": '"*"',
    "cfg-if": '"*"',
    "ciborium": '{ version = "*", default-features = false, features = ["std"] }',
    "ciborium-io": '{ version = "*", features = ["std"] }',
    "clap": '{ version = "*", default-features = false, features = ["derive", "error-context", "help", "std", "string", "usage"] }',
    "command-fds": '"*"',
    "coset": '{ version = "*", features = ["std"] }',
    "downcast-rs": '{ version = "*", features = ["std", "sync"] }',
    "enumn": '"*"',
    "env_logger": '{ version = "*", default-features = false }',
    "foreign-types": '"*"',
    "hex": '{ version = "*", features = ["std"] }',
    "libc": '{ version = "*", features = ["extra_traits", "std"] }',
    "log": '{ version = "*", features = ["std"] }',
    "nix": '{ version = "*", features = ["event", "fs", "ioctl", "mman", "poll", "process", "signal", "socket", "term", "time", "uio", "user"] }',
    "regex": '"*"',
    "serde": '{ version = "*", features = ["derive", "rc", "std"] }',
    "serde_json": '{ version = "*", features = ["std"] }',
    "shared_child": '{ version = "*", default-features = false }',
    "static_assertions": '"*"',
    "thiserror": '"*"',
    "zerocopy": '{ version = "*", features = ["alloc", "derive", "std"] }',
    "zeroize": '{ version = "*", default-features = false, features = ["alloc", "zeroize_derive"] }',
    "x509-cert": '{ version = "*", default-features = false }',
    "xml-rs": '"*"',
}

AIDL_DEPS = ["async-trait", "binder", "zerocopy"]

# local crates: name -> (kind, source root, features, dependencies (local or DEP keys, or a
# (crate, dependency line) pair for this crate only), build.rs)
LOCAL = {
    # binder for Rust, system variant
    "binder_ndk_sys": ("lib", BINDER / "sys/lib.rs", ["std"], ["libc"], KMHAL_DIR / "build_rs/binder_ndk_sys.rs"),
    "binder_ndk_compat_bindgen": ("lib", GEN / "binder_ndk_compat_bindgen.rs", [], ["binder_ndk_sys"], None),
    "binder_rs_ndk_compat": ("lib", BINDER / "src/cpp/lib.rs", [], ["binder_ndk_compat_bindgen", "binder_ndk_sys"],
                             KMHAL_DIR / "build_rs/binder_rs_ndk_compat.rs"),
    "binder": ("lib", BINDER / "src/lib.rs", ["std", "kernel_ipc", "android_ndk_compat_symbols"],
               ["binder_ndk_sys", "binder_rs_ndk_compat", "downcast-rs", "libc", "log", "static_assertions", "zerocopy"], None),
    "binder_rpc_unstable_bindgen": ("lib", GEN / "binder_rpc_unstable_bindgen.rs", [], ["binder_ndk_sys"],
                                    HERE / "build_rs/binder_rpc_unstable_bindgen.rs"),
    "rpcbinder": ("lib", BINDER / "rpcbinder/src/lib.rs", [],
                  ["binder_ndk_sys", "binder_rpc_unstable_bindgen", "binder", "cfg-if", "downcast-rs",
                   "foreign-types", "libc", "log"], None),
    # AIDL (generated by the build script)
    "android_hardware_security_secureclock": ("lib", GEN / "aidl/secureclock/lib.rs", ["std"], AIDL_DEPS, None),
    "android_hardware_security_sharedsecret": ("lib", GEN / "aidl/sharedsecret/lib.rs", ["std"], AIDL_DEPS, None),
    "android_hardware_security_rkp": ("lib", GEN / "aidl/rkp/lib.rs", ["std"], AIDL_DEPS, None),
    "android_hardware_security_keymint": ("lib", GEN / "aidl/keymint/lib.rs", ["std"],
                                          AIDL_DEPS + ["android_hardware_security_secureclock"], None),
    "android_trusty_commservice": ("lib", GEN / "aidl/commservice/lib.rs", ["std"], AIDL_DEPS, None),
    "android_trusty_provisioning": ("lib", GEN / "aidl/provisioning/lib.rs", ["std"], AIDL_DEPS, None),
    "android_system_virtualizationcommon": ("lib", GEN / "aidl/virtualizationcommon/lib.rs", ["std"], AIDL_DEPS, None),
    "android_system_virtualizationservice": ("lib", GEN / "aidl/virtualizationservice/lib.rs", ["std"],
                                             AIDL_DEPS + ["android_system_virtualizationcommon"], None),
    # stand-ins for two generated Android crates
    "rustutils": ("lib", KMHAL_DIR / "rustutils/src/lib.rs", [], [], None),
    "platformproperties": ("lib", HERE / "platformproperties/src/lib.rs", [], ["rustutils"], None),
    # KeyMint HAL for the security VM
    "kmr_derive": ("proc-macro", KM / "derive/src/lib.rs", [], ["proc-macro2", "quote", "syn"], None),
    "kmr_wire": ("lib", KM / "wire/src/lib.rs", [],
                 ["ciborium", "ciborium-io", "coset", "enumn", "kmr_derive", "log", "zeroize"], None),
    "kmr_hal_conversions": ("lib", KM / "hal/conversions/src/lib.rs", ["hal_v2", "hal_v3", "hal_v4", "hal_v5"],
                            ["android_hardware_security_keymint", "android_hardware_security_rkp",
                             "android_hardware_security_secureclock", "android_hardware_security_sharedsecret",
                             "binder", "kmr_wire", "log"], None),
    "kmr_hal": ("lib", KM / "hal/src/lib.rs", ["hal_v2", "hal_v3", "hal_v4", "hal_v5"],
                ["android_hardware_security_keymint", "android_hardware_security_rkp",
                 "android_hardware_security_secureclock", "android_hardware_security_sharedsecret",
                 "binder", "ciborium", "ciborium-io", "hex", "kmr_derive", "kmr_hal_conversions", "kmr_wire",
                 "log", "regex", "rustutils", "thiserror"], None),
    "kmr_hal_nonsecure": ("lib", TT / "hardware/interfaces/security/keymint/aidl/default/hal/lib.rs", [],
                          ["binder", "hex", "kmr_hal", "kmr_wire", "libc", "log"], None),
    # userdebug build with keymint_reprovisioning_via_hal (porting_guide.md, stage 2: TEE trusted
    # HALs). Not keymint_rot_nonsecure: the bootloader passes the root of trust to the VM through
    # pvmfw's reference DT (/firmware/android), the VM's KeyMint takes it from there and refuses
    # other values from the HAL (bootloader/app/exynos_main/boot/pvmfw.c, 2026-12-17).
    "keymint_hal_system_vm": ("bin", HAL / "src/keymint_hal_system_vm_main.rs",
                              ["vm_reprovisioning_via_hal"],
                              ["android_logger", "android_trusty_commservice", "android_trusty_provisioning",
                               "anyhow", "binder", "clap", "kmr_hal", "kmr_hal_nonsecure", "kmr_wire", "log",
                               "rustutils"], None),
    # system/core/trusty/keymint/provisioning: attestation IDs and keys for the VM's KeyMint
    # through IProvisioning (scripts/attestation_provision.sh)
    "cbor_util": ("lib", VIRT / "libs/cborutil/src/lib.rs", ["std"],
                  ["ciborium", "coset", "log", "serde"], None),
    "keymint_provisioning_tool": ("bin", HAL / "provisioning/src/main.rs", [],
                                  ["android_logger", "android_trusty_provisioning", "anyhow", "base64",
                                   "binder", "cbor_util", "ciborium", "clap", "der", "log", "rustutils",
                                   "x509-cert", "xml-rs"], None),
    # AVF client and the launcher
    "hypervisor_props": ("lib", VIRT / "libs/hypervisor_props/src/lib.rs", [],
                         ["anyhow", "platformproperties", "rustutils"], None),
    "vmclient": ("lib", VIRT / "libs/libvmclient/src/lib.rs", [],
                 ["android_system_virtualizationcommon", "android_system_virtualizationservice", "binder",
                  "command-fds", "log", "nix", "rpcbinder", "shared_child", "thiserror"], None),
    "vm_launcher": ("lib", VIRT / "guest/trusty/security_vm/launcher/src/lib.rs", [],
                    ["android_system_virtualizationservice", "anyhow", "hypervisor_props", "log", "nix",
                     "serde", "serde_json", "vmclient"], None),
    "trusty_security_vm_launcher": ("bin", VIRT / "guest/trusty/security_vm/launcher/src/main.rs", [],
                                    ["android_system_virtualizationservice", "anyhow", "clap", "env_logger",
                                     "log", "vm_launcher"], None),
    # VTS tests in Rust (scripts/vts_build.sh): the rdroidtest harness of platform_testing, with
    # Android's logger crate (src/a17, scripts/keymint_hal_fetch.sh)
    "logger": ("lib", A17 / "system/logging/rust/src/lib.rs", [],
               ["android_logger", "env_filter", "env_logger", "log"], None),
    "rdroidtest_macro": ("proc-macro", A17 / "platform_testing/libraries/rdroidtest/macro/lib.rs", [],
                         ["proc-macro2", "quote", "syn"], None),
    "rdroidtest": ("lib", A17 / "platform_testing/libraries/rdroidtest/src/lib.rs", [],
                   ["libtest-mimic", "linkme", "log", "logger", "paste", "rdroidtest_macro"], None),
    "vts_secureclock": ("bin", TT / "hardware/interfaces/security/secureclock/aidl/vts/functional/secureclock_aidl_test.rs",
                        [], ["android_hardware_security_secureclock", "binder", "linkme", "rdroidtest"],
                        HERE / "build_rs/rdroidtest.rs"),
    # hwtrust (tools/security/remote_provisioning/hwtrust), the DICE chain and CSR checks of the
    # KeyMint and RKP VTS (C++ through libhwtrust_cxx): the Rust part as a static library, with
    # cxx (external/rust/cxx) and the openssl crate on BoringSSL (bssl-sys) as Android builds them
    "bssl_macros": ("lib", TT / "external/boringssl/src/rust/bssl-macros/src/lib.rs", [], [], None),
    "bssl_sys": ("lib", TT / "external/boringssl/src/rust/bssl-sys/src/lib.rs", [], ["bssl_macros"],
                 HERE / "build_rs/bssl_sys.rs"),
    "openssl": ("lib", TT / "external/rust/crates/openssl/src/lib.rs", ["unstable_boringssl"],
                ["bitflags", "bssl_sys", "cfg-if", "foreign-types", "libc", "once_cell", "openssl-macros"],
                HERE / "build_rs/openssl.rs"),
    "hwtrust": ("lib", A17 / "tools/security/remote_provisioning/hwtrust/src/lib.rs", [],
                ["anyhow", "base64", "bssl_sys", "chrono", "ciborium", "clap", "coset", "foreign-types", "hex",
                 "itertools", "openssl", "serde_json", "thiserror"], None),
    "cxxbridge_macro": ("proc-macro", A17 / "external/rust/cxx/macro/src/lib.rs", [],
                        ["indexmap", "proc-macro2", "quote", "syn"], None),
    "cxx": ("lib", A17 / "external/rust/cxx/src/lib.rs", ["alloc", "std"], ["cxxbridge_macro", "foldhash"], None),
    "hwtrust_cxx_bridge": ("staticlib", A17 / "tools/security/remote_provisioning/hwtrust/cxxbridge/lib.rs", [],
                           ["coset", "cxx", "hwtrust"], None),
    # the code generator of cxx (a host program; Android: cxxbridge-cmd)
    "cxxbridge": ("bin", A17 / "external/rust/cxx/gen/cmd/src/main.rs", [],
                  ["clap", "codespan-reporting", "indexmap",
                   ("proc-macro2", '{ version = "*", features = ["span-locations"] }'), "quote", "syn"], None),
}
# crates of the VTS harness (the Android.bp of each enables no extra feature)
DEP.update({"env_filter": '"*"', "libtest-mimic": '"*"', "linkme": '"*"', "paste": '"*"'})
# hwtrust, openssl and cxx (as their Android.bp: chrono with "now" only, foldhash without std)
DEP.update({"base64": '"*"', "bitflags": '"*"', "chrono": '{ version = "*", default-features = false, features = ["now"] }',
            "codespan-reporting": '"*"', "foldhash": '{ version = "*", default-features = false }',
            "indexmap": '"*"', "itertools": '"*"', "once_cell": '"*"', "openssl-macros": '"*"'})
# proc-macro helpers (no Android.bp features)
DEP.update({"proc-macro2": '"*"', "quote": '"*"', "syn": '{ version = "*", features = ["derive", "parsing", "full", "extra-traits"] }'})


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def vendor():
    """Android's crates as a cargo directory source, plus the build-script helpers that Android
    does not ship (src/a17/crates.io, scripts/keymint_hal_fetch.sh)."""
    if VENDOR.exists():
        shutil.rmtree(VENDOR)
    VENDOR.mkdir(parents=True)
    dirs = sorted(p for p in CRATES.iterdir() if (p / "Cargo.toml").exists())
    dirs += sorted(p for p in (A17 / "crates.io").iterdir() if (p / "Cargo.toml").exists())
    # links to the files of each crate, not copies (the collection is about 700 MB): only
    # Cargo.toml is rewritten, and cargo's checksum file is added
    skip = {"Android.bp", "METADATA", "cargo_embargo.json", "patches", "Cargo.toml"}
    for src in dirs:
        dst = VENDOR / src.name
        dst.mkdir()
        for entry in src.iterdir():
            if entry.name in skip or entry.name.startswith((".git", "MODULE_LICENSE_")):
                continue
            (dst / entry.name).symlink_to(entry)
        shutil.copy(src / "Cargo.toml", dst / "Cargo.toml")
        (dst / ".cargo-checksum.json").write_text(json.dumps({"files": {}}))
        relax(dst / "Cargo.toml")


def relax(path):
    """Accept any version of a dependency: Android has one version of each crate and Soong links
    that one whatever a Cargo.toml asks for."""
    out, in_dep = [], False
    for line in path.read_text().splitlines():
        if line.startswith("["):
            in_dep = "dependencies." in line
        elif in_dep and line.startswith("version = "):
            line = 'version = "*"'
        out.append(line)
    path.write_text("\n".join(out) + "\n")


# Crates that only Windows targets use and Android does not ship: cargo resolves the
# dependencies of every target, so an empty package stands in (never built for Android).
WINDOWS_STUBS = ["anstyle-wincon", "winapi-util"]
# Optional dependencies of x509-cert, der, spki and their dependencies that Android does not
# ship (Soong builds them without the features that use them); cargo still resolves them. Stubs
# with the features those crates name.
OPTIONAL_STUBS = ["base64ct", "blobby", "pem-rfc7468", "scale-info", "sha1", "sha2-asm", "signature", "time",
                  "tls_codec"]


def windows_stubs():
    for name in WINDOWS_STUBS + OPTIONAL_STUBS:
        d = VENDOR / name
        if d.exists():
            continue
        write(d / "Cargo.toml", f'[package]\nname = "{name}"\nversion = "99.0.0"\nedition = "2021"\n\n[lib]\npath = "lib.rs"\n\n[features]\ndefault = []\nstd = []\nalloc = []\n')
        write(d / "lib.rs", "")
        (d / ".cargo-checksum.json").write_text(json.dumps({"files": {}}))


# the edition of a crate whose Android.bp names another one than Soong's default (2021)
EDITION = {"openssl": "2018"}


def manifest(name, kind, src, features, deps, build_rs):
    edition = EDITION.get(name, "2021")
    lines = ["[package]", f'name = "{name}"', 'version = "0.1.0"', f'edition = "{edition}"']
    if build_rs:
        lines.append('build = "build.rs"')
    lines.append("")
    if kind == "bin":
        lines += ["[[bin]]", f'name = "{name}"', f'path = "{src}"', ""]
    else:
        lines += ["[lib]", f'name = "{name}"', f'path = "{src}"']
        if kind == "proc-macro":
            lines.append("proc-macro = true")
        if kind == "staticlib":
            lines.append('crate-type = ["staticlib"]')
        lines.append("")
    lines.append("[dependencies]")
    for d in deps:
        if isinstance(d, tuple):   # (crate, dependency line) for this crate only
            lines.append(f"{d[0]} = {d[1]}")
        elif d in LOCAL:
            lines.append(f'{d} = {{ path = "../{d}" }}')
        else:
            lines.append(f"{d} = {DEP[d]}")
    lines += ["", "[features]"]
    for f in features:
        lines.append(f"{f} = []")
    lines.append(f"default = {json.dumps(features)}")
    return "\n".join(lines) + "\n"


def main():
    vendor()
    windows_stubs()
    if WS.exists():
        shutil.rmtree(WS)
    for name, (kind, src, features, deps, build_rs) in LOCAL.items():
        d = WS / name
        write(d / "Cargo.toml", manifest(name, kind, src, features, deps, build_rs))
        if build_rs:
            shutil.copy(build_rs, d / "build.rs")
    members = ", ".join(f'"{n}"' for n in LOCAL)
    write(WS / "Cargo.toml",
          f"[workspace]\nresolver = \"2\"\nmembers = [{members}]\n\n"
          "[profile.release]\nopt-level = \"s\"\npanic = \"abort\"\ndebug = false\n")


main()
