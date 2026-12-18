use super::*;
use core::arch::x86_64::*;
use core::mem::transmute;

pub(super) fn decode(i: u32) -> Option<Op> {
    let opcode = (i >> 11) & 31;
    if i & 0xff200c00 == 0x1e200800 && precision(i) {
        return Some(match (i >> 12) & 15 {
            0 => binary::<0, true>,
            1 => binary::<1, true>,
            2 => binary::<2, true>,
            3 => binary::<3, true>,
            8 => binary::<8, true>,
            _ => return None,
        });
    }
    if i & 0xff000000 == 0x1f000000 && precision(i) && std::is_x86_feature_detected!("fma") {
        return Some(fused);
    }
    if i & 0x9f200400 != 0x0e200400 {
        return None;
    }
    if opcode < 24 {
        return match opcode {
            16 | 17 => Some(integer),
            6 | 7 if !u(i) && bits(i) < 64 => Some(integer),
            18 | 19 if !u(i) && bits(i) == 16 => Some(integer),
            _ => None,
        };
    }
    if !q(i) && bit(i, 22) {
        return None;
    }
    match (opcode, u(i), bit(i, 23)) {
        (26, false, false) => Some(binary::<2, false>),
        (26, false, true) => Some(binary::<3, false>),
        (27, true, false) => Some(binary::<0, false>),
        (31, true, false) => Some(binary::<1, false>),
        (25, false, _) if std::is_x86_feature_detected!("fma") => Some(fused),
        _ => None,
    }
}

#[inline]
fn precision(i: u32) -> bool {
    !bit(i, 23)
}

extern "C" fn integer(c: &mut Cpu, i: u32) {
    unsafe {
        let a = transmute::<u128, __m128i>(c.r.v[rn(i)]);
        let b = transmute::<u128, __m128i>(c.r.v[rm(i)]);
        let value = match (i >> 11) & 31 {
            16 if !u(i) => match bits(i) {
                8 => _mm_add_epi8(a, b),
                16 => _mm_add_epi16(a, b),
                32 => _mm_add_epi32(a, b),
                _ => _mm_add_epi64(a, b),
            },
            16 => match bits(i) {
                8 => _mm_sub_epi8(a, b),
                16 => _mm_sub_epi16(a, b),
                32 => _mm_sub_epi32(a, b),
                _ => _mm_sub_epi64(a, b),
            },
            17 => {
                let (a, b) = if u(i) {
                    (a, b)
                } else {
                    (_mm_and_si128(a, b), _mm_setzero_si128())
                };
                let eq = match bits(i) {
                    8 => _mm_cmpeq_epi8(a, b),
                    16 => _mm_cmpeq_epi16(a, b),
                    32 => _mm_cmpeq_epi32(a, b),
                    _ => {
                        let lanes = _mm_cmpeq_epi32(a, b);
                        _mm_and_si128(lanes, _mm_shuffle_epi32::<0xb1>(lanes))
                    }
                };
                if u(i) {
                    eq
                } else {
                    _mm_xor_si128(eq, _mm_set1_epi8(-1))
                }
            }
            6 => match bits(i) {
                8 => _mm_cmpgt_epi8(a, b),
                16 => _mm_cmpgt_epi16(a, b),
                _ => _mm_cmpgt_epi32(a, b),
            },
            7 => {
                let cmp = match bits(i) {
                    8 => _mm_cmpgt_epi8(b, a),
                    16 => _mm_cmpgt_epi16(b, a),
                    _ => _mm_cmpgt_epi32(b, a),
                };
                _mm_xor_si128(cmp, _mm_set1_epi8(-1))
            }
            18 => _mm_add_epi16(
                _mm_mullo_epi16(a, b),
                transmute::<u128, __m128i>(c.r.v[rd(i)]),
            ),
            _ => _mm_mullo_epi16(a, b),
        };
        c.r.v[rd(i)] = transmute::<__m128i, u128>(value) & mask(size(i))
    }
}

extern "C" fn binary<const OP: u32, const SCALAR: bool>(c: &mut Cpu, i: u32) {
    let a = c.r.v[rn(i)];
    let b = c.r.v[rm(i)];
    let wide = bit(i, 22);
    let w = if wide { 64 } else { 32 };
    let len = if SCALAR { w } else { size(i) };
    if c.r.fpcr & (1 << 24) == 0 {
        let result = unsafe {
            if SCALAR {
                if wide {
                    let a = f64::from_bits(a as u64);
                    let b = f64::from_bits(b as u64);
                    let v = match OP {
                        0 => a * b,
                        1 => a / b,
                        2 => a + b,
                        3 => a - b,
                        _ => -(a * b),
                    };
                    if !v.is_nan() {
                        c.r.v[rd(i)] = v.to_bits() as u128;
                        return;
                    }
                } else {
                    let a = f32::from_bits(a as u32);
                    let b = f32::from_bits(b as u32);
                    let v = match OP {
                        0 => a * b,
                        1 => a / b,
                        2 => a + b,
                        3 => a - b,
                        _ => -(a * b),
                    };
                    if !v.is_nan() {
                        c.r.v[rd(i)] = v.to_bits() as u128;
                        return;
                    }
                }
                None
            } else if wide {
                let a = transmute::<u128, __m128d>(a);
                let b = transmute::<u128, __m128d>(b);
                let v = match OP {
                    0 => _mm_mul_pd(a, b),
                    1 => _mm_div_pd(a, b),
                    2 => _mm_add_pd(a, b),
                    _ => _mm_sub_pd(a, b),
                };
                if _mm_movemask_pd(_mm_cmpunord_pd(v, v)) == 0 {
                    Some(transmute::<__m128d, u128>(v))
                } else {
                    None
                }
            } else {
                let a = transmute::<u128, __m128>(a & mask(len));
                let pad = if OP == 1 && !q(i) {
                    0x3f8000003f800000u128 << 64
                } else {
                    0
                };
                let b = transmute::<u128, __m128>((b & mask(len)) | pad);
                let v = match OP {
                    0 => _mm_mul_ps(a, b),
                    1 => _mm_div_ps(a, b),
                    2 => _mm_add_ps(a, b),
                    _ => _mm_sub_ps(a, b),
                };
                if _mm_movemask_ps(_mm_cmpunord_ps(v, v)) == 0 {
                    Some(transmute::<__m128, u128>(v) & mask(len))
                } else {
                    None
                }
            }
        };
        if let Some(x) = result {
            c.r.v[rd(i)] = x;
            return;
        }
    }
    if SCALAR {
        fp::binary(c, i)
    } else {
        fp::packed(c, i)
    }
}

#[target_feature(enable = "fma")]
unsafe fn fmadd(c: &mut Cpu, i: u32) -> bool {
    let w = if bit(i, 22) { 64 } else { 32 };
    let len = width(i, w);
    let addend = if scalar(i) {
        ((i >> 10) & 31) as usize
    } else {
        rd(i)
    };
    let neg = scalar(i) && bit(i, 21);
    let sub = if scalar(i) {
        bit(i, 15) != neg
    } else {
        bit(i, 23)
    };
    let sign = splat(1u128 << (w - 1), w);
    let x = (c.r.v[rn(i)] ^ if sub { sign } else { 0 }) & mask(len);
    let y = c.r.v[rm(i)] & mask(len);
    let z = (c.r.v[addend] ^ if neg { sign } else { 0 }) & mask(len);
    let output = if w == 32 {
        let v = _mm_fmadd_ps(
            transmute::<u128, __m128>(x),
            transmute::<u128, __m128>(y),
            transmute::<u128, __m128>(z),
        );
        if _mm_movemask_ps(_mm_cmpunord_ps(v, v)) != 0 {
            return false;
        }
        transmute::<__m128, u128>(v)
    } else {
        let v = _mm_fmadd_pd(
            transmute::<u128, __m128d>(x),
            transmute::<u128, __m128d>(y),
            transmute::<u128, __m128d>(z),
        );
        if _mm_movemask_pd(_mm_cmpunord_pd(v, v)) != 0 {
            return false;
        }
        transmute::<__m128d, u128>(v)
    };
    c.r.v[rd(i)] = output & mask(len);
    true
}

extern "C" fn fused(c: &mut Cpu, i: u32) {
    if c.r.fpcr & (1 << 24) == 0 && unsafe { fmadd(c, i) } {
        return;
    }
    if scalar(i) {
        fp::fused(c, i)
    } else {
        fp::packed(c, i)
    }
}
