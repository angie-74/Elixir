use std::ffi::c_void;

type Handler = unsafe extern "C" fn(*const c_void, *mut u64);

macro_rules! service {
    ($handler:ident, ($($index:literal : $arg:ty),*) -> $result:ty) => {
        unsafe extern "C" fn $handler(target: *const c_void, x: *mut u64) {
            let call: unsafe extern "sysv64" fn($($arg),*) -> $result = std::mem::transmute(target);
            let value = call($(*x.add($index) as $arg),*) as u64;
            *x = if size_of::<$result>() == 4 { value as u32 as u64 } else { value };
        }
    };
}

service!(compare, (0: *const u8, 1: *const u8) -> i32);
service!(compare_n, (0: *const u8, 1: *const u8, 2: usize) -> i32);
service!(copy, (0: *mut u8, 1: *const u8, 2: usize) -> *mut u8);
service!(fill, (0: *mut u8, 1: i32, 2: usize) -> *mut u8);
service!(find, (0: *const u8, 1: i32, 2: usize) -> *mut u8);
service!(find_char, (0: *const u8, 1: i32) -> *mut u8);
service!(length, (0: *const u8) -> usize);
service!(clock, (0: i32, 1: *mut c_void) -> i32);

#[no_mangle]
unsafe extern "C" fn arm_register_service(name: *const u8, size: usize) -> Option<Handler> {
    if size == 0 || name.is_null() {
        return None;
    }
    match std::slice::from_raw_parts(name, size) {
        b"strcmp" | b"strcasecmp" => Some(compare),
        b"strncmp" | b"memcmp" | b"strncasecmp" => Some(compare_n),
        b"memcpy" | b"memmove" => Some(copy),
        b"memset" => Some(fill),
        b"memchr" => Some(find),
        b"strchr" => Some(find_char),
        b"strlen" => Some(length),
        b"clock_gettime" => Some(clock),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    unsafe extern "sysv64" fn test_compare(a: *const u8, b: *const u8, n: usize) -> i32 {
        if n == 3 && *a == b'a' && *b == b'b' {
            -42
        } else {
            0
        }
    }

    #[test]
    fn register_abi_preserves_arguments_and_checks_names() {
        unsafe {
            let a = b"abc";
            let b = b"bcd";
            let mut regs = [a.as_ptr() as u64, b.as_ptr() as u64, 3, 99];
            let handler = arm_register_service(b"memcmp".as_ptr(), 6).unwrap();
            handler(test_compare as *const c_void, regs.as_mut_ptr());
            assert_eq!(regs[0] as i32, -42);
            assert_eq!(regs[1..], [b.as_ptr() as u64, 3, 99]);
            assert!(arm_register_service(b"memcmpX".as_ptr(), 7).is_none());
            assert!(arm_register_service(b"printf".as_ptr(), 6).is_none());
        }
    }
}
