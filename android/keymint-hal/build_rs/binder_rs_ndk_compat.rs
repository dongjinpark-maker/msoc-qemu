// build.rs of binder_rs_ndk_compat: link the compat shims (src/cpp/binder_rust.cpp, compiled by
// scripts/keymint_hal_build.sh into libbinder_rs_compat.a) and the C++ runtime they need.
use std::env;

fn main() {
    println!("cargo::rerun-if-env-changed=KMHAL_GEN");
    println!("cargo::rustc-link-search=native={}", env::var("KMHAL_GEN").unwrap());
    println!("cargo::rustc-link-lib=static=binder_rs_compat");
    println!("cargo::rustc-link-search=native={}", env::var("KMHAL_NDK_LIB").unwrap());
    println!("cargo::rustc-link-lib=static=c++_static");
    println!("cargo::rustc-link-lib=static=c++abi");
}
