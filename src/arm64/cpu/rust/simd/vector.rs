use super::*;

#[inline]
fn sat(c: &mut Cpu, n: i128, w: u32, uns: bool) -> i128 {
    let bound = 1i128 << (w - u32::from(!uns));
    let v = n.clamp(if uns { 0 } else { -bound }, bound - 1);
    if v != n {
        c.r.fpsr |= 1 << 27
    }
    v
}

fn carryless(mut x: u128, mut y: u128) -> u128 {
    let mut out = 0;
    while y != 0 {
        if y & 1 != 0 {
            out ^= x
        };
        y >>= 1;
        x <<= 1
    }
    out
}

fn arithmetic_shift(x: i128, k: u32, round: bool) -> i128 {
    if k == 0 {
        return x;
    }
    if k > 64 {
        return if round { 0 } else { x >> 64 };
    }
    (x + if round { 1i128 << (k - 1) } else { 0 }) >> k
}

fn left(c: &mut Cpu, x: i128, w: u32, n: u32, saturate: bool, uns: bool) -> i128 {
    if n >= w {
        if !saturate || x == 0 {
            return 0;
        }
        return sat(c, x.signum() << w, w, uns);
    }
    if saturate {
        sat(c, x << n, w, uns)
    } else {
        x << n
    }
}

pub(super) extern "C" fn logical(c: &mut Cpu, i: u32) {
    let d = rd(i);
    let a = c.r.v[rn(i)];
    let b = c.r.v[rm(i)];
    let old = c.r.v[d];
    let val = match ((i >> 22) & 3) + 4 * u(i) as u32 {
        0 => a & b,
        1 => a & !b,
        2 => a | b,
        3 => a | !b,
        4 => a ^ b,
        5 => (old & a) | (!old & b),
        6 => (old & !b) | (a & b),
        _ => (old & b) | (a & !b),
    };
    c.r.v[d] = val & mask(size(i))
}

#[inline]
fn pair_left_right(a: u128, b: u128, w: u32, k: u32, lanes: u32) -> (u128, u128) {
    let src = if k < lanes / 2 { a } else { b };
    let index = 2 * k % lanes;
    (lane(src, w, index), lane(src, w, index + 1))
}

pub(super) extern "C" fn same(c: &mut Cpu, i: u32) {
    let w = bits(i);
    let uns = u(i);
    let lanes = width(i, w) / w;
    let op = (i >> 11) & 31;
    if (w == 64 && !matches!(op, 1 | 5..=11 | 16 | 17 | 23))
        || (lanes == 1 && matches!(op, 20 | 21 | 23))
    {
        return c.fail(i);
    }
    let a = c.r.v[rn(i)];
    let b = c.r.v[rm(i)];
    let old = c.r.v[rd(i)];
    let mut out = 0;
    for k in 0..lanes {
        let (an, bn) = if matches!(op, 20 | 21 | 23) {
            pair_left_right(a, b, w, k, lanes)
        } else {
            (lane(a, w, k), lane(b, w, k))
        };
        let x = number(an, w, uns);
        let y = number(bn, w, uns);
        let d = lane(old, w, k) as i128;
        let v = match op {
            0 => (x + y) >> 1,
            1 => sat(c, x + y, w, uns),
            2 => (x + y + 1) >> 1,
            4 => (x - y) >> 1,
            5 => sat(c, x - y, w, uns),
            6 => -((x > y) as i128),
            7 => -((x >= y) as i128),
            8..=11 => {
                let n = bn as i8 as i32;
                if n >= 0 {
                    left(c, x, w, n as u32, op & 1 != 0, uns)
                } else {
                    arithmetic_shift(x, (-n) as u32, op & 2 != 0)
                }
            }
            12 | 20 => x.max(y),
            13 | 21 => x.min(y),
            14 => (x - y).abs(),
            15 => d + (x - y).abs(),
            16 => {
                if uns {
                    x - y
                } else {
                    x + y
                }
            }
            17 => -((if uns { an == bn } else { an & bn != 0 }) as i128),
            18 => {
                if uns {
                    d - x * y
                } else {
                    d + x * y
                }
            }
            19 => {
                if uns {
                    carryless(an, bn) as i128
                } else {
                    x * y
                }
            }
            22 => sat(
                c,
                arithmetic_shift(signed(an, w) * signed(bn, w), w - 1, uns),
                w,
                false,
            ),
            23 => x + y,
            _ => return c.fail(i),
        };
        put(&mut out, w, k, v as u128)
    }
    c.r.v[rd(i)] = out;
}

pub(super) extern "C" fn long(c: &mut Cpu, i: u32) {
    let w = bits(i);
    let op = (i >> 12) & 15;
    let uns = u(i);
    let a = c.r.v[rn(i)];
    let b = c.r.v[rm(i)];
    let old = c.r.v[rd(i)];
    if w == 64 && op != 14 {
        return c.fail(i);
    }
    let base = if q(i) && !scalar(i) { 64 / w } else { 0 };
    let mut out = 0;
    let lanes = if scalar(i) { 1 } else { 64 / w };
    for k in 0..lanes {
        if op == 14 {
            put(
                &mut out,
                w * 2,
                k,
                carryless(lane(a, w, k + base), lane(b, w, k + base)),
            );
            continue;
        }
        if matches!(op, 4 | 6) {
            let x = lane(a, w * 2, k) as i128;
            let y = lane(b, w * 2, k) as i128;
            let high = arithmetic_shift(if op == 4 { x + y } else { x - y }, w, uns);
            put(&mut out, w, k, high as u128);
            continue;
        }
        let x = if op == 1 || op == 3 {
            number(lane(a, w * 2, k), 2 * w, uns)
        } else {
            number(lane(a, w, k + base), w, uns)
        };
        let y = number(lane(b, w, k + base), w, uns);
        let d = number(lane(old, w * 2, k), 2 * w, uns);
        let v = match op {
            0 | 1 => x + y,
            2 | 3 => x - y,
            5 => d + (x - y).abs(),
            7 => (x - y).abs(),
            8 => d + x * y,
            10 => d - x * y,
            12 => x * y,
            9 | 11 | 13 if !uns => {
                let p = sat(c, 2 * x * y, 2 * w, false);
                if op == 13 {
                    p
                } else {
                    sat(c, if op == 9 { d + p } else { d - p }, 2 * w, false)
                }
            }
            _ => return c.fail(i),
        };
        put(&mut out, w * 2, k, v as u128)
    }
    if matches!(op, 4 | 6) {
        narrow(c, i, out, w)
    } else {
        c.r.v[rd(i)] = out
    }
}

pub(super) extern "C" fn reduce(c: &mut Cpu, i: u32) {
    let op = (i >> 12) & 31;
    let uns = u(i);
    let src = c.r.v[rn(i)];
    if matches!(op, 12 | 13 | 15) {
        let w = if !uns {
            16
        } else if bit(i, 22) {
            64
        } else {
            32
        };
        let act = if op == 13 {
            2
        } else {
            (if op == 12 { 6 } else { 4 }) + bit(i, 23) as u32
        };
        let x = fp::arithmetic(c, lane(src, w, 0), lane(src, w, 1), w, act);
        c.r.v[rd(i)] = if scalar(i) {
            x
        } else if w == 64 {
            return c.fail(i);
        } else {
            let y = fp::arithmetic(c, lane(src, w, 2), lane(src, w, 3), w, act);
            let mut z = fp::arithmetic(c, x, y, w, act);
            if w == 16 && q(i) {
                let x = fp::arithmetic(c, lane(src, w, 4), lane(src, w, 5), w, act);
                let y = fp::arithmetic(c, lane(src, w, 6), lane(src, w, 7), w, act);
                let ab = fp::arithmetic(c, x, y, w, act);
                z = fp::arithmetic(c, z, ab, w, act);
            }
            z
        };
        return;
    }
    let w = bits(i);
    let mut out = number(lane(src, w, 0), w, uns);
    for k in 1..size(i) / w {
        let x = number(lane(src, w, k), w, uns);
        out = match op {
            3 | 27 => out + x,
            10 => out.max(x),
            26 => out.min(x),
            _ => return c.fail(i),
        };
    }
    c.r.v[rd(i)] = out as u128 & mask(if op == 3 { 2 * w } else { w })
}

pub(super) extern "C" fn misc(c: &mut Cpu, i: u32) {
    let op = (i >> 12) & 31;
    let uns = u(i);
    let mut w = bits(i);
    let src = c.r.v[rn(i)];
    let d = c.r.v[rd(i)];
    let mut out = 0;
    if matches!(op, 18 | 20 | 22) {
        if op == 22 {
            w = if bit(i, 22) { 32 } else { 16 }
        }
        if w > 32 {
            return c.fail(i);
        }
        for k in 0..if scalar(i) { 1 } else { 64 / w } {
            let a = lane(src, w * 2, k);
            let result = match op {
                18 if !uns => a,
                18 => sat(c, signed(a, 2 * w), w, true) as u128,
                20 => sat(c, number(a, 2 * w, uns), w, uns) as u128,
                _ => fp::resize(c, a, w * 2, w, uns),
            };
            put(&mut out, w, k, result)
        }
        return narrow(c, i, out, w);
    }
    if op == 19 || op == 23 {
        if op == 23 {
            w = if bit(i, 22) { 32 } else { 16 }
        }
        if w > 32 {
            return c.fail(i);
        }
        for k in 0..64 / w {
            let x = lane(src, w, k + if q(i) { 64 / w } else { 0 });
            let val = if op == 19 {
                x << w
            } else {
                fp::resize(c, x, w, w * 2, false)
            };
            put(&mut out, w * 2, k, val)
        }
        c.r.v[rd(i)] = out;
        return;
    }
    if op == 2 || op == 6 {
        if w > 32 {
            return c.fail(i);
        }
        for k in 0..size(i) / (2 * w) {
            let x = number(lane(src, w, k * 2), w, uns);
            let y = number(lane(src, w, k * 2 + 1), w, uns);
            let acc = if op == 6 {
                lane(d, w * 2, k) as i128
            } else {
                0
            };
            put(&mut out, w * 2, k, (x + y + acc) as u128)
        }
        c.r.v[rd(i)] = out;
        return;
    }
    if matches!(op, 30 | 31) && !bit(i, 23) {
        let w = if bit(i, 22) { 64 } else { 32 };
        for k in 0..size(i) / w {
            put(
                &mut out,
                w,
                k,
                fp::round_checked(c, lane(src, w, k), w, uns, op == 31),
            )
        }
        c.r.v[rd(i)] = out;
        return;
    }
    if matches!(op,12..=15|24..=31) {
        w = if bit(i, 20) {
            16
        } else if bit(i, 22) {
            64
        } else {
            32
        }
    }
    if op == 5 && uns {
        if w == 8 {
            c.r.v[rd(i)] = !src & mask(size(i));
            return;
        }
        if w == 16 {
            w = 8
        } else {
            return c.fail(i);
        }
    }
    for k in 0..width(i, w) / w {
        let a = lane(src, w, k);
        let x = signed(a, w);
        let v = match op {
            0 | 1 => {
                let group = if op == 1 {
                    16
                } else if uns {
                    32
                } else {
                    64
                };
                if w >= group {
                    return c.fail(i);
                }
                lane(src, w, k ^ (group / w - 1))
            }
            3 => sat(
                c,
                number(lane(d, w, k), w, uns) + number(a, w, !uns),
                w,
                uns,
            ) as u128,
            4 => {
                let xu = if !uns && x < 0 { !a & mask(w) } else { a };
                (xu.leading_zeros() - (128 - w) - u32::from(!uns)) as u128
            }
            5 => {
                if uns {
                    (a as u8).reverse_bits() as u128
                } else {
                    a.count_ones() as u128
                }
            }
            7 => sat(c, if uns { -x } else { x.abs() }, w, false) as u128,
            8 => (if uns { x >= 0 } else { x > 0 }) as u128 * mask(w),
            9 => (if uns { x <= 0 } else { x == 0 }) as u128 * mask(w),
            10 => (x < 0) as u128 * mask(w),
            11 => {
                if uns {
                    (-x) as u128
                } else {
                    x.abs() as u128
                }
            }
            12..=15 | 24..=29 | 31 => fp::misc(c, i, op, a, w),
            _ => return c.fail(i),
        };
        put(&mut out, w, k, v)
    }
    c.r.v[rd(i)] = out
}

pub(super) extern "C" fn shift(c: &mut Cpu, i: u32) {
    let imm = (i >> 16) & 127;
    if imm < 8 {
        return c.fail(i);
    }
    let w = 1 << (31 - imm.leading_zeros());
    let l = imm - w;
    let r = 2 * w - imm;
    let op = (i >> 11) & 31;
    let src = c.r.v[rn(i)];
    let d = c.r.v[rd(i)];
    let uns = u(i);
    let mut out = 0;
    if (16..=19).contains(&op) {
        if w > 32 {
            return c.fail(i);
        }
        for k in 0..if scalar(i) { 1 } else { 64 / w } {
            let x = number(lane(src, w * 2, k), w * 2, uns && op >= 18);
            let y = arithmetic_shift(x, r, op & 1 != 0);
            let v = if uns || op >= 18 {
                sat(c, y, w, uns)
            } else {
                y
            };
            put(&mut out, w, k, v as u128)
        }
        return narrow(c, i, out, w);
    }
    if op == 20 {
        if w > 32 {
            return c.fail(i);
        }
        let base = if q(i) { 64 / w } else { 0 };
        for k in 0..64 / w {
            let x = number(lane(src, w, k + base), w, uns);
            put(&mut out, 2 * w, k, (x << l) as u128);
        }
        c.r.v[rd(i)] = out;
        return;
    }
    for k in 0..width(i, w) / w {
        let raw = lane(src, w, k);
        let old = lane(d, w, k);
        let x = number(raw, w, uns);
        let result = match op {
            0 | 2 | 4 | 6 => {
                (arithmetic_shift(x, r, op & 4 != 0) + (if op & 2 != 0 { old as i128 } else { 0 }))
                    as u128
            }
            8 if uns => (old & !(mask(w) >> r)) | (raw >> r),
            10 => (raw << l) | if uns { old & ((1u128 << l) - 1) } else { 0 },
            12 if uns => left(c, signed(raw, w), w, l, true, true) as u128,
            14 => left(c, x, w, l, true, uns) as u128,
            28 if w >= 16 => fp::int_to_fp(c, raw, w, w, uns, r),
            31 if w >= 16 => fp::fp_to_int(c, raw, w, w, uns, 3, r),
            _ => return c.fail(i),
        };
        put(&mut out, w, k, result)
    }
    c.r.v[rd(i)] = out
}

fn dot(c: &mut Cpu, i: u32, b: u128, signed_left: bool, signed_right: bool) {
    let a = c.r.v[rn(i)];
    let prev = c.r.v[rd(i)];
    let mut out = 0;
    for k in 0..size(i) / 32 {
        let mut sum = lane(prev, 32, k) as i128;
        for j in k * 4..k * 4 + 4 {
            sum += number(lane(a, 8, j), 8, !signed_left) * number(lane(b, 8, j), 8, !signed_right)
        }
        put(&mut out, 32, k, sum as u128)
    }
    c.r.v[rd(i)] = out;
}

fn high_mul(c: &mut Cpu, a: i128, b: i128, acc: i128, w: u32, sub: bool, round: bool) -> u128 {
    let p = a * b;
    let v = arithmetic_shift(if sub { -p } else { p }, w - 1, round);
    sat(c, v + acc, w, false) as u128
}

pub(super) extern "C" fn extra(c: &mut Cpu, i: u32) {
    let op = (i >> 11) & 31;
    let b = c.r.v[rm(i)];
    if u(i) && op >= 24 && op <= 30 && op != 29 {
        let rotate = if op < 28 { op - 24 } else { op - 27 };
        let w = bits(i);
        if w < 16 || size(i) < w * 2 {
            return c.fail(i);
        }
        return fp::complex(c, i, b, w, rotate, op >= 28);
    }
    if op == 18 {
        return dot(c, i, b, !u(i), !u(i));
    }
    if op == 19 && !u(i) {
        return dot(c, i, b, false, true);
    }
    let w = bits(i);
    if matches!(op, 16 | 17) && u(i) && matches!(w, 16 | 32) {
        let a = c.r.v[rn(i)];
        let d = c.r.v[rd(i)];
        let mut out = 0;
        for k in 0..width(i, w) / w {
            let x = signed(lane(a, w, k), w);
            let y = signed(lane(b, w, k), w);
            let z = signed(lane(d, w, k), w);
            put(&mut out, w, k, high_mul(c, x, y, z, w, op == 17, true))
        }
        c.r.v[rd(i)] = out;
        return;
    }
    c.fail(i)
}

pub(super) extern "C" fn indexed(c: &mut Cpu, i: u32) {
    let op = (i >> 12) & 15;
    let mut w = bits(i);
    if w == 32 && ((!u(i) && matches!(op, 0 | 4)) || (u(i) && matches!(op, 8 | 12))) {
        let index = (((i >> 11) & 1) << 2) + ((i >> 20) & 3);
        let x = lane(c.r.v[rm(i) & 15], 16, index);
        return fp::fma_long(c, i, splat(x, 16), u(i), op & 4 != 0);
    }
    if u(i) && matches!(op, 1 | 3 | 5 | 7) && !scalar(i) {
        if !matches!(w, 16 | 32) {
            return c.fail(i);
        }
        let k = if w == 16 {
            (((i >> 11) & 1) << 1) + ((i >> 21) & 1)
        } else {
            (i >> 11) & 1
        };
        return fp::complex(
            c,
            i,
            splat(lane(c.r.v[rm(i)], 2 * w, k), 2 * w),
            w,
            op >> 1,
            false,
        );
    }
    let floating = matches!(op, 1 | 5 | 9);
    let uns = u(i);
    if floating && w == 8 {
        w = 16
    }
    let a = c.r.v[rn(i)];
    let d = c.r.v[rd(i)];
    let (m, k) = match w {
        16 => (rm(i) & 15, (((i >> 11) & 1) << 2) + ((i >> 20) & 3)),
        32 => (rm(i), (((i >> 11) & 1) << 1) + ((i >> 21) & 1)),
        64 if !bit(i, 21) => (rm(i), (i >> 11) & 1),
        _ => return c.fail(i),
    };
    let b = lane(c.r.v[m], w, k);
    if op == 14 && w == 32 {
        return dot(c, i, splat(b, 32), !uns, !uns);
    }
    let mut out = 0;
    if floating {
        for j in 0..width(i, w) / w {
            let x = lane(a, w, j);
            let result = if op == 9 {
                fp::arithmetic(c, x, b, w, if uns { 9 } else { 0 })
            } else if !uns {
                fp::multiply_add(
                    c,
                    if op == 5 { x ^ (1u128 << (w - 1)) } else { x },
                    b,
                    lane(d, w, j),
                    w,
                )
            } else {
                return c.fail(i);
            };
            put(&mut out, w, j, result)
        }
    } else if w >= 64 {
        return c.fail(i);
    } else if matches!(op, 2 | 3 | 6 | 7 | 10 | 11) {
        let doubled = op & 1 != 0;
        if doubled && uns {
            return c.fail(i);
        }
        let offset = if q(i) && !scalar(i) { 64 / w } else { 0 };
        for j in 0..if scalar(i) { 1 } else { 64 / w } {
            let x = number(lane(a, w, j + offset), w, uns);
            let y = number(b, w, uns);
            let mut z = if op >= 10 {
                0
            } else {
                number(lane(d, 2 * w, j), 2 * w, uns)
            };
            let p = if doubled {
                sat(c, 2 * x * y, 2 * w, false)
            } else {
                x * y
            };
            z += if matches!(op, 6 | 7) { -p } else { p };
            if doubled {
                z = sat(c, z, 2 * w, false)
            }
            put(&mut out, 2 * w, j, z as u128)
        }
    } else {
        for j in 0..width(i, w) / w {
            let x = signed(lane(a, w, j), w);
            let y = signed(b, w);
            let z = signed(lane(d, w, j), w);
            let value = match op {
                0 if uns => (z + x * y) as u128,
                4 if uns => (z - x * y) as u128,
                8 => (x * y) as u128,
                12 | 13 if !uns => high_mul(c, x, y, 0, w, false, op == 13),
                13 | 15 if uns => high_mul(c, x, y, z, w, op == 15, true),
                _ => return c.fail(i),
            };
            put(&mut out, w, j, value)
        }
    }
    c.r.v[rd(i)] = out;
}
