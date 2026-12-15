// build.rs of the openssl crate on BoringSSL: the cfgs of Android's libopenssl (its own build.rs
// probes an OpenSSL installation instead). "soong" is set by Soong for every Rust crate; the
// crate takes its BoringSSL bindings (bssl-sys) under it.
fn main() {
    println!("cargo::rustc-check-cfg=cfg(boringssl, soong)");
    println!("cargo::rustc-cfg=boringssl");
    println!("cargo::rustc-cfg=soong");
}
