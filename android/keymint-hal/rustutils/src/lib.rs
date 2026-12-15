//! The part of Android's `rustutils` that `kmr_hal`, AVF's `hypervisor_props` and the security
//! VM's KeyMint HAL use: `android::system_properties::read`, `read_bool` and `write`.
//! It calls bionic's property API directly (the same calls as the original, without bindgen).

pub mod android {
    pub mod system_properties {
        use std::ffi::{c_char, c_void, CStr, CString};

        #[repr(C)]
        struct PropInfo {
            _private: [u8; 0],
        }

        extern "C" {
            fn __system_property_set(name: *const c_char, value: *const c_char) -> i32;
            fn __system_property_find(name: *const c_char) -> *const PropInfo;
            fn __system_property_read_callback(
                pi: *const PropInfo,
                callback: unsafe extern "C" fn(
                    cookie: *mut c_void,
                    name: *const c_char,
                    value: *const c_char,
                    serial: u32,
                ),
                cookie: *mut c_void,
            );
        }

        /// Errors of [`read`].
        #[derive(Debug)]
        pub enum PropertyWatcherError {
            /// The name has a NUL byte.
            InvalidName,
            /// The value is not UTF-8.
            InvalidValue,
            /// init refused the value (`__system_property_set` failed).
            SetPropertyFailed,
        }

        unsafe extern "C" fn copy_value(
            cookie: *mut c_void,
            _name: *const c_char,
            value: *const c_char,
            _serial: u32,
        ) {
            // SAFETY: cookie is the Option<Vec<u8>> passed by read(); value is a NUL-terminated
            // string that bionic keeps valid for the duration of the callback.
            unsafe {
                let out = &mut *(cookie as *mut Option<Vec<u8>>);
                *out = Some(CStr::from_ptr(value).to_bytes().to_vec());
            }
        }

        /// Value of the property `name`, or `None` if it is not set.
        pub fn read(name: &str) -> Result<Option<String>, PropertyWatcherError> {
            let cname = CString::new(name).map_err(|_| PropertyWatcherError::InvalidName)?;
            // SAFETY: cname is a valid C string.
            let pi = unsafe { __system_property_find(cname.as_ptr()) };
            if pi.is_null() {
                return Ok(None);
            }
            let mut value: Option<Vec<u8>> = None;
            // SAFETY: pi comes from __system_property_find; copy_value only writes to `value`.
            unsafe {
                __system_property_read_callback(
                    pi,
                    copy_value,
                    &mut value as *mut Option<Vec<u8>> as *mut c_void,
                )
            };
            match value {
                Some(v) => String::from_utf8(v).map(Some).map_err(|_| PropertyWatcherError::InvalidValue),
                None => Ok(None),
            }
        }

        /// The property `name` as a boolean, the way Android's rustutils reads it: "1", "y",
        /// "yes", "on", "true" are true; "0", "n", "no", "off", "false" are false; anything
        /// else, or no value, gives `default_value`.
        pub fn read_bool(name: &str, default_value: bool) -> Result<bool, PropertyWatcherError> {
            Ok(match read(name)?.as_deref() {
                Some("1" | "y" | "yes" | "on" | "true") => true,
                Some("0" | "n" | "no" | "off" | "false") => false,
                _ => default_value,
            })
        }

        /// Set the property `name` to `value` (through init, as Android's rustutils does).
        pub fn write(name: &str, value: &str) -> Result<(), PropertyWatcherError> {
            let cname = CString::new(name).map_err(|_| PropertyWatcherError::InvalidName)?;
            let cvalue = CString::new(value).map_err(|_| PropertyWatcherError::InvalidValue)?;
            // SAFETY: both are valid C strings.
            match unsafe { __system_property_set(cname.as_ptr(), cvalue.as_ptr()) } {
                0 => Ok(()),
                _ => Err(PropertyWatcherError::SetPropertyFailed),
            }
        }

        impl std::fmt::Display for PropertyWatcherError {
            fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
                match self {
                    PropertyWatcherError::InvalidName => write!(f, "property name has a NUL byte"),
                    PropertyWatcherError::InvalidValue => write!(f, "property value is not UTF-8"),
                    PropertyWatcherError::SetPropertyFailed => write!(f, "init refused the property"),
                }
            }
        }

        impl std::error::Error for PropertyWatcherError {}
    }
}
