// A test built with rdroidtest.defaults (platform_testing/libraries/rdroidtest/Android.bp): no
// libtest harness, the test's own main (rdroidtest::test_main!, under cfg(test)), and the linker
// flag linkme needs (https://github.com/dtolnay/linkme/issues/49).
fn main() {
    println!("cargo:rustc-cfg=test");
    println!("cargo:rustc-link-arg=-Wl,-z,nostart-stop-gc");
}
