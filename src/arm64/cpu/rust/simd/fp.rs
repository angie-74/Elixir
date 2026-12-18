use super::*;

const INVALID: u32 = 1;
const DIVZERO: u32 = 2;
const OVERFLOW: u32 = 4;
const UNDERFLOW: u32 = 8;
const INEXACT: u32 = 16;
const INPUT_DENORMAL: u32 = 128;
const DN: u32 = 1 << 25;

fn precision(i: u32) -> u32 {
    match (i >> 22) & 3 {
        0 => 32,
        1 => 64,
        3 => 16,
        _ => 0,
    }
}

#[inline(always)]
fn sign(w: u32) -> u128 {
    1u128 << (w - 1)
}
#[inline(always)]
fn frac(w: u32) -> u32 {
    match w {
        16 => 10,
        32 => 23,
        _ => 52,
    }
}
#[inline(always)]
fn inf(w: u32) -> u128 {
    (sign(w) - 1) & !mask(frac(w))
}
#[inline(always)]
fn quiet(w: u32) -> u128 {
    1u128 << (frac(w) - 1)
}
#[inline(always)]
fn is_nan(v: u128, w: u32) -> bool {
    (v & (sign(w) - 1)) > inf(w)
}
#[inline(always)]
fn signaling(v: u128, w: u32) -> bool {
    is_nan(v, w) && v & quiet(w) == 0
}

pub(super) fn expand(imm: u8, w: u32) -> u128 {
    let exp = match w {
        16 => 15,
        32 => 127,
        _ => 1023,
    };
    let biased = exp + (((imm >> 4) as i32 + 4) & 7) - 3;
    ((imm as u128 >> 7) << (w - 1))
        | ((biased as u128) << frac(w))
        | (((imm & 15) as u128) << (frac(w) - 4))
}

#[inline(always)]
fn input(c: &mut Cpu, v: u128, w: u32) -> u128 {
    let mag = v & (sign(w) - 1);
    if mag != 0 && mag <= mask(frac(w)) && c.r.fpcr & (if w == 16 { 1 << 19 } else { 1 << 24 }) != 0
    {
        if w != 16 {
            c.r.fpsr |= INPUT_DENORMAL
        }
        return v & sign(w);
    }
    v & mask(w)
}

#[inline(always)]
fn from(v: u128, w: u32) -> f64 {
    match w {
        32 => f32::from_bits(v as u32) as f64,
        64 => f64::from_bits(v as u64),
        _ => {
            let sign = ((v as u32) & 0x8000) << 16;
            let mag = v as u32 & 0x7fff;
            let frac = mag & 1023;
            let val = match mag >> 10 {
                0 if frac == 0 => 0,
                0 => {
                    let l = frac.leading_zeros() - 21;
                    ((113 - l) << 23) | ((frac << (13 + l)) & 0x7fffff)
                }
                31 => 0x7f800000 | (frac << 13),
                e => ((e + 112) << 23) | (frac << 13),
            };
            f32::from_bits(sign | val) as f64
        }
    }
}

fn round(x: f64, mode: u32) -> f64 {
    let raw = x.to_bits();
    let abs = raw & 0x7fff_ffff_ffff_ffff;
    let sign = raw ^ abs;
    let exp = (abs >> 52) as i32 - 1023;
    if exp >= 52 || abs == 0 {
        return x;
    }
    let toward = mode == 1 && sign == 0 || mode == 2 && sign != 0;
    if exp < 0 {
        let one = toward
            || (mode == 0 && abs > 0.5f64.to_bits())
            || (mode == 4 && abs >= 0.5f64.to_bits());
        return f64::from_bits(sign | if one { 1.0f64.to_bits() } else { 0 });
    }
    let unit = 1u64 << (52 - exp);
    let rem = raw & (unit - 1);
    let base = raw - rem;
    let up = rem != 0
        && (toward
            || (mode == 0 && (rem > unit / 2 || rem == unit / 2 && base & unit != 0))
            || mode == 4 && rem >= unit / 2);
    f64::from_bits(if up { base + unit } else { base })
}

fn to_half(c: &mut Cpu, x: f64) -> u128 {
    let raw = x.to_bits();
    let neg = x.is_sign_negative();
    let sign = (neg as u128) << 15;
    if x == 0.0 {
        return sign;
    }
    if !x.is_finite() {
        return sign | if x.is_nan() { 0x7e00 } else { 0x7c00 };
    }
    let mode = (c.r.fpcr >> 22) & 3;
    let unbiased = ((raw >> 52) & 2047) as i32 - 1023;
    if unbiased < -14 && c.r.fpcr & (1 << 19) != 0 {
        c.r.fpsr |= UNDERFLOW;
        return sign;
    }
    let shift = (42 + (-14 - unbiased).max(0)) as u32;
    let value = (raw & ((1 << 52) - 1)) | (1 << 52);
    let mut out = if shift > 53 {
        0
    } else {
        (value >> shift) as u128
    };
    let rem = if shift > 53 {
        value
    } else {
        value & ((1u64 << shift) - 1)
    };
    if rem != 0 {
        c.r.fpsr |= INEXACT;
        if unbiased < -14 {
            c.r.fpsr |= UNDERFLOW
        }
        let inc = match mode {
            0 if shift <= 53 => {
                let mid = 1u64 << (shift - 1);
                rem > mid || (rem == mid && out & 1 != 0)
            }
            1 => !neg,
            2 => neg,
            _ => false,
        };
        out += inc as u128;
    }
    out += ((-14).max(unbiased) + 14) as u128 * 1024;
    if out >= 0x7c00 {
        c.r.fpsr |= OVERFLOW | INEXACT;
        out = if mode == 0 || (mode == 1 && !neg) || (mode == 2 && neg) {
            0x7c00
        } else {
            0x7bff
        }
    }
    sign | out
}

#[inline(always)]
fn pack(c: &mut Cpu, x: f64, w: u32) -> u128 {
    if x.is_nan() {
        return inf(w) | quiet(w);
    }
    let v = match w {
        64 => x.to_bits() as u128,
        32 => (x as f32).to_bits() as u128,
        _ => return to_half(c, x),
    };
    if c.r.fpcr & (1 << 24) != 0 && v & inf(w) == 0 && v & mask(frac(w)) != 0 {
        c.r.fpsr |= UNDERFLOW;
        return v & sign(w);
    }
    v
}

#[inline]
fn nan(c: &mut Cpu, x: u128, w: u32) -> u128 {
    if signaling(x, w) {
        c.r.fpsr |= INVALID
    }
    if c.r.fpcr & DN != 0 {
        inf(w) | quiet(w)
    } else {
        x | quiet(w)
    }
}

pub(super) fn resize(c: &mut Cpu, v: u128, source: u32, dest: u32, odd: bool) -> u128 {
    let v = input(c, v, source);
    if is_nan(v, source) {
        let x = nan(c, v, source);
        return (x & sign(source)) << (dest.saturating_sub(source))
            >> (source.saturating_sub(dest))
            | inf(dest)
            | (((x & mask(frac(source))) << frac(dest)) >> frac(source));
    }
    let x = from(v, source);
    let mut res = pack(c, x, dest);
    if dest == 32 && x != from(res, dest) && x.is_finite() {
        c.r.fpsr |= INEXACT;
        if res & inf(dest) == 0 {
            c.r.fpsr |= UNDERFLOW
        }
        if res & inf(dest) == inf(dest) {
            c.r.fpsr |= OVERFLOW
        }
        if odd {
            if from(res, dest).abs() > x.abs() {
                res -= 1
            };
            res |= 1
        }
    }
    res
}

pub(super) fn int_to_fp(
    c: &mut Cpu,
    raw: u128,
    source: u32,
    dest: u32,
    uns: bool,
    scale: u32,
) -> u128 {
    let x = number(raw, source, uns);
    let mul = f64::from_bits(((1023 - scale) as u64) << 52);
    let f = if dest == 32 {
        (x as f32) as f64
    } else {
        x as f64
    };
    if f as i128 != x {
        c.r.fpsr |= INEXACT
    }
    pack(c, f * mul, dest)
}

pub(super) fn fp_to_int(
    c: &mut Cpu,
    raw: u128,
    source: u32,
    dest: u32,
    uns: bool,
    mode: u32,
    scale: u32,
) -> u128 {
    let mut x = from(input(c, raw, source), source);
    if scale != 0 && x.abs() < (1u128 << 64) as f64 {
        x *= f64::from_bits(((1023 + scale) as u64) << 52);
    }
    let y = round(x, mode);
    let limit = 1i128 << (dest - u32::from(!uns));
    let lo = if uns { 0 } else { -limit };
    if y.is_nan() {
        c.r.fpsr |= INVALID;
        return 0;
    }
    if y < lo as f64 || y >= limit as f64 {
        c.r.fpsr |= INVALID
    } else if y != x {
        c.r.fpsr |= INEXACT
    }
    ((y as i128).clamp(lo, limit - 1) as u128) & mask(dest)
}

pub(super) extern "C" fn convert(c: &mut Cpu, i: u32) {
    let dest = rd(i);
    let src = rn(i);
    let code = (i >> 16) & 31;
    let iw = if bit(i, 31) { 64 } else { 32 };
    let w = precision(i);
    let scale = if bit(i, 21) { 0 } else { 64 - ((i >> 10) & 63) };
    let raw = c.r.v[src];
    if code == 14 || code == 15 {
        if iw != 64 || w != 0 || scale != 0 {
            return c.fail(i);
        }
        if code == 14 {
            c.set(dest as u32, (raw >> 64) as u64)
        } else {
            c.r.v[dest] = (c.r.v[dest] & mask(64)) | ((c.x(src as u32) as u128) << 64)
        }
        return;
    }
    if w == 0 || scale > iw || (scale != 0 && !matches!(code, 2 | 3 | 24 | 25)) {
        return c.fail(i);
    }
    match code {
        6 => c.set(dest as u32, (raw & mask(w.min(iw))) as u64),
        7 => c.r.v[dest] = c.x(src as u32) as u128 & mask(w.min(iw)),
        2 | 3 => {
            c.r.v[dest] = int_to_fp(
                c,
                c.x(src as u32) as u128 & mask(iw),
                iw,
                w,
                code & 1 != 0,
                scale,
            )
        }
        0 | 1 | 4 | 5 | 8 | 9 | 16 | 17 | 24 | 25 => {
            let mode = if bit(i, 18) { 4 } else { code >> 3 };
            let n = fp_to_int(c, raw, w, iw, code & 1 != 0, mode, scale);
            c.set(dest as u32, n as u64)
        }
        30 if iw == 32 && w == 64 => {
            let x = from(input(c, raw, w), w);
            let y = (x % 4294967296.0).trunc() as i64;
            if !x.is_finite() || x.trunc() < i32::MIN as f64 || x.trunc() > i32::MAX as f64 {
                c.r.fpsr |= INVALID
            } else if x.trunc() != x {
                c.r.fpsr |= INEXACT
            }
            let exact = x == y as i32 as f64 && x.to_bits() != (-0.0f64).to_bits();
            c.r.pstate = (c.r.pstate & 0x0fffffff) | ((exact as u32) << 30);
            c.set(dest as u32, y as u32 as u64);
        }
        _ => c.fail(i),
    }
}

pub(super) extern "C" fn immediate(c: &mut Cpu, i: u32) {
    let w = precision(i);
    if w == 0 {
        return c.fail(i);
    }
    c.r.v[rd(i)] = expand((i >> 13) as u8, w)
}

fn set_flags(c: &mut Cpu, flags: u32) {
    c.r.pstate = (c.r.pstate & 0x0fff_ffff) | (flags << 28)
}

pub(super) extern "C" fn compare(c: &mut Cpu, i: u32) {
    let w = precision(i);
    if w == 0 {
        return c.fail(i);
    }
    let a = input(c, c.r.v[rn(i)], w);
    let b = if bit(i, 3) && !bit(i, 10) {
        0
    } else {
        input(c, c.r.v[rm(i)], w)
    };
    let flags = if is_nan(a, w) || is_nan(b, w) {
        if bit(i, 4) || signaling(a, w) || signaling(b, w) {
            c.r.fpsr |= INVALID
        }
        3
    } else {
        let x = from(a, w);
        let y = from(b, w);
        if x < y {
            8
        } else if x > y {
            2
        } else {
            6
        }
    };
    set_flags(c, flags)
}

pub(super) extern "C" fn conditional(c: &mut Cpu, i: u32) {
    let pass = crate::integer::condition(c.r.pstate, (i >> 12) & 15);
    if bit(i, 11) {
        let w = precision(i);
        if w == 0 {
            return c.fail(i);
        }
        c.r.v[rd(i)] = c.r.v[if pass { rn(i) } else { rm(i) }] & mask(w);
    } else if pass {
        compare(c, i)
    } else {
        set_flags(c, i & 15)
    }
}

pub(super) fn rounded(c: &mut Cpu, v: u128, w: u32, mode: u32, exact: bool) -> u128 {
    let a = input(c, v, w);
    if is_nan(a, w) {
        return nan(c, a, w);
    }
    let f = from(a, w);
    let y = round(f, mode);
    if exact && y != f {
        c.r.fpsr |= INEXACT
    }
    pack(c, y, w)
}
pub(super) fn root(c: &mut Cpu, v: u128, w: u32) -> u128 {
    let a = input(c, v, w);
    if is_nan(a, w) {
        return nan(c, a, w);
    }
    let x = from(a, w);
    if x < 0.0 {
        c.r.fpsr |= INVALID
    }
    let y = if w == 32 {
        (x as f32).sqrt() as f64
    } else {
        x.sqrt()
    };
    pack(c, y, w)
}
pub(super) extern "C" fn unary(c: &mut Cpu, i: u32) {
    let w = precision(i);
    if w == 0 {
        return c.fail(i);
    }
    let op = (i >> 15) & 63;
    let raw = c.r.v[rn(i)] & mask(w);
    c.r.v[rd(i)] = match op {
        0 => raw,
        1 => raw & !sign(w),
        2 => raw ^ sign(w),
        3 => root(c, raw, w),
        4 | 5 | 7 => resize(
            c,
            raw,
            w,
            match op {
                4 => 32,
                5 => 64,
                _ => 16,
            },
            false,
        ),
        8..=12 => rounded(c, raw, w, op - 8, false),
        14 | 15 => rounded(c, raw, w, (c.r.fpcr >> 22) & 3, op == 14),
        16..=19 => round_checked(c, raw, w, op & 1 != 0, op >= 18),
        _ => return c.fail(i),
    }
}

#[inline]
fn pair_nan(c: &mut Cpu, a: u128, b: u128, w: u32) -> u128 {
    let v = if signaling(a, w) || (!signaling(b, w) && is_nan(a, w)) {
        a
    } else {
        b
    };
    nan(c, v, w)
}

#[inline]
pub(super) fn arithmetic(c: &mut Cpu, a: u128, b: u128, w: u32, op: u32) -> u128 {
    let a = input(c, a, w);
    let b = input(c, b, w);
    if is_nan(a, w) || is_nan(b, w) {
        if matches!(op, 6 | 7) && !signaling(a, w) && !signaling(b, w) {
            if !is_nan(a, w) {
                return a;
            }
            if !is_nan(b, w) {
                return b;
            }
        }
        return pair_nan(c, a, b, w);
    }
    let x = from(a, w);
    let y = from(b, w);
    if (4..=7).contains(&op) {
        if x == y {
            return if op & 1 == 0 { a & b } else { a | b };
        }
        return if (x > y) == (op & 1 == 0) { a } else { b };
    }
    if op == 9 && ((x == 0.0 && y.is_infinite()) || (y == 0.0 && x.is_infinite())) {
        return pack(c, 2.0, w) | ((a ^ b) & sign(w));
    }
    if op == 1 && y == 0.0 && x != 0.0 && x.is_finite() {
        c.r.fpsr |= DIVZERO
    }
    let z = if w == 32 {
        let (x, y) = (x as f32, y as f32);
        (match op {
            1 => x / y,
            2 => x + y,
            3 => x - y,
            _ => x * y,
        }) as f64
    } else {
        match op {
            1 => x / y,
            2 => x + y,
            3 => x - y,
            _ => x * y,
        }
    };
    if z.is_nan() {
        c.r.fpsr |= INVALID
    }
    pack(c, z, w)
}

pub(super) extern "C" fn binary(c: &mut Cpu, i: u32) {
    let w = precision(i);
    let op = (i >> 12) & 15;
    if w == 0 || op > 8 {
        return c.fail(i);
    }
    let n = c.r.v[rn(i)];
    let m = c.r.v[rm(i)];
    let z = arithmetic(c, n, m, w, op);
    c.r.v[rd(i)] = if op == 8 { z ^ sign(w) } else { z };
}

pub(super) fn multiply_add(c: &mut Cpu, a: u128, b: u128, acc: u128, w: u32) -> u128 {
    let x = input(c, a, w);
    let y = input(c, b, w);
    let z = input(c, acc, w);
    let invalid = ((x & (sign(w) - 1)) == 0 && (y & (sign(w) - 1)) == inf(w))
        || ((x & (sign(w) - 1)) == inf(w) && (y & (sign(w) - 1)) == 0);
    if signaling(z, w) {
        return nan(c, z, w);
    }
    if invalid {
        c.r.fpsr |= INVALID;
        return inf(w) | quiet(w);
    }
    if signaling(x, w) || signaling(y, w) {
        return pair_nan(c, x, y, w);
    }
    if is_nan(z, w) {
        return nan(c, z, w);
    }
    if is_nan(x, w) || is_nan(y, w) {
        return pair_nan(c, x, y, w);
    }
    let (a, b, acc) = (from(x, w), from(y, w), from(z, w));
    let result = if w == 32 {
        (a as f32).mul_add(b as f32, acc as f32) as f64
    } else {
        a.mul_add(b, acc)
    };
    if result.is_nan() {
        c.r.fpsr |= INVALID
    }
    pack(c, result, w)
}

pub(super) extern "C" fn fused(c: &mut Cpu, i: u32) {
    let w = precision(i);
    if w == 0 {
        return c.fail(i);
    }
    let mut a = c.r.v[rn(i)];
    let b = c.r.v[rm(i)];
    let mut acc = c.r.v[((i >> 10) & 31) as usize];
    if bit(i, 21) {
        acc ^= sign(w)
    }
    if bit(i, 21) != bit(i, 15) {
        a ^= sign(w)
    }
    c.r.v[rd(i)] = multiply_add(c, a, b, acc, w);
}

fn ordered(c: &mut Cpu, x: u128, y: u128, w: u32, op: u32) -> u128 {
    let a = input(c, x, w);
    let b = input(c, y, w);
    if is_nan(a, w) || is_nan(b, w) {
        if op != 0 || signaling(a, w) || signaling(b, w) {
            c.r.fpsr |= INVALID
        }
        return 0;
    }
    let (a, b) = (from(a, w), from(b, w));
    if match op {
        0 => a == b,
        1 => a >= b,
        2 => a > b,
        3 => a <= b,
        _ => a < b,
    } {
        mask(w)
    } else {
        0
    }
}

fn step(c: &mut Cpu, a: u128, b: u128, w: u32, rsqrt: bool) -> u128 {
    let a = input(c, a ^ sign(w), w);
    let b = input(c, b, w);
    if is_nan(a, w) || is_nan(b, w) {
        return pair_nan(c, a, b, w);
    }
    let x = from(a, w);
    let y = from(b, w);
    if (x == 0.0 && y.is_infinite()) || (y == 0.0 && x.is_infinite()) {
        return pack(c, if rsqrt { 1.5 } else { 2.0 }, w);
    }
    if rsqrt {
        let half = if w == 64 && x.abs() > y.abs() {
            (x * 0.5).mul_add(y, 1.5)
        } else {
            (y * 0.5).mul_add(x, 1.5)
        };
        pack(c, half, w)
    } else {
        let z = if w == 32 {
            (x as f32).mul_add(y as f32, 2.0) as f64
        } else {
            x.mul_add(y, 2.0)
        };
        pack(c, z, w)
    }
}

pub(super) extern "C" fn packed(c: &mut Cpu, i: u32) {
    let w = if !bit(i, 21) {
        16
    } else if bit(i, 22) {
        64
    } else {
        32
    };
    let len = width(i, w);
    let count = len / w;
    let (n, m, d) = (c.r.v[rn(i)], c.r.v[rm(i)], c.r.v[rd(i)]);
    let op = (i >> 11) & 7;
    let neg = bit(i, 23);
    if !scalar(i) && w == 32 && ((op == 5 && !u(i)) || (op == 1 && u(i))) {
        return fma_long(c, i, m, u(i), neg);
    }
    let pair = u(i) && (op == 0 || op == 6 || (op == 2 && !neg));
    if pair && count < 2 {
        return c.fail(i);
    }
    let mut out = 0;
    for k in 0..count {
        let (a, b) = if pair {
            let src = if k < count / 2 { n } else { m };
            let j = 2 * k % count;
            (lane(src, w, j), lane(src, w, j + 1))
        } else {
            (lane(n, w, k), lane(m, w, k))
        };
        let val = match op {
            0 => arithmetic(c, a, b, w, 6 + neg as u32),
            1 if !u(i) => multiply_add(c, if neg { a ^ sign(w) } else { a }, b, lane(d, w, k), w),
            2 => {
                let z = arithmetic(c, a, b, w, 2 + neg as u32);
                if u(i) && neg {
                    z & !sign(w)
                } else {
                    z
                }
            }
            3 if !neg => arithmetic(c, a, b, w, if u(i) { 0 } else { 9 }),
            4 if u(i) || !neg => ordered(c, a, b, w, if u(i) { 1 + neg as u32 } else { 0 }),
            5 if u(i) => ordered(c, a & !sign(w), b & !sign(w), w, 1 + neg as u32),
            6 => arithmetic(c, a, b, w, 4 + neg as u32),
            7 if !u(i) => step(c, a, b, w, neg),
            7 if !neg => arithmetic(c, a, b, w, 1),
            _ => return c.fail(i),
        };
        put(&mut out, w, k, val);
    }
    c.r.v[rd(i)] = out;
}

fn reciprocal(a: u32, sqrt: bool) -> u32 {
    if sqrt {
        let x = if a < 256 { 2 * a + 1 } else { (a | 1) * 2 };
        ((((1u32 << 28) - 1) / x).isqrt() + 1) >> 1
    } else {
        (((1u32 << 19) / (2 * a + 1)) + 1) >> 1
    }
}
fn estimate(c: &mut Cpu, raw: u128, w: u32, sqrt: bool) -> u128 {
    let v = input(c, raw, w);
    let s = v & sign(w);
    let mag = v & !sign(w);
    if is_nan(v, w) {
        return nan(c, v, w);
    }
    if mag == 0 {
        c.r.fpsr |= DIVZERO;
        return s | inf(w);
    }
    if sqrt && s != 0 {
        c.r.fpsr |= INVALID;
        return inf(w) | quiet(w);
    }
    if mag == inf(w) {
        return s;
    }
    let f = frac(w);
    let bias = match w {
        16 => 15,
        32 => 127,
        _ => 1023,
    };
    let mut exp = (mag >> f) as i32;
    let mut m = mag & mask(f);
    if exp == 0 {
        let leading = f - (127 - m.leading_zeros());
        m = (m << leading) & mask(f);
        exp = 1 - leading as i32;
    }
    let mut e = 2 * bias - 1 - exp;
    let mut a = 256 + (m >> (f - 8)) as u32;
    if sqrt {
        e = (3 * bias - 1 - exp) >> 1;
        if exp & 1 != 0 {
            a >>= 1
        }
    }
    if e >= 2 * bias + 1 {
        c.r.fpsr |= INEXACT | OVERFLOW;
        let mode = (c.r.fpcr >> 22) & 3;
        return s | (inf(w) - u128::from(mode != 0 && mode != if s != 0 { 2 } else { 1 }));
    }
    let mant = reciprocal(a, sqrt) as u128;
    if e <= 0 {
        if c.r.fpcr & (if w == 16 { 1 << 19 } else { 1 << 24 }) != 0 {
            c.r.fpsr |= UNDERFLOW;
            return s;
        }
        return s | ((mant << (f - 8)) >> (1 - e));
    }
    s | ((e as u128) << f) | ((mant & 255) << (f - 8))
}

pub(super) fn misc(c: &mut Cpu, i: u32, op: u32, a: u128, w: u32) -> u128 {
    let hi = bit(i, 23);
    let uns = u(i);
    match op {
        12 => ordered(c, a, 0, w, if uns { 1 } else { 2 }),
        13 => ordered(c, a, 0, w, if uns { 3 } else { 0 }),
        14 => ordered(c, a, 0, w, 4),
        15 => {
            if uns {
                a ^ sign(w)
            } else {
                a & !sign(w)
            }
        }
        24 if uns && !hi => rounded(c, a, w, 4, false),
        25 if uns => rounded(c, a, w, (c.r.fpcr >> 22) & 3, !hi),
        24 | 25 => rounded(c, a, w, (op - 24) * 2 + hi as u32, false),
        26 | 27 => fp_to_int(c, a, w, w, uns, (op - 26) * 2 + hi as u32, 0),
        28 if !hi => fp_to_int(c, a, w, w, uns, 4, 0),
        28 => {
            let raw = (a >> 23) as u32;
            if raw < if uns { 128 } else { 256 } {
                0xffff_ffff
            } else {
                (reciprocal(raw, uns) as u128) << 23
            }
        }
        29 if !hi => int_to_fp(c, a, w, w, uns, 0),
        29 => estimate(c, a, w, uns),
        31 if uns => root(c, a, w),
        _ => {
            let n = input(c, a, w);
            if is_nan(n, w) {
                return nan(c, n, w);
            }
            (n & sign(w)) | (inf(w) ^ ((n & inf(w)).max(1 << frac(w))))
        }
    }
}

pub(super) fn round_checked(c: &mut Cpu, raw: u128, w: u32, exact: bool, wide: bool) -> u128 {
    let mode = if !exact { 3 } else { (c.r.fpcr >> 22) & 3 };
    let x = from(input(c, raw, w), w);
    let y = round(x, mode);
    let bound = if wide {
        9223372036854775808.0
    } else {
        2147483648.0
    };
    if !(y >= -bound && y < bound) {
        c.r.fpsr |= INVALID;
        pack(c, -bound, w)
    } else {
        if y != x {
            c.r.fpsr |= INEXACT
        };
        pack(c, y, w)
    }
}

fn half_input(c: &mut Cpu, v: u128) -> u128 {
    if is_nan(v, 16) {
        return ((v & 0x8000) << 16) | 0x7f800000 | ((v & 0x3ff) << 13);
    }
    resize(c, v, 16, 32, false)
}

pub(super) fn fma_long(c: &mut Cpu, i: u32, m: u128, high: bool, subtract: bool) {
    let n = c.r.v[rn(i)];
    let d = c.r.v[rd(i)];
    let count = size(i) / 32;
    let start = if high { count } else { 0 };
    let mut out = 0;
    for k in 0..count {
        let a = half_input(c, lane(n, 16, start + k));
        let b = half_input(c, lane(m, 16, start + k));
        let val = multiply_add(c, a ^ ((subtract as u128) << 31), b, lane(d, 32, k), 32);
        put(&mut out, 32, k, val)
    }
    c.r.v[rd(i)] = out
}

pub(super) fn complex(c: &mut Cpu, i: u32, m: u128, w: u32, rot: u32, add: bool) {
    let n = c.r.v[rn(i)];
    let d = c.r.v[rd(i)];
    let mut out = 0;
    for k in 0..size(i) / w {
        let y = lane(m, w, k ^ (rot & 1));
        let yn = if ((rot >> 1) ^ (rot & 1 & (1 ^ (k & 1)))) != 0 {
            y ^ sign(w)
        } else {
            y
        };
        let x = lane(n, w, if add { k } else { (k & !1) | (rot & 1) });
        let v = if add {
            arithmetic(c, x, yn, w, 2)
        } else {
            multiply_add(c, x, yn, lane(d, w, k), w)
        };
        put(&mut out, w, k, v);
    }
    c.r.v[rd(i)] = out;
}
