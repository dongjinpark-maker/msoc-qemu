#!/usr/bin/env python3
"""Write the cargo workspace that builds the Android 17 KeyMint and Secretkeeper HALs for Trusty.

Usage: gen_workspace.py ROOT OUT
  ROOT  the repository (sources in ROOT/src/a17, this directory in ROOT/android/keymint-hal)
  OUT   the build directory (scripts/keymint_hal_build.sh: build/keymint-hal)

Android builds these crates with Soong, which calls rustc with the features and cfgs of each
module's Android.bp. Here every crate gets a small Cargo.toml in OUT/ws/<crate> whose target
points at the source in src/a17, with the same features as the Android.bp of the vendor
variant. Third-party crates come from Android's own crate collection (android-crates-io),
offered to cargo as a vendored directory source (OUT/vendor). Generated sources (AIDL,
bindgen) are made by the build script before cargo runs and are in OUT/gen.
"""
import json
import pathlib
import shutil
import sys

ROOT = pathlib.Path(sys.argv[1]).resolve()
OUT = pathlib.Path(sys.argv[2]).resolve()
A17 = ROOT / "src/a17"
HERE = ROOT / "android/keymint-hal"
GEN = OUT / "gen"
WS = OUT / "ws"
VENDOR = OUT / "vendor"
CRATES = A17 / "external/rust/android-crates-io/crates"
BINDER = A17 / "frameworks/native/libs/binder/rust"
KM = A17 / "system/keymint"
HAL = A17 / "system/core/trusty/keymint"
# Secretkeeper and AuthGraph: not in src/a17; the Trusty tree has them at the same release
TT = ROOT / "src/trusty"
AG = TT / "system/authgraph"
SK = TT / "system/secretkeeper"

# third-party crates: dependency line as cargo wants it (features as Android.bp enables them)
DEP = {
    "android_logger": '{ version = "*", default-features = false, features = ["regex"] }',
    "async-trait": '"*"',
    "ciborium": '{ version = "*", default-features = false, features = ["std"] }',
    "ciborium-io": '{ version = "*", features = ["std"] }',
    "clap": '{ version = "*", default-features = false, features = ["derive", "error-context", "help", "std", "string", "usage"] }',
    "coset": '{ version = "*", features = ["std"] }',
    "downcast-rs": '{ version = "*", features = ["std", "sync"] }',
    "enumn": '"*"',
    "hex": '{ version = "*", features = ["std"] }',
    "libc": '{ version = "*", features = ["extra_traits", "std"] }',
    "log": '{ version = "*", features = ["std"] }',
    "nix": '{ version = "*", features = ["event", "fs", "ioctl", "mman", "poll", "process", "signal", "socket", "term", "time", "uio", "user"] }',
    "proc-macro2": '"*"',
    "quote": '"*"',
    "regex": '"*"',
    "static_assertions": '"*"',
    "syn": '{ version = "*", features = ["derive", "parsing", "full", "extra-traits"] }',
    "thiserror": '"*"',
    "zerocopy": '{ version = "*", features = ["alloc", "derive", "std"] }',
    "zeroize": '{ version = "*", default-features = false, features = ["alloc", "zeroize_derive"] }',
}

# local crates: directory name -> (package/crate name, kind, source root, edition,
#                                   features enabled, dependencies (local or DEP keys), build.rs)
LOCAL = {
    "binder_ndk_sys": ("lib", BINDER / "sys/lib.rs", ["std"], ["libc"], True),
    "binder_ndk_compat_bindgen": ("lib", GEN / "binder_ndk_compat_bindgen.rs", [], ["binder_ndk_sys"], False),
    "binder_rs_ndk_compat": ("lib", BINDER / "src/cpp/lib.rs", [], ["binder_ndk_compat_bindgen", "binder_ndk_sys"], True),
    "binder": ("lib", BINDER / "src/lib.rs", ["std", "kernel_ipc", "android_ndk_compat_symbols"],
               ["binder_ndk_sys", "binder_rs_ndk_compat", "downcast-rs", "libc", "log", "static_assertions", "zerocopy"], False),
    "android_hardware_security_secureclock": ("lib", GEN / "aidl/secureclock/lib.rs", ["std"], ["async-trait", "binder", "zerocopy"], False),
    "android_hardware_security_sharedsecret": ("lib", GEN / "aidl/sharedsecret/lib.rs", ["std"], ["async-trait", "binder", "zerocopy"], False),
    "android_hardware_security_rkp": ("lib", GEN / "aidl/rkp/lib.rs", ["std"], ["async-trait", "binder", "zerocopy"], False),
    "android_hardware_security_keymint": ("lib", GEN / "aidl/keymint/lib.rs", ["std"],
                                          ["async-trait", "binder", "zerocopy", "android_hardware_security_secureclock"], False),
    "kmr_derive": ("proc-macro", KM / "derive/src/lib.rs", [], ["proc-macro2", "quote", "syn"], False),
    "kmr_wire": ("lib", KM / "wire/src/lib.rs", [],
                 ["ciborium", "ciborium-io", "coset", "enumn", "kmr_derive", "log", "zeroize"], False),
    "kmr_hal_conversions": ("lib", KM / "hal/conversions/src/lib.rs", ["hal_v2", "hal_v3", "hal_v4", "hal_v5"],
                            ["android_hardware_security_keymint", "android_hardware_security_rkp",
                             "android_hardware_security_secureclock", "android_hardware_security_sharedsecret",
                             "binder", "kmr_wire", "log"], False),
    "rustutils": ("lib", HERE / "rustutils/src/lib.rs", [], [], False),
    "kmr_hal": ("lib", KM / "hal/src/lib.rs", ["hal_v2", "hal_v3", "hal_v4", "hal_v5"],
                ["android_hardware_security_keymint", "android_hardware_security_rkp",
                 "android_hardware_security_secureclock", "android_hardware_security_sharedsecret",
                 "binder", "ciborium", "ciborium-io", "hex", "kmr_derive", "kmr_hal_conversions", "kmr_wire",
                 "log", "regex", "rustutils", "thiserror"], False),
    "kmr_hal_nonsecure": ("lib", A17 / "hardware/interfaces/security/keymint/aidl/default/hal/lib.rs", [],
                          ["binder", "hex", "kmr_hal", "kmr_wire", "libc", "log"], False),
    "trusty": ("lib", A17 / "system/core/trusty/libtrusty-rs/src/lib.rs", [], ["libc", "log", "nix"], False),
    # android.hardware.security.keymint-service.trusty_tee: without "nonsecure" the HAL sends no
    # root of trust; the bootloader gives it to the TA (bootloader/app/exynos_main/boot/tee_session.c)
    "keymint_hal_trusty": ("bin", HAL / "src/keymint_hal_main.rs", [],
                           ["android_logger", "binder", "clap", "kmr_hal", "kmr_hal_nonsecure", "kmr_wire",
                            "log", "trusty"], False),
    # Secretkeeper HAL (system/core/trusty/secretkeeper): AIDL secretkeeper V2 over authgraph V1
    "android_hardware_security_authgraph": ("lib", GEN / "aidl/authgraph/lib.rs", ["std"],
                                            ["async-trait", "binder", "zerocopy"], False),
    "android_hardware_security_secretkeeper": ("lib", GEN / "aidl/secretkeeper/lib.rs", ["std"],
                                               ["async-trait", "binder", "zerocopy",
                                                "android_hardware_security_authgraph"], False),
    "authgraph_derive": ("proc-macro", AG / "derive/src/lib.rs", [], ["proc-macro2", "quote", "syn"], False),
    "authgraph_wire": ("lib", AG / "wire/src/lib.rs", [],
                       ["authgraph_derive", "ciborium", "ciborium-io", "enumn"], False),
    "authgraph_hal": ("lib", AG / "hal/src/lib.rs", [],
                      ["android_hardware_security_authgraph", "authgraph_wire", "binder", "ciborium",
                       "ciborium-io", "log"], False),
    "secretkeeper_comm": ("lib", SK / "comm/src/lib.rs", [], ["ciborium", "coset", "enumn", "zeroize"], False),
    "secretkeeper_hal": ("lib", SK / "hal/src/lib.rs", ["hal_v2"],
                         ["android_hardware_security_authgraph", "android_hardware_security_secretkeeper",
                          "authgraph_hal", "binder", "coset", "log", "secretkeeper_comm"], False),
    "secretkeeper_hal_trusty": ("bin", TT / "system/core/trusty/secretkeeper/src/hal_main.rs", [],
                                ["android_hardware_security_secretkeeper", "android_logger", "authgraph_hal",
                                 "authgraph_wire", "binder", "clap", "libc", "log", "secretkeeper_hal",
                                 "trusty"], False),
}


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def vendor():
    """Android's crates as a cargo directory source, plus the crates.io additions."""
    if VENDOR.exists():
        shutil.rmtree(VENDOR)
    VENDOR.mkdir(parents=True)
    dirs = sorted(p for p in CRATES.iterdir() if (p / "Cargo.toml").exists())
    dirs += sorted(p for p in (A17 / "crates.io").iterdir() if (p / "Cargo.toml").exists())
    for src in dirs:
        dst = VENDOR / src.name
        shutil.copytree(src, dst, symlinks=True,
                        ignore=shutil.ignore_patterns("Android.bp", "METADATA", "MODULE_LICENSE_*",
                                                      "cargo_embargo.json", "patches", ".git*"))
        # no checksums: the files are taken as they are in the Android tree
        (dst / ".cargo-checksum.json").write_text(json.dumps({"files": {}}))
        relax(dst / "Cargo.toml")


def relax(path):
    """Accept any version of a dependency. Android has one version of each crate and Soong links
    that one whatever a Cargo.toml asks for (android_logger 0.15 asks env_filter 0.1, Android has
    2.0 and builds it with that). The published Cargo.toml files use [dependencies.<name>]
    sections with a version line."""
    out, in_dep = [], False
    for line in path.read_text().splitlines():
        if line.startswith("["):
            in_dep = "dependencies." in line
        elif in_dep and line.startswith("version = "):
            line = 'version = "*"'
        out.append(line)
    path.write_text("\n".join(out) + "\n")


def manifest(name, kind, src, features, deps, build_rs):
    lines = ["[package]", f'name = "{name}"', 'version = "0.1.0"', 'edition = "2021"']
    if build_rs:
        lines.append('build = "build.rs"')
    lines.append("")
    if kind == "bin":
        lines += ["[[bin]]", f'name = "{name}"', f'path = "{src}"', ""]
    else:
        lines += ["[lib]", f'name = "{name}"', f'path = "{src}"']
        if kind == "proc-macro":
            lines.append("proc-macro = true")
        lines.append("")
    lines.append("[dependencies]")
    for d in deps:
        if d in LOCAL:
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
    if WS.exists():
        shutil.rmtree(WS)
    for name, (kind, src, features, deps, build_rs) in LOCAL.items():
        d = WS / name
        write(d / "Cargo.toml", manifest(name, kind, src, features, deps, build_rs))
        if build_rs:
            shutil.copy(HERE / f"build_rs/{name}.rs", d / "build.rs")
    members = ", ".join(f'"{n}"' for n in LOCAL)
    write(WS / "Cargo.toml",
          f"[workspace]\nresolver = \"2\"\nmembers = [{members}]\n\n"
          "[profile.release]\nopt-level = \"s\"\npanic = \"abort\"\ndebug = false\n")


main()
