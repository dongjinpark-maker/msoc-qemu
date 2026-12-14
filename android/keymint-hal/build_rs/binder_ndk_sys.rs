// build.rs of binder_ndk_sys (written by gen_workspace.py's caller, scripts/keymint_hal_build.sh).
// The bindings are generated before cargo runs (bindgen of the Trusty tree, the flags of
// libbinder_ndk_bindgen in frameworks/native/libs/binder/rust/Android.bp). The crate includes
// them from OUT_DIR, as with Android's own cargo build.
use std::{env, fs, path::PathBuf};

fn main() {
    let gen = PathBuf::from(env::var("KMHAL_GEN").expect("KMHAL_GEN"));
    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    fs::copy(gen.join("binder_ndk_bindings.rs"), out.join("bindings.rs")).unwrap();
    println!("cargo::rerun-if-env-changed=KMHAL_GEN");
    println!("cargo::rerun-if-changed={}", gen.join("binder_ndk_bindings.rs").display());
    // the device's libbinder_ndk.so: the NDK stub lacks the platform functions
    println!("cargo::rustc-link-search=native={}", env::var("KMHAL_DEVICE_LIBS").unwrap());
    println!("cargo::rustc-link-lib=dylib=binder_ndk");
}
