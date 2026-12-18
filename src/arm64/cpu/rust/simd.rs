use crate::{Cpu, Op};

#[path = "simd/crypto.rs"]
mod crypto;
#[path = "simd/fp.rs"]
mod fp;
#[path = "simd/vector.rs"]
mod vector;
#[cfg(target_arch = "x86_64")]
#[path = "simd/x64.rs"]
mod x64;

#[inline(always)]
fn rd(i: u32) -> usize {
    (i & 31) as usize
}
#[inline(always)]
fn rn(i: u32) -> usize {
    ((i >> 5) & 31) as usize
}
#[inline(always)]
fn rm(i: u32) -> usize {
    ((i >> 16) & 31) as usize
}
#[inline(always)]
fn bit(i: u32, n: u32) -> bool {
    i & (1 << n) != 0
}
#[inline(always)]
fn q(i: u32) -> bool {
    bit(i, 30)
}
#[inline(always)]
fn u(i: u32) -> bool {
    bit(i, 29)
}
#[inline(always)]
fn scalar(i: u32) -> bool {
    bit(i, 28)
}
#[inline(always)]
fn bits(i: u32) -> u32 {
    8 << ((i >> 22) & 3)
}
#[inline(always)]
fn size(i: u32) -> u32 {
    if q(i) {
        128
    } else {
        64
    }
}
#[inline(always)]
fn width(i: u32, w: u32) -> u32 {
    if scalar(i) {
        w
    } else {
        size(i)
    }
}
#[inline(always)]
fn mask(w: u32) -> u128 {
    u128::MAX >> (128 - w)
}
#[inline(always)]
fn lane(a: u128, w: u32, k: u32) -> u128 {
    (a >> (w * k)) & mask(w)
}
#[inline(always)]
fn signed(n: u128, w: u32) -> i128 {
    ((n << (128 - w)) as i128) >> (128 - w)
}
#[inline(always)]
fn number(x: u128, w: u32, uns: bool) -> i128 {
    if uns {
        x as i128
    } else {
        signed(x, w)
    }
}
#[inline(always)]
fn put(result: &mut u128, w: u32, k: u32, n: u128) {
    *result |= (n & mask(w)) << (w * k)
}
#[inline(always)]
fn splat(x: u128, w: u32) -> u128 {
    (x & mask(w)) * (u128::MAX / mask(w))
}
#[inline(always)]
fn narrow(c: &mut Cpu, i: u32, result: u128, w: u32) {
    let d = rd(i);
    c.r.v[d] = if scalar(i) {
        result & mask(w)
    } else if q(i) {
        (c.r.v[d] & mask(64)) | (result << 64)
    } else {
        result & mask(64)
    };
}

pub fn decode(i: u32) -> Option<Op> {
    #[cfg(target_arch = "x86_64")]
    if let Some(f) = x64::decode(i) {
        return Some(f);
    }
    if i >> 24 == 0xce {
        return Some(crypto::crypto);
    }
    if i & 0xffffcc00 == 0x4e284800 {
        return Some(crypto::aes);
    }
    if i & 0xffe08c00 == 0x5e000000 || i & 0xffffcc00 == 0x5e280800 {
        return Some(crypto::sha32);
    }
    if i & 0x7f000000 == 0x1e000000 {
        return Some(if !bit(i, 21) {
            fp::convert
        } else if bit(i, 10) {
            fp::conditional
        } else if bit(i, 11) {
            fp::binary
        } else if bit(i, 12) {
            fp::immediate
        } else if bit(i, 13) {
            fp::compare
        } else if bit(i, 14) {
            fp::unary
        } else {
            fp::convert
        });
    }
    if i & 0xff000000 == 0x1f000000 {
        return Some(fp::fused);
    }
    if i & 0x8e000000 != 0x0e000000 || (scalar(i) && !q(i)) {
        return None;
    }
    if bit(i, 24) {
        if !bit(i, 10) {
            return Some(vector::indexed);
        }
        if bit(i, 23) {
            return None;
        }
        if i & 0x00780000 == 0 {
            return (!scalar(i)).then_some(imm);
        }
        return Some(vector::shift);
    }
    if bit(i, 21) {
        if bit(i, 10) {
            return Some(match (i >> 11) & 31 {
                3 => vector::logical,
                24..=31 => fp::packed,
                _ => vector::same,
            });
        }
        if !bit(i, 11) {
            return Some(vector::long);
        }
        return match (i >> 17) & 15 {
            0 | 12 => Some(vector::misc),
            8 => Some(vector::reduce),
            _ => None,
        };
    }
    if bit(i, 10) {
        if bit(i, 15) {
            return Some(vector::extra);
        }
        if bit(i, 22) {
            return Some(fp::packed);
        }
        if !bit(i, 23) {
            return Some(copy);
        }
        return None;
    }
    if scalar(i) {
        return None;
    }
    if u(i) {
        return Some(ext);
    }
    if bit(i, 11) {
        return Some(permute);
    }
    if i & 0x00c08000 == 0 {
        return Some(table);
    }
    None
}

extern "C" fn copy(c: &mut Cpu, i: u32) {
    let idx = (i >> 16) & 31;
    let cat = idx.trailing_zeros();
    if cat > 3 {
        return c.fail(i);
    }
    let w = 8 << cat;
    let dest = idx >> (cat + 1);
    let src = c.r.v[rn(i)];
    let sub = (i >> 11) & 15;
    let d = rd(i);
    if u(i) || sub == 3 {
        if !q(i) || scalar(i) {
            return c.fail(i);
        }
        let field = if u(i) {
            lane(src, w, sub >> cat)
        } else {
            c.x(rn(i) as u32) as u128 & mask(w)
        };
        c.r.v[d] = (c.r.v[d] & !(mask(w) << (w * dest))) | (field << (w * dest));
    } else {
        match sub {
            0 => {
                let x = lane(src, w, dest);
                c.r.v[d] = if scalar(i) {
                    x
                } else {
                    splat(x, w) & mask(size(i))
                };
            }
            1 if !scalar(i) => c.r.v[d] = splat(c.x(rn(i) as u32) as u128, w) & mask(size(i)),
            5 | 7 if !scalar(i) => {
                let a = lane(src, w, dest);
                let value = if sub == 5 { signed(a, w) as u128 } else { a };
                c.set(d as u32, (value & mask(size(i) / 2)) as u64);
            }
            _ => c.fail(i),
        }
    }
}

extern "C" fn ext(c: &mut Cpu, i: u32) {
    let s = ((i >> 11) & 15) * 8;
    let len = size(i);
    if s >= len || i & 0x00c08000 != 0 {
        return c.fail(i);
    }
    let a = c.r.v[rn(i)] & mask(len);
    let b = c.r.v[rm(i)];
    c.r.v[rd(i)] = if s == 0 {
        a
    } else {
        ((a >> s) | (b << (len - s))) & mask(len)
    };
}

extern "C" fn table(c: &mut Cpu, i: u32) {
    let n = rn(i);
    let cnt = (((i >> 13) & 3) + 1) * 16;
    let indices = c.r.v[rm(i)];
    let mut out = 0;
    for k in 0..size(i) / 8 {
        let idx = lane(indices, 8, k) as u32;
        let value = if idx < cnt {
            lane(c.r.v[(n + idx as usize / 16) & 31], 8, idx & 15)
        } else if bit(i, 12) {
            lane(c.r.v[rd(i)], 8, k)
        } else {
            0
        };
        put(&mut out, 8, k, value)
    }
    c.r.v[rd(i)] = out;
}

extern "C" fn permute(c: &mut Cpu, i: u32) {
    let w = bits(i);
    let lanes = size(i) / w;
    let a = c.r.v[rn(i)];
    let b = c.r.v[rm(i)];
    let part = ((i >> 14) & 1) as u32;
    if lanes < 2 || bit(i, 15) {
        return c.fail(i);
    }
    let mut out = 0;
    for k in 0..lanes {
        let (src, index) = match (i >> 12) & 3 {
            1 => (if k < lanes / 2 { a } else { b }, (k * 2 + part) % lanes),
            2 => (if k & 1 == 0 { a } else { b }, (k & !1) + part),
            3 => (if k & 1 == 0 { a } else { b }, k / 2 + part * (lanes / 2)),
            _ => return c.fail(i),
        };
        put(&mut out, w, k, lane(src, w, index));
    }
    c.r.v[rd(i)] = out;
}

extern "C" fn imm(c: &mut Cpu, i: u32) {
    let byte = (((i >> 11) & 0xe0) | ((i >> 5) & 31)) as u128;
    let mode = (i >> 12) & 15;
    let d = rd(i);
    let mut v = match mode {
        0..=7 => splat(byte << (8 * (mode >> 1)), 32),
        8..=11 => splat(byte << (8 * ((mode >> 1) & 1)), 16),
        12 => splat(byte << 8 | 255, 32),
        13 => splat(byte << 16 | 65535, 32),
        14 if u(i) => {
            let mut n = 0;
            for b in 0..8 {
                if byte & (1 << b) != 0 {
                    n |= 255u128 << (b * 8)
                }
            }
            splat(n, 64)
        }
        14 => splat(byte, 8),
        _ => {
            let w = if bit(i, 11) {
                16
            } else if u(i) {
                64
            } else {
                32
            };
            splat(fp::expand(byte as u8, w), w)
        }
    };
    if mode < 14 && u(i) {
        v = !v
    }
    if mode < 12 && mode & 1 != 0 {
        v = if u(i) { c.r.v[d] & v } else { c.r.v[d] | v };
    }
    c.r.v[d] = v & mask(size(i));
}

#[cfg(test)]
mod tests {
    use super::*;
    fn step(c: &mut Cpu, i: u32) {
        decode(i).expect("valid SIMD encoding")(c, i)
    }
    fn v32(x: [u32; 4]) -> u128 {
        x.into_iter()
            .enumerate()
            .fold(0, |v, (k, x)| v | ((x as u128) << (32 * k)))
    }
    fn floats(x: [f32; 4]) -> u128 {
        v32(x.map(f32::to_bits))
    }
    #[test]
    fn extracts_and_updates_without_destroying_other_lanes() {
        let mut c = Cpu::default();
        step(&mut c, 0x4f02e740);
        assert_eq!(c.r.v[0], u128::from_le_bytes([0x5a; 16]));
        c.r.x[1] = 0xabcd;
        step(&mut c, 0x4e161c20);
        let mut want = [0x5a; 16];
        want[10] = 0xcd;
        want[11] = 0xab;
        assert_eq!(c.r.v[0].to_le_bytes(), want);
        c.r.v[1] = 0x8001u128 << 32;
        step(&mut c, 0x4e0a2c20);
        assert_eq!(c.r.x[0], 0xffff_ffff_ffff_8001);
        c.r.v[0] = 99;
        step(&mut c, 0x9eaf0020);
        assert_eq!(c.r.v[0], 0xabcdu128 << 64 | 99);
        c.r.v[1] = c.r.v[0];
        step(&mut c, 0x9eae0020);
        assert_eq!(c.r.x[0], 0xabcd)
    }
    #[test]
    fn integer_shuffles_have_alias_and_register_wraparound_semantics() {
        let mut c = Cpu::default();
        c.r.v[1] = v32([1, 2, 3, 4]);
        c.r.v[2] = v32([5, 6, 7, 8]);
        step(&mut c, 0x4e823820);
        assert_eq!(c.r.v[0], v32([1, 5, 2, 6]));
        step(&mut c, 0x4ec07800);
        assert_eq!(c.r.v[0], v32([2, 6, 2, 6]));
        step(&mut c, 0x6e026020);
        assert_eq!(c.r.v[0], v32([4, 5, 6, 7]));
        c.r.v[31] = 0xcd;
        c.r.v[0] = 0x34;
        c.r.v[2] = (u128::MAX & !0xffffff) | 0xff1000;
        step(&mut c, 0x4e0223e0);
        assert_eq!(c.r.v[0], 0x34cd);
    }
    #[test]
    fn signed_saturation_sets_sticky_qc_and_right_shift_rounds() {
        let mut c = Cpu::default();
        c.r.v[1] = splat(0x7f, 8);
        c.r.v[2] = splat(2, 8);
        step(&mut c, 0x4e220c20);
        assert_eq!(c.r.v[0], c.r.v[1]);
        assert_eq!(c.r.fpsr & (1 << 27), 1 << 27);
        c.r.v[1] = splat(0x80, 8);
        c.r.v[2] = splat(0x81, 8);
        step(&mut c, 0x4e225c20);
        assert_eq!(c.r.v[0], 0);
        assert_ne!(c.r.fpsr & (1 << 27), 0);
        c.r.v[1] = splat(0xffff, 16);
        step(&mut c, 0x6e703820);
        assert_eq!(c.r.v[0], 65535 * 8);
        c.r.v[0] = 7;
        c.r.v[1] = v32([16, 48, 80, 112]);
        step(&mut c, 0x4f1b8c20);
        assert_eq!(c.r.v[0], (0x0004000300020001u128 << 64) | 7);
    }
    #[test]
    fn vector_arithmetic_and_indexed_multipliers() {
        let mut c = Cpu::default();
        c.r.v[1] = floats([1.0, 2.0, 3.0, 4.0]);
        c.r.v[2] = floats([5.0, 6.0, 7.0, 8.0]);
        step(&mut c, 0x4e22d420);
        assert_eq!(c.r.v[0], floats([6.0, 8.0, 10.0, 12.0]));
        step(&mut c, 0x4ea2cc20);
        assert_eq!(c.r.v[0], floats([1.0, -4.0, -11.0, -20.0]));
        step(&mut c, 0x4f821820);
        assert_eq!(c.r.v[0], floats([8.0, 10.0, 10.0, 8.0]));
        c.r.v[1] = 2.0f64.to_bits() as u128;
        c.r.v[2] = 3.0f64.to_bits() as u128;
        c.r.v[3] = 8.0f64.to_bits() as u128;
        step(&mut c, 0x1f428c20);
        assert_eq!(c.r.v[0], 2.0f64.to_bits() as u128);
    }
    #[test]
    fn floating_flags_rounding_and_scalar_register_clearing() {
        let mut c = Cpu::default();
        c.r.v[0] = u128::MAX;
        step(&mut c, 0x1e7f1000);
        assert_eq!(c.r.v[0], (-1.5f64).to_bits() as u128);
        c.r.v[1] = floats([2.5, 3.5, 4.5, 5.5]);
        c.r.v[2] = floats([3.0, 2.0, 1.0, 0.0]);
        step(&mut c, 0x1e222020);
        assert_eq!(c.r.pstate >> 28, 8);
        step(&mut c, 0x1e223c20);
        assert_eq!(c.r.v[0], 2.5f32.to_bits() as u128);
        step(&mut c, 0x1e200020);
        assert_eq!(c.r.x[0], 2);
        step(&mut c, 0x1e222820);
        assert_eq!(c.r.v[0], 5.5f32.to_bits() as u128);
        c.r.v[1] = 0x7fc12345;
        step(&mut c, 0x1e222020);
        assert_eq!(c.r.pstate >> 28, 3);
        step(&mut c, 0x1e380020);
        assert_eq!(c.r.x[0], 0);
        assert_eq!(c.r.fpsr & 1, 1);
        step(&mut c, 0x1eff1001);
        step(&mut c, 0x5f1cfc20);
        assert_eq!(c.r.v[0], 0xffe8);
    }
    #[test]
    fn all_finite_half_values_round_trip() {
        let mut c = Cpu::default();
        for x in 0..65536u128 {
            if x & 0x7c00 == 0x7c00 && x & 0x3ff != 0 {
                continue;
            }
            let y = fp::resize(&mut c, x, 16, 32, false);
            assert_eq!(fp::resize(&mut c, y, 32, 16, false), x)
        }
    }
    #[test]
    fn aes_round_instructions_preserve_architectural_order() {
        let mut c = Cpu::default();
        step(&mut c, 0x4e284820);
        assert_eq!(c.r.v[0], splat(0x63, 8));
        step(&mut c, 0x4e285820);
        assert_eq!(c.r.v[0], 0);
        c.r.v[1] = 0x455313db;
        step(&mut c, 0x4e286820);
        assert_eq!(c.r.v[0], 0xbca14d8e);
        c.r.v[1] = c.r.v[0];
        step(&mut c, 0x4e287820);
        assert_eq!(c.r.v[0], 0x455313db);
    }
}
