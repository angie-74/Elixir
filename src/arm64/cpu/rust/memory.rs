use crate::{Cpu, Op};
use std::sync::atomic::{fence, Ordering};

unsafe extern "C" {
    pub(super) fn arm_fetch_1(addr: u64) -> u64;
    pub(super) fn arm_fetch_2(addr: u64) -> u64;
    pub(super) fn arm_fetch_4(addr: u64) -> u64;
    pub(super) fn arm_read_1(addr: u64, out: *mut u8) -> bool;
    pub(super) fn arm_write_1(addr: u64, data: *const u8) -> bool;
    pub(super) fn arm_read_2(addr: u64, out: *mut u8) -> bool;
    pub(super) fn arm_write_2(addr: u64, data: *const u8) -> bool;
    pub(super) fn arm_read_4(addr: u64, out: *mut u8) -> bool;
    pub(super) fn arm_write_4(addr: u64, data: *const u8) -> bool;
    pub(super) fn arm_read_8(addr: u64, out: *mut u8) -> bool;
    pub(super) fn arm_write_8(addr: u64, data: *const u8) -> bool;
    pub(super) fn arm_read_16(addr: u64, out: *mut u8) -> bool;
    pub(super) fn arm_write_16(addr: u64, data: *const u8) -> bool;
    fn arm_cas(addr: u64, expected: *const u128, data: *const u128, bytes: u32) -> i32;
}

#[inline(always)]
unsafe fn load_bytes(addr: u64, out: *mut u8, bytes: u32) -> bool {
    match bytes {
        1 => arm_read_1(addr, out),
        2 => arm_read_2(addr, out),
        4 => arm_read_4(addr, out),
        8 => arm_read_8(addr, out),
        16 => arm_read_16(addr, out),
        _ => false,
    }
}

#[inline(always)]
unsafe fn store_bytes(addr: u64, data: *const u8, bytes: u32) -> bool {
    match bytes {
        1 => arm_write_1(addr, data),
        2 => arm_write_2(addr, data),
        4 => arm_write_4(addr, data),
        8 => arm_write_8(addr, data),
        16 => arm_write_16(addr, data),
        _ => false,
    }
}

#[inline]
fn read(c: &mut Cpu, addr: u64, size: u32) -> Option<u128> {
    let mut out = 0u128;
    if unsafe { load_bytes(addr, (&mut out as *mut u128).cast(), size) } {
        Some(out)
    } else {
        c.fault(addr);
        None
    }
}

#[inline]
fn invalidate(c: &mut Cpu, addr: u64, size: u32) {
    if let crate::Reservation::Held((base, bytes, _)) = c.exclusive {
        if addr.wrapping_sub(base) < bytes as u64 || base.wrapping_sub(addr) < size as u64 {
            c.exclusive = crate::Reservation::Empty;
        }
    }
}

#[inline]
fn write(c: &mut Cpu, addr: u64, size: u32, value: u128) -> bool {
    if unsafe { store_bytes(addr, (&value as *const u128).cast(), size) } {
        invalidate(c, addr, size);
        true
    } else {
        c.fault(addr);
        false
    }
}

#[inline]
fn cas(c: &mut Cpu, addr: u64, bytes: u32, old: u128, new: u128) -> Option<bool> {
    match unsafe { arm_cas(addr, &old, &new, bytes) } {
        1 => {
            invalidate(c, addr, bytes);
            Some(true)
        }
        0 => Some(false),
        _ => {
            c.fault(addr);
            None
        }
    }
}

#[inline]
fn mask(bytes: u32) -> u128 {
    u128::MAX >> (128 - bytes * 8)
}

#[inline]
fn signed(value: u64, bits: u32) -> u64 {
    (((value << (64 - bits)) as i64) >> (64 - bits)) as u64
}

#[inline]
fn scaled(i: u32, shift: u32, bits: u32, scale: u32) -> u64 {
    signed((i >> shift) as u64, bits) << scale
}

#[inline]
fn target(c: &Cpu, t: u32, vector: bool) -> u128 {
    if vector {
        c.r.v[t as usize]
    } else {
        c.x(t) as u128
    }
}

#[inline]
fn assign(c: &mut Cpu, t: u32, vector: bool, value: u128, bytes: u32, op: u32) {
    if vector {
        c.r.v[t as usize] = value & mask(bytes);
    } else {
        let v = value as u64;
        c.set(
            t,
            match op {
                2 => signed(v, bytes * 8),
                3 => signed(v, bytes * 8) as u32 as u64,
                _ => v & mask(bytes) as u64,
            },
        );
    }
}

extern "C" fn literal(c: &mut Cpu, i: u32) {
    let op = i >> 30;
    let vector = i & (1 << 26) != 0;
    if op == 3 {
        if vector {
            c.fail(i);
        }
        return;
    }
    let addr = c.r.pc.wrapping_add(scaled(i, 5, 19, 2));
    let bytes = if !vector && op == 2 { 4 } else { 4 << op };
    if let Some(value) = read(c, addr, bytes) {
        assign(c, i & 31, vector, value, bytes, op);
    }
}

extern "C" fn pair<const SCALE: u32, const VECTOR: bool, const LOAD: bool, const SIGNED: bool>(
    c: &mut Cpu,
    i: u32,
) {
    let mode = i >> 23 & 3;
    let t = i & 31;
    let n = i >> 5 & 31;
    let t2 = i >> 10 & 31;
    let bytes = 1 << SCALE;
    let base = c.xsp(n);
    let next = base.wrapping_add(scaled(i, 15, 7, SCALE));
    let addr = if mode == 1 { base } else { next };
    let second = addr.wrapping_add(bytes as u64);
    let grouped = bytes <= 8 && addr & (2 * bytes - 1) as u64 == 0;
    if !VECTOR && SCALE == 3 && grouped && t < 30 && t2 == t + 1 {
        let src = c.r.x.as_mut_ptr().wrapping_add(t as usize).cast::<u8>();
        let ok = if LOAD {
            unsafe { arm_read_16(addr, src) }
        } else {
            unsafe { arm_write_16(addr, src) }
        };
        if !ok {
            c.fault(addr);
            return;
        }
        if !LOAD {
            invalidate(c, addr, 16);
        }
    } else if LOAD {
        let (first, last) = if grouped {
            let Some(chunk) = read(c, addr, bytes * 2) else {
                return;
            };
            (chunk & mask(bytes), chunk >> (bytes * 8))
        } else {
            let Some(first) = read(c, addr, bytes) else {
                return;
            };
            let Some(last) = read(c, second, bytes) else {
                return;
            };
            (first, last)
        };
        let op = if SIGNED { 2 } else { 1 };
        assign(c, t, VECTOR, first, bytes, op);
        assign(c, t2, VECTOR, last, bytes, op);
    } else {
        let first = target(c, t, VECTOR);
        let last = target(c, t2, VECTOR);
        if grouped {
            let chunk = (first & mask(bytes)) | (last << (bytes * 8));
            if !write(c, addr, bytes * 2, chunk) {
                return;
            }
        } else if !write(c, addr, bytes, first) || !write(c, second, bytes, last) {
            return;
        }
    }
    if mode & 1 != 0 {
        c.set_sp(n, next);
    }
}

fn select_pair<const SCALE: u32, const VECTOR: bool>(load: bool) -> Op {
    if load {
        pair::<SCALE, VECTOR, true, false>
    } else {
        pair::<SCALE, VECTOR, false, false>
    }
}

fn pair_op(i: u32) -> Option<Op> {
    let load = i & (1 << 22) != 0;
    match (i & (1 << 26) != 0, i >> 30) {
        (false, 0) => Some(select_pair::<2, false>(load)),
        (false, 1) if load && i >> 23 & 3 != 0 => Some(pair::<2, false, true, true>),
        (false, 2) => Some(select_pair::<3, false>(load)),
        (true, 0) => Some(select_pair::<2, true>(load)),
        (true, 1) => Some(select_pair::<3, true>(load)),
        (true, 2) => Some(select_pair::<4, true>(load)),
        _ => None,
    }
}

extern "C" fn immediate<
    const BYTES: u32,
    const VECTOR: bool,
    const SCALED: bool,
    const LOAD: bool,
>(
    c: &mut Cpu,
    i: u32,
) {
    let base_register = i >> 5 & 31;
    let base = c.xsp(base_register);
    let t = i & 31;
    let mode = i >> 10 & 3;
    let offset = if SCALED {
        ((i >> 10 & 4095) * BYTES) as u64
    } else {
        scaled(i, 12, 9, 0)
    };
    let next = base.wrapping_add(offset);
    let addr = if !SCALED && mode == 1 { base } else { next };
    let mut discard = 0u64;
    let dst = if VECTOR {
        std::ptr::addr_of_mut!(c.r.v[t as usize]).cast::<u8>()
    } else if t != 31 {
        std::ptr::addr_of_mut!(c.r.x[t as usize]).cast::<u8>()
    } else {
        std::ptr::addr_of_mut!(discard).cast::<u8>()
    };
    if !VECTOR && BYTES < 8 && LOAD {
        let value = unsafe {
            match BYTES {
                1 => arm_fetch_1(addr),
                2 => arm_fetch_2(addr),
                4 => arm_fetch_4(addr),
                _ => unreachable!(),
            }
        };
        if value == u64::MAX {
            c.fault(addr);
            return;
        }
        c.set(t, value);
    } else if LOAD {
        if !unsafe { load_bytes(addr, dst, BYTES) } {
            c.fault(addr);
            return;
        }
        if VECTOR && BYTES < 16 {
            c.r.v[t as usize] &= mask(BYTES);
        }
    } else {
        if !unsafe { store_bytes(addr, dst, BYTES) } {
            c.fault(addr);
            return;
        }
        invalidate(c, addr, BYTES);
    }

    if !SCALED && mode & 1 != 0 {
        c.set_sp(base_register, next);
    }
}

fn select_immediate<const BYTES: u32, const VECTOR: bool>(i: u32) -> Op {
    match (i & (1 << 24) != 0, i & (1 << 22) != 0) {
        (false, false) => immediate::<BYTES, VECTOR, false, false>,
        (false, true) => immediate::<BYTES, VECTOR, false, true>,
        (true, false) => immediate::<BYTES, VECTOR, true, false>,
        (true, true) => immediate::<BYTES, VECTOR, true, true>,
    }
}

fn immediate_op(i: u32) -> Option<Op> {
    let vector = i & (1 << 26) != 0;
    let extended = i & (1 << 23) != 0;
    if vector && i & (1 << 24) == 0 && i >> 10 & 3 == 2 {
        return None;
    }
    match (vector, extended, i >> 30) {
        (false, false, 0) => Some(select_immediate::<1, false>(i)),
        (false, false, 1) => Some(select_immediate::<2, false>(i)),
        (false, false, 2) => Some(select_immediate::<4, false>(i)),
        (false, false, 3) => Some(select_immediate::<8, false>(i)),
        (true, false, 0) => Some(select_immediate::<1, true>(i)),
        (true, false, 1) => Some(select_immediate::<2, true>(i)),
        (true, false, 2) => Some(select_immediate::<4, true>(i)),
        (true, false, 3) => Some(select_immediate::<8, true>(i)),
        (true, true, 0) => Some(select_immediate::<16, true>(i)),
        (_, _, _) => Some(single),
    }
}

extern "C" fn single(c: &mut Cpu, i: u32) {
    let size = i >> 30;
    let op = i >> 22 & 3;
    let vector = i & (1 << 26) != 0;
    let rcpc = i & (1 << 29) == 0;
    let unsigned = !rcpc && i & (1 << 24) != 0;
    let register = !unsigned && i & (1 << 21) != 0;
    let mode = i >> 10 & 3;
    if !vector && size == 3 && op == 2 && !rcpc && (unsigned || register || mode == 0) {
        return;
    }
    if (!vector && (size == 3 && op >= 2 || size == 2 && op == 3))
        || (vector && (op >= 2 && size != 0 || !unsigned && !register && mode == 2))
    {
        c.fail(i);
        return;
    }
    let t = i & 31;
    let n = i >> 5 & 31;
    let scale = if vector && op >= 2 { 4 } else { size };
    let bytes = 1 << scale;
    let base = c.xsp(n);
    let offset = if unsigned {
        ((i >> 10 & 4095) as u64) << scale
    } else if register {
        let reg = c.x(i >> 16 & 31);
        let value = match i >> 13 & 7 {
            2 => reg as u32 as u64,
            3 | 7 => reg,
            6 => signed(reg, 32),
            _ => {
                c.fail(i);
                return;
            }
        };
        value << if i & (1 << 12) == 0 { 0 } else { scale }
    } else {
        scaled(i, 12, 9, 0)
    };
    let next = base.wrapping_add(offset);
    let update = !unsigned && !register && mode & 1 != 0;
    let addr = if update && mode == 1 { base } else { next };
    let load = if vector { op & 1 != 0 } else { op != 0 };
    if load {
        let Some(value) = read(c, addr, bytes) else {
            return;
        };
        if rcpc {
            fence(Ordering::Acquire);
        }
        assign(c, t, vector, value, bytes, op);
    } else {
        if rcpc {
            fence(Ordering::Release);
        }
        let value = target(c, t, vector);
        if !write(c, addr, bytes, value) {
            return;
        }
    }
    if update {
        c.set_sp(n, next);
    }
}

extern "C" fn structures(c: &mut Cpu, i: u32) {
    let t = i & 31;
    let n = i >> 5 & 31;
    let q = i >> 30 & 1;
    let size = i >> 10 & 3;
    let op = i >> 12 & 15;
    let m = i >> 16 & 31;
    let post = i & (1 << 23) != 0;
    let load = i & (1 << 22) != 0;
    if !post && m != 0 {
        c.fail(i);
        return;
    }
    let base = c.xsp(n);
    let vector_size = 8 << q;
    let mut count = 0;
    let mut values = [0u128; 4];
    if i & (1 << 24) == 0 {
        let (registers, stride) = match op {
            0 => (4, 4),
            2 => (4, 1),
            4 => (3, 3),
            6 => (3, 1),
            7 => (1, 1),
            8 => (2, 2),
            10 => (2, 1),
            _ => {
                c.fail(i);
                return;
            }
        };
        if size == 3 && q == 0 && stride != 1 {
            c.fail(i);
            return;
        }
        let bits = 8 << size;
        let elems = vector_size >> size;
        let field = mask(1 << size);
        for j in 0..registers {
            let addr = base.wrapping_add(count as u64);
            let mut chunk = if load {
                let Some(v) = read(c, addr, vector_size) else {
                    return;
                };
                v
            } else {
                0
            };
            if stride == 1 {
                if load {
                    values[j as usize] = chunk;
                } else {
                    chunk = c.r.v[((t + j) & 31) as usize];
                }
            } else {
                for k in 0..elems {
                    let index = j * elems + k;
                    let reg = index % stride;
                    let lane = index / stride;
                    if load {
                        values[reg as usize] |= ((chunk >> (k * bits)) & field) << (lane * bits);
                    } else {
                        let v = c.r.v[((t + reg) & 31) as usize];
                        chunk |= ((v >> (lane * bits)) & field) << (k * bits);
                    }
                }
            }
            if !load && !write(c, addr, vector_size, chunk) {
                return;
            }
            count += vector_size;
        }
        if load {
            for j in 0..registers {
                c.r.v[((t + j) & 31) as usize] = values[j as usize] & mask(vector_size);
            }
        }
    } else {
        let registers = (op >> 1 & 1) * 2 + (i >> 21 & 1) + 1;
        let s = op & 1;
        let replicate = op >> 2 == 3;
        let scale = match op >> 2 {
            0 => 0,
            1 if size & 1 == 0 => 1,
            2 if size == 0 => 2,
            2 if size == 1 && s == 0 => 3,
            3 if load && s == 0 => size,
            _ => {
                c.fail(i);
                return;
            }
        };
        let bytes = 1 << scale;
        let shift = ((q * 8 + s * 4 + size) >> scale) * (bytes * 8);
        let field = mask(bytes);
        for j in 0..registers {
            let addr = base.wrapping_add(count as u64);
            let old = c.r.v[((t + j) & 31) as usize];
            if load {
                let Some(v) = read(c, addr, bytes) else {
                    return;
                };
                values[j as usize] = if replicate {
                    (v & field) * (mask(vector_size) / field)
                } else {
                    (old & !(field << shift)) | ((v & field) << shift)
                };
            } else if !write(c, addr, bytes, old >> shift) {
                return;
            }
            count += bytes;
        }
        if load {
            for j in 0..registers {
                c.r.v[((t + j) & 31) as usize] = values[j as usize];
            }
        }
    }
    if post {
        let delta = if m == 31 { count as u64 } else { c.x(m) };
        c.set_sp(n, base.wrapping_add(delta));
    }
}

#[inline]
fn register_pair(c: &Cpu, lo: u32, hi: u32, bytes: u32) -> u128 {
    (c.x(lo) as u128 & mask(bytes)) | ((c.x(hi) as u128 & mask(bytes)) << (bytes * 8))
}

#[inline]
fn set_pair(c: &mut Cpu, lo: u32, hi: u32, bytes: u32, value: u128) {
    c.set(lo, (value & mask(bytes)) as u64);
    c.set(hi, (value >> (bytes * 8)) as u64);
}

extern "C" fn exclusive(c: &mut Cpu, i: u32) {
    let size = i >> 30;
    let t = i & 31;
    let addr = c.xsp(i >> 5 & 31);
    let t2 = i >> 10 & 31;
    let s = i >> 16 & 31;
    let ordered = i & (1 << 23) != 0;
    let pair = i & (1 << 21) != 0;
    let load = i & (1 << 22) != 0;
    let barrier = i & (1 << 15) != 0;
    let compare = pair && (ordered || size < 2);
    let two = pair && !ordered;
    let width = if compare && two { 4 << size } else { 1 << size };
    let bytes = if two { width * 2 } else { width };
    if (!two || compare) && t2 != 31
        || (!compare && (ordered || load) && s != 31)
        || (compare && two && (t | s) & 1 != 0)
    {
        c.fail(i);
        return;
    }
    if addr % bytes as u64 != 0 {
        c.fault(addr);
        return;
    }
    if compare {
        let expected = if two {
            register_pair(c, s, s + 1, width)
        } else {
            c.x(s) as u128 & mask(width)
        };
        let data = if two {
            register_pair(c, t, t + 1, width)
        } else {
            c.x(t) as u128
        };
        if barrier {
            fence(Ordering::Release);
        }
        let old = loop {
            let Some(value) = read(c, addr, bytes) else {
                return;
            };
            if value != expected && bytes < 16 {
                break value;
            }
            let next = if value == expected { data } else { value };
            match cas(c, addr, bytes, value, next) {
                None => return,
                Some(true) => break value,
                Some(false) => std::hint::spin_loop(),
            }
        };
        if load {
            fence(Ordering::Acquire);
        }
        if two {
            set_pair(c, s, s + 1, width, old);
        } else {
            c.set(s, old as u64);
        }
        return;
    }
    if load {
        let Some(value) = read(c, addr, bytes) else {
            return;
        };
        if barrier || ordered {
            fence(Ordering::Acquire);
        }
        if !ordered {
            c.exclusive = crate::Reservation::Held((addr, bytes, value));
        }
        if two {
            set_pair(c, t, t2, width, value);
        } else {
            c.set(t, value as u64);
        }
    } else {
        let data = if two {
            register_pair(c, t, t2, width)
        } else {
            c.x(t) as u128
        };
        if barrier || ordered {
            fence(Ordering::Release);
        }
        if ordered {
            write(c, addr, bytes, data);
        } else {
            let success = match std::mem::take(&mut c.exclusive) {
                crate::Reservation::Held((base, length, old))
                    if addr == base && length == bytes =>
                {
                    let Some(result) = cas(c, addr, bytes, old, data) else {
                        return;
                    };
                    result
                }
                _ => false,
            };
            c.set(s, (!success) as u64);
        }
    }
}

extern "C" fn atomic(c: &mut Cpu, i: u32) {
    let bytes = 1 << (i >> 30);
    let t = i & 31;
    let addr = c.xsp(i >> 5 & 31);
    let op = i >> 12 & 15;
    let s = i >> 16 & 31;
    let acquire = i & (1 << 23) != 0;
    let release = i & (1 << 22) != 0;
    if addr % bytes as u64 != 0 {
        c.fault(addr);
        return;
    }
    if op == 12 && acquire && !release && s == 31 {
        let Some(value) = read(c, addr, bytes) else {
            return;
        };
        fence(Ordering::Acquire);
        c.set(t, value as u64);
        return;
    }
    if op > 8 {
        c.fail(i);
        return;
    }
    let operand = c.x(s) & mask(bytes) as u64;
    if release {
        fence(Ordering::Release);
    }
    loop {
        let Some(old) = read(c, addr, bytes) else {
            return;
        };
        let v = old as u64;
        let sx = |x| signed(x, bytes * 8) as i64;
        let next = match op {
            0 => v.wrapping_add(operand),
            1 => v & !operand,
            2 => v ^ operand,
            3 => v | operand,
            4 => sx(v).max(sx(operand)) as u64,
            5 => sx(v).min(sx(operand)) as u64,
            6 => v.max(operand),
            7 => v.min(operand),
            _ => operand,
        };
        match cas(c, addr, bytes, old, next as u128) {
            None => return,
            Some(true) => {
                if acquire {
                    fence(Ordering::Acquire);
                }
                c.set(t, v);
                return;
            }
            Some(false) => std::hint::spin_loop(),
        }
    }
}

pub fn decode(i: u32) -> Option<Op> {
    match i & 0x3a00_0000 {
        0x1800_0000 if i & (1 << 24) == 0 => Some(literal),
        0x1800_0000 if i & 0x3f20_0c00 == 0x1900_0000 => Some(single),
        0x2800_0000 => pair_op(i),
        0x3800_0000 if i & 0x3f20_0c00 == 0x3820_0000 => Some(atomic),
        0x3800_0000 if i & (1 << 24) != 0 || i & (1 << 21) == 0 => immediate_op(i),
        0x3800_0000 if i >> 10 & 3 == 2 => Some(single),
        0x0800_0000 if i & 0x3f00_0000 == 0x0800_0000 => Some(exclusive),
        0x0800_0000
            if i & 0xbe00_0000 == 0x0c00_0000 && (i & (1 << 24) != 0 || i & (1 << 21) == 0) =>
        {
            Some(structures)
        }
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn run(c: &mut Cpu, i: u32) {
        decode(i).expect("memory instruction")(c, i);
        assert_eq!(c.stop, 0, "instruction {i:08x}");
    }

    #[test]
    fn paired_registers_cover_grouped_and_unaligned_stack_access() {
        let mut memory = [u128::MAX; 4];
        let ptr = memory.as_mut_ptr() as u64;
        for offset in [0u64, 3] {
            let mut c = Cpu::default();
            c.r.sp = ptr + offset;
            c.r.x[0] = 0x1111222233334444;
            c.r.x[1] = 0x5555666677778888;
            c.exclusive = crate::Reservation::Held((c.r.sp + 8, 8, 0));
            run(&mut c, 0xa900_07e0);
            assert!(c.exclusive == crate::Reservation::Empty);
            c.r.x[0] = 0;
            c.r.x[1] = 0;
            run(&mut c, 0xa940_07e0);
            assert_eq!(c.r.x[0], 0x1111222233334444);
            assert_eq!(c.r.x[1], 0x5555666677778888);
            c.r.v[0] = u128::MAX;
            c.r.v[1] = 0x7fff_ffff;
            run(&mut c, 0x6d00_07e0);
            c.r.v[0] = 0;
            c.r.v[1] = 0;
            run(&mut c, 0x6d40_07e0);
            assert_eq!(c.r.v[0], u64::MAX as u128);
            assert_eq!(c.r.v[1], 0x7fff_ffff);
        }
    }

    #[test]
    fn indexed_access_preserves_data_and_updates_base_once() {
        let mut data = [0u128; 3];
        let base = data.as_mut_ptr() as u64;
        let mut c = Cpu::default();
        c.r.x[1] = base;
        c.r.v[2] = 0x88887777666655554444333322221111;
        run(&mut c, 0x3d80_0422);
        assert_eq!(data[1], c.r.v[2]);
        c.r.x[1] = base + 16;
        run(&mut c, 0x3cc1_0420);
        assert_eq!(c.r.x[1], base + 32);
        assert_eq!(c.r.v[0], c.r.v[2]);
        run(&mut c, 0xf85f_8c20);
        assert_eq!(c.r.x[1], base + 24);
        assert_eq!(c.r.x[0], 0x8888777766665555);
    }

    #[test]
    fn scaled_immediates_preserve_neighboring_bytes_and_zero_extend() {
        let mut words = [u64::MAX; 3];
        let mut c = Cpu::default();
        c.r.sp = words.as_mut_ptr() as u64;
        for (size, offset) in [(0, 8), (1, 4), (2, 2), (3, 1)] {
            words[1] = u64::MAX;
            let store = 0x3900_0000 | (size << 30) | (offset << 10) | (31 << 5);
            let load = store | (1 << 22);
            c.r.x[0] = 0xa1b2_c3d4_e5f6_8798;
            run(&mut c, store);
            let bits = mask(1 << size) as u64;
            assert_eq!(words[1], c.r.x[0] | !bits);
            run(&mut c, load | 2);
            assert_eq!(c.r.x[2], c.r.x[0] & bits);
            run(&mut c, store | 31);
            assert_eq!(words, [u64::MAX, !bits, u64::MAX]);
            run(&mut c, load | 31);
            assert_eq!(c.r.sp, words.as_ptr() as u64);
        }
    }

    #[test]
    fn unsigned_loads_allow_all_bits_set_and_write_back_once() {
        let data = [u64::MAX; 2];
        for (size, expected) in [(0, 0xff), (1, 0xffff), (2, 0xffff_ffff)] {
            let mut c = Cpu::default();
            let base = data.as_ptr() as u64;
            c.r.x[1] = base;
            c.r.x[0] = u64::MAX;
            run(&mut c, 0x3840_4420 | size << 30);
            assert_eq!(c.r.x[0], expected);
            assert_eq!(c.r.x[1], base + 4);
        }
    }

    #[test]
    fn signed_scaled_and_literal_loads() {
        let mut words = [0x8123_4567u32, 0x8001_ffff, 0xdead_beef, 0x8032_1122];
        let base = words.as_mut_ptr() as u64;
        let mut c = Cpu::default();
        c.r.x[1] = base + 4;
        c.r.x[3] = u32::MAX as u64;
        run(&mut c, 0xb863_d822);
        assert_eq!(c.r.x[2], 0x8123_4567);
        c.r.x[1] = base;
        run(&mut c, 0x39c0_1c22);
        assert_eq!(c.r.x[2], 0xffff_ff80);
        c.r.x[1] = base + 12;
        run(&mut c, 0x789f_a022);
        assert_eq!(c.r.x[2], 0xffff_ffff_ffff_8001);
        c.r.pc = base + 4;
        run(&mut c, 0x98ff_ffe2);
        assert_eq!(c.r.x[2], 0xffff_ffff_8123_4567);
        c.r.sp = base - 8;
        run(&mut c, 0x69c1_0fe2);
        assert_eq!(c.r.sp, base);
        assert_eq!(c.r.x[2], 0xffff_ffff_8123_4567);
        assert_eq!(c.r.x[3], 0xffff_ffff_8001_ffff);
    }

    #[test]
    fn vector_pairs_and_interleaved_groups_wrap() {
        let mut memory = [0u16; 32];
        let start = memory.as_mut_ptr() as u64;
        let mut c = Cpu::default();
        c.r.sp = start;
        c.r.v[0] = u128::from_le_bytes(std::array::from_fn(|n| n as u8));
        c.r.v[1] = u128::from_le_bytes(std::array::from_fn(|n| n as u8 + 16));
        run(&mut c, 0xac81_07e0);
        assert_eq!(c.r.sp, start + 32);
        c.r.x[1] = start;
        c.r.x[2] = 32;
        run(&mut c, 0x4cc2_843f);
        assert_eq!(c.r.x[1], start + 32);
        assert_eq!(
            c.r.v[31].to_le_bytes(),
            [0, 1, 4, 5, 8, 9, 12, 13, 16, 17, 20, 21, 24, 25, 28, 29]
        );
        run(&mut c, 0x4c9f_843f);
        assert_eq!(c.r.x[1], start + 64);
        assert_eq!(memory[..16], memory[16..]);
    }

    #[test]
    fn structure_lanes_and_replication() {
        let mut data = [1u8, 2, 3, 4, 5, 6, 7, 8];
        let mut c = Cpu::default();
        c.r.x[1] = data.as_mut_ptr() as u64;
        c.r.v[4] = u128::MAX;
        run(&mut c, 0x4ddf_2c24);
        assert_eq!(c.r.v[4].to_le_bytes()[11], 1);
        assert_eq!(c.r.v[4].to_le_bytes()[12], 255);
        assert_eq!(c.r.v[5].to_le_bytes()[11], 2);
        assert_eq!(c.r.v[6].to_le_bytes()[11], 3);
        run(&mut c, 0x0dff_e024);
        for j in 0..4 {
            assert_eq!(c.r.v[j + 4], u64::from_le_bytes([4 + j as u8; 8]) as u128);
        }
        assert_eq!(c.r.x[1], data.as_ptr() as u64 + 7);
    }

    #[test]
    fn pairs_exclusive_and_cas() {
        let mut data = 0x0000_0000_0000_0022_0000_0000_0000_0011u128;
        let mut c = Cpu::default();
        c.r.x[1] = std::ptr::addr_of_mut!(data) as u64;
        run(&mut c, 0xc87f_8c22);
        assert_eq!([c.r.x[2], c.r.x[3]], [0x11, 0x22]);
        c.r.x[2] = 8;
        run(&mut c, 0xc824_8c22);
        assert_eq!(c.r.x[4], 0);
        assert_eq!(data, (0x22 << 64) | 8);
        run(&mut c, 0xc824_8c22);
        assert_eq!(c.r.x[4], 1);
        c.r.x[4] = 7;
        c.r.x[5] = 11;
        run(&mut c, 0x4862_fc24);
        assert_eq!(data, (11 << 64) | 7);
        run(&mut c, 0x4862_fc24);
        assert_eq!([c.r.x[2], c.r.x[3]], [7, 11]);
        run(&mut c, 0xc85f_fc22);
        c.r.x[2] = 8;
        run(&mut c, 0xc89f_fc22);
        run(&mut c, 0xc803_fc22);
        assert_eq!(c.r.x[3], 1);
        run(&mut c, 0xc8df_fc22);
        assert_eq!(c.r.x[2], 8);
    }

    #[test]
    fn signed_min_and_max_use_element_width() {
        let mut data = 0x0000_0000_1234_ff80u64;
        let mut c = Cpu::default();
        c.r.x[1] = std::ptr::addr_of_mut!(data) as u64;
        c.r.x[2] = 0x1234_0007;
        run(&mut c, 0x38e2_4023);
        assert_eq!(c.r.x[3], 0x80);
        assert_eq!(data, 0x1234_ff07);
        c.r.x[2] = 0x20;
        run(&mut c, 0x78e2_5023);
        assert_eq!(data, 0x1234_ff07);
        assert_eq!(c.r.x[3], 0xff07);
    }

    #[test]
    fn failed_access_preserves_writeback_and_destination() {
        for (ins, base) in [
            (0x3cc1_0420, 0),
            (0xf85f_8c20, 8),
            (0x3840_4420, 0),
            (0x7840_4420, 0),
            (0xb840_4420, 0),
        ] {
            let mut c = Cpu::default();
            c.r.x[1] = base;
            c.r.x[0] = 33;
            c.r.v[0] = u128::MAX;
            decode(ins).unwrap()(&mut c, ins);
            assert_eq!(c.stop, 2);
            assert_eq!(c.detail, 0);
            assert_eq!(c.r.x[1], base);
            assert_eq!(c.r.x[0], 33);
            assert_eq!(c.r.v[0], u128::MAX);
        }
    }
}
