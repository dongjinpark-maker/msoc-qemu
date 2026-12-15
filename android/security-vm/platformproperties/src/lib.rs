//! Stand-in for the part of Android's `libplatformproperties_rust` that AVF's
//! `hypervisor_props` uses: the module generated from
//! system/libsysprop/srcs/android/sysprop/HypervisorProperties.sysprop.
//!
//! Android generates this module with its sysprop compiler. The three properties are read-only
//! values the bootloader sets through bootconfig (ro.boot.hypervisor.*). The generated code reads
//! them with the property API and parses booleans as "1"/"true" and "0"/"false"; anything else
//! is no value. This module does the same through rustutils.

pub mod hypervisorproperties {
    use rustutils::android::system_properties::{read, PropertyWatcherError};

    /// Error of the accessors (the generated code has its own type; callers only propagate it).
    pub type SysPropError = PropertyWatcherError;

    fn parse_bool(value: Option<String>) -> Option<bool> {
        match value.as_deref() {
            Some("1" | "true") => Some(true),
            Some("0" | "false") => Some(false),
            _ => None,
        }
    }

    /// ro.boot.hypervisor.version
    pub fn hypervisor_version() -> Result<Option<String>, SysPropError> {
        read("ro.boot.hypervisor.version")
    }

    /// ro.boot.hypervisor.vm.supported
    pub fn hypervisor_vm_supported() -> Result<Option<bool>, SysPropError> {
        Ok(parse_bool(read("ro.boot.hypervisor.vm.supported")?))
    }

    /// ro.boot.hypervisor.protected_vm.supported
    pub fn hypervisor_protected_vm_supported() -> Result<Option<bool>, SysPropError> {
        Ok(parse_bool(read("ro.boot.hypervisor.protected_vm.supported")?))
    }
}
