use crate::{Cpu, Op};

const N: u32 = 1 << 31;
const Z: u32 = 1 << 30;
const C: u32 = 1 << 29;
const V: u32 = 1 << 28;
const NZCV: u32 = N | Z | C | V;

#[inline]
fn rd(i: u32) -> u32 {
    i & 31
}

#[inline]
fn rn(i: u32) -> u32 {
    (i >> 5) & 31
}

#[inline]
fn rm(i: u32) -> u32 {
    (i >> 16) & 31
}

#[inline]
fn bits(i: u32) -> u32 {
    32 << (i >> 31)
}

#[inline]
fn ones(n: u32) -> u64 {
    u64::MAX >> (64 - n)
}

#[inline]
fn sext(value: u64, width: u32) -> u64 {
    let shift = 64 - width;
    (((value << shift) as i64) >> shift) as u64
}

#[inline]
fn nz(value: u64, width: u32) -> u32 {
    let negative = ((value >> (width - 1)) as u32 & 1) << 31;
    negative | ((value == 0) as u32) << 30
}

#[inline]
fn flags(c: &mut Cpu, value: u32) {
    c.r.pstate = (c.r.pstate & !NZCV) | value;
}

#[inline]
pub(crate) fn condition(pstate: u32, cond: u32) -> bool {
    let signed_lt = ((pstate >> 3) ^ pstate) & V != 0;
    let base = match (cond >> 1) & 7 {
        0 => pstate & Z != 0,
        1 => pstate & C != 0,
        2 => pstate & N != 0,
        3 => pstate & V != 0,
        4 => pstate & (C | Z) == C,
        5 => !signed_lt,
        6 => !signed_lt && pstate & Z == 0,
        _ => return true,
    };
    base ^ (cond & 1 != 0)
}

#[inline]
fn arithmetic(c: &mut Cpu, i: u32, lhs: u64, rhs: u64, carry: bool) -> u64 {
    let width = bits(i);
    let mask = ones(width);
    let a = lhs & mask;
    let b = (if i & (1 << 30) != 0 { !rhs } else { rhs }) & mask;
    let result = a.wrapping_add(b).wrapping_add(carry as u64) & mask;
    if i & (1 << 29) != 0 {
        let carry_out = result < a || (carry && result == a);
        let overflow = (!(a ^ b) & (a ^ result)) >> (width - 1);
        flags(
            c,
            nz(result, width) | (carry_out as u32) << 29 | (overflow as u32) << 28,
        );
    }
    result
}

#[inline]
fn shifted(value: u64, kind: u32, count: u32, width: u32) -> u64 {
    let x = value & ones(width);
    match kind {
        0 => x << count,
        1 => x >> count,
        2 => ((sext(x, width) as i64) >> count) as u64,
        _ if width == 32 => (x as u32).rotate_right(count) as u64,
        _ => x.rotate_right(count),
    }
}

#[inline]
fn add_sp(c: &mut Cpu, i: u32, rhs: u64) {
    let value = arithmetic(c, i, c.xsp(rn(i)), rhs, i & (1 << 30) != 0);
    if i & (1 << 29) != 0 {
        c.set(rd(i), value);
    } else {
        c.set_sp(rd(i), value);
    }
}

extern "C" fn pc_relative(c: &mut Cpu, i: u32) {
    let raw = ((i >> 3) & 0x1f_fffc) | ((i >> 29) & 3);
    let offset = sext(raw as u64, 21);
    let value = if i >> 31 != 0 {
        (c.r.pc & !0xfff).wrapping_add(offset << 12)
    } else {
        c.r.pc.wrapping_add(offset)
    };
    c.set(rd(i), value);
}

extern "C" fn add_immediate(c: &mut Cpu, i: u32) {
    let imm = (i >> 10) & 0xfff;
    let shift = ((i >> 22) & 1) * 12;
    add_sp(c, i, (imm << shift) as u64);
}

extern "C" fn add_extended(c: &mut Cpu, i: u32) {
    let width = 8 << ((i >> 13) & 3);
    let source = c.x(rm(i));
    let x = if i & (1 << 15) != 0 {
        sext(source, width)
    } else {
        source & ones(width)
    };
    add_sp(c, i, x << ((i >> 10) & 7));
}

extern "C" fn add_shifted(c: &mut Cpu, i: u32) {
    let rhs = shifted(c.x(rm(i)), (i >> 22) & 3, (i >> 10) & 63, bits(i));
    let value = arithmetic(c, i, c.x(rn(i)), rhs, i & (1 << 30) != 0);
    c.set(rd(i), value);
}

extern "C" fn add_carry(c: &mut Cpu, i: u32) {
    let value = arithmetic(c, i, c.x(rn(i)), c.x(rm(i)), c.r.pstate & C != 0);
    c.set(rd(i), value);
}

extern "C" fn compare_conditional(c: &mut Cpu, i: u32) {
    if condition(c.r.pstate, i >> 12) {
        let rhs = if i & (1 << 11) != 0 {
            rm(i) as u64
        } else {
            c.x(rm(i))
        };
        arithmetic(c, i, c.x(rn(i)), rhs, i & (1 << 30) != 0);
    } else {
        flags(c, i << 28);
    }
}

extern "C" fn select_conditional(c: &mut Cpu, i: u32) {
    let value = if condition(c.r.pstate, i >> 12) {
        c.x(rn(i))
    } else {
        let rhs = c.x(rm(i));
        let transformed = if i & (1 << 30) != 0 { !rhs } else { rhs };
        transformed.wrapping_add(((i >> 10) & 1) as u64)
    };
    c.set(rd(i), value & ones(bits(i)));
}

#[inline]
pub(crate) fn logical_immediate(i: u32) -> Option<u64> {
    let n = (i >> 22) & 1;
    let s = (i >> 10) & 63;
    if n > i >> 31 {
        return None;
    }
    let selector = (n << 6) | (s ^ 63);
    if selector < 2 {
        return None;
    }
    let mut period = 1u32 << (31 - selector.leading_zeros());
    let count = (s & (period - 1)) + 1;
    if count == period {
        return None;
    }
    let mut pattern = ones(count);
    while period < 64 {
        pattern |= pattern << period;
        period *= 2;
    }
    Some(pattern.rotate_right((i >> 16) & 63) & ones(bits(i)))
}

#[inline]
fn logical(c: &mut Cpu, i: u32, rhs: u64, allow_sp: bool) {
    let op = (i >> 29) & 3;
    let lhs = c.x(rn(i));
    let value = match op {
        1 => lhs | rhs,
        2 => lhs ^ rhs,
        _ => lhs & rhs,
    } & ones(bits(i));
    if op == 3 {
        flags(c, nz(value, bits(i)));
    }
    if allow_sp && op != 3 {
        c.set_sp(rd(i), value);
    } else {
        c.set(rd(i), value);
    }
}

extern "C" fn logical_imm(c: &mut Cpu, i: u32) {
    if let Some(mask) = logical_immediate(i) {
        logical(c, i, mask, true);
    } else {
        c.fail(i);
    }
}

extern "C" fn logical_reg(c: &mut Cpu, i: u32) {
    let rhs = shifted(c.x(rm(i)), (i >> 22) & 3, (i >> 10) & 63, bits(i));
    logical(c, i, if i & (1 << 21) != 0 { !rhs } else { rhs }, false);
}

extern "C" fn move_wide(c: &mut Cpu, i: u32) {
    let shift = (i >> 17) & 0x30;
    let value = (((i >> 5) & 0xffff) as u64) << shift;
    let result = match (i >> 29) & 3 {
        0 => !value,
        2 => value,
        _ => (c.x(rd(i)) & !(0xffffu64 << shift)) | value,
    };
    c.set(rd(i), result & ones(bits(i)));
}

extern "C" fn bitfield(c: &mut Cpu, i: u32) {
    let width = bits(i);
    let r = (i >> 16) & 63;
    let s = (i >> 10) & 63;
    let (lsb, low, count) = if s >= r {
        (0, r, s - r + 1)
    } else {
        (width - r, 0, s + 1)
    };
    let source = c.x(rn(i));
    let mask = ones(count) << lsb;
    let part = ((source >> low) << lsb) & mask;
    let result = match (i >> 29) & 3 {
        0 if (source >> s) & 1 != 0 => part | !ones(count + lsb),
        1 => (c.x(rd(i)) & !mask) | part,
        _ => part,
    };
    c.set(rd(i), result & ones(width));
}

extern "C" fn extract(c: &mut Cpu, i: u32) {
    let width = bits(i);
    let shift = (i >> 10) & 63;
    let mut value = (c.x(rm(i)) & ones(width)) >> shift;
    if shift != 0 {
        value |= c.x(rn(i)) << (width - shift);
    }
    c.set(rd(i), value & ones(width));
}

extern "C" fn unary(c: &mut Cpu, i: u32) {
    let width = bits(i);
    let mask = ones(width);
    let value = c.x(rn(i)) & mask;
    let result = match (i >> 10) & 63 {
        0 => value.reverse_bits() >> (64 - width),
        1 => ((value & 0x00ff_00ff_00ff_00ff) << 8) | ((value >> 8) & 0x00ff_00ff_00ff_00ff),
        2 => value.swap_bytes().rotate_left(32),
        3 => value.swap_bytes(),
        4 => (value.leading_zeros() - (64 - width)) as u64,
        5 => {
            let x = sext(value, width);
            (x.leading_zeros().max(x.leading_ones()) - (65 - width)) as u64
        }
        6 => value.trailing_zeros().min(width) as u64,
        7 => value.count_ones() as u64,
        8 => (sext(value, width) as i64).unsigned_abs(),
        _ => {
            c.fail(i);
            return;
        }
    };
    c.set(rd(i), result & mask);
}

extern "C" fn divide(c: &mut Cpu, i: u32) {
    let width = bits(i);
    let mask = ones(width);
    let lhs = c.x(rn(i)) & mask;
    let rhs = c.x(rm(i)) & mask;
    let result = if rhs == 0 {
        0
    } else if i & (1 << 10) == 0 {
        lhs / rhs
    } else {
        (sext(lhs, width) as i64).wrapping_div(sext(rhs, width) as i64) as u64
    };
    c.set(rd(i), result & mask);
}

extern "C" fn variable_shift(c: &mut Cpu, i: u32) {
    let width = bits(i);
    let count = c.x(rm(i)) as u32 & (width - 1);
    let result = shifted(c.x(rn(i)), (i >> 10) & 3, count, width);
    c.set(rd(i), result & ones(width));
}

extern "C" fn minmax(c: &mut Cpu, i: u32) {
    let width = bits(i);
    let mask = ones(width);
    let immediate = i & (1 << 27) == 0;
    let op = if immediate { i >> 18 } else { i >> 10 };
    let unsigned = op & 1 != 0;
    let minimum = op & 2 != 0;
    let a = c.x(rn(i)) & mask;
    let b = if immediate {
        let imm = ((i >> 10) & 255) as u64;
        if unsigned {
            imm
        } else {
            sext(imm, 8) & mask
        }
    } else {
        c.x(rm(i)) & mask
    };
    let sign = if unsigned { 0 } else { 1u64 << (width - 1) };
    let less = (a ^ sign) < (b ^ sign);
    c.set(rd(i), if less == minimum { a } else { b });
}

const fn crc_table(polynomial: u32) -> [u32; 256] {
    let mut table = [0; 256];
    let mut n = 0;
    while n < 256 {
        let mut value = n as u32;
        let mut bit = 0;
        while bit < 8 {
            value = if value & 1 != 0 {
                (value >> 1) ^ polynomial
            } else {
                value >> 1
            };
            bit += 1;
        }
        table[n] = value;
        n += 1;
    }
    table
}

static CRC32: [u32; 256] = crc_table(0xedb8_8320);
static CRC32C: [u32; 256] = crc_table(0x82f6_3b78);

extern "C" fn crc(c: &mut Cpu, i: u32) {
    let table = if i & (1 << 12) != 0 { &CRC32C } else { &CRC32 };
    let mut accumulator = c.x(rn(i)) as u32;
    let mut value = c.x(rm(i));
    for _ in 0..(1 << ((i >> 10) & 3)) {
        accumulator = (accumulator >> 8) ^ table[((accumulator ^ value as u32) & 0xff) as usize];
        value >>= 8;
    }
    c.set(rd(i), accumulator as u64);
}

extern "C" fn multiply(c: &mut Cpu, i: u32) {
    let a = c.x(rn(i));
    let b = c.x(rm(i));
    let product = match (i >> 21) & 7 {
        0 => a.wrapping_mul(b),
        1 => ((a as i32 as i64) * (b as i32 as i64)) as u64,
        2 => {
            c.set(
                rd(i),
                (((a as i64 as i128) * (b as i64 as i128)) >> 64) as u64,
            );
            return;
        }
        5 => (a as u32 as u64) * (b as u32 as u64),
        6 => {
            c.set(rd(i), (((a as u128) * (b as u128)) >> 64) as u64);
            return;
        }
        _ => {
            c.fail(i);
            return;
        }
    };
    let accumulator = c.x((i >> 10) & 31);
    let result = if i & (1 << 15) != 0 {
        accumulator.wrapping_sub(product)
    } else {
        accumulator.wrapping_add(product)
    };
    c.set(rd(i), result & ones(bits(i)));
}

extern "C" fn rotate_flags(c: &mut Cpu, i: u32) {
    let value = c.x(rn(i)).rotate_right((i >> 15) & 63);
    let mask = i << 28;
    c.r.pstate = (c.r.pstate & !mask) | (((value as u32) << 28) & mask);
}

extern "C" fn evaluate_flags(c: &mut Cpu, i: u32) {
    let width = if i & (1 << 14) != 0 { 16 } else { 8 };
    let value = c.x(rn(i));
    let overflow = ((value >> (width - 1)) ^ (value >> width)) & 1;
    flags(
        c,
        nz(value & ones(width), width) | (c.r.pstate & C) | ((overflow as u32) << 28),
    );
}

#[inline]
fn branch(c: &mut Cpu, offset: u32, width: u32, taken: bool) {
    let step = if taken {
        sext(offset as u64, width) << 2
    } else {
        4
    };
    c.r.pc = c.r.pc.wrapping_add(step);
}

extern "C" fn branch_immediate(c: &mut Cpu, i: u32) {
    if i >> 31 != 0 {
        c.r.x[30] = c.r.pc.wrapping_add(4);
    }
    branch(c, i, 26, true);
}

extern "C" fn branch_register(c: &mut Cpu, i: u32) {
    let target = c.x(rn(i));
    if i & (1 << 21) != 0 {
        c.r.x[30] = c.r.pc.wrapping_add(4);
    }
    c.r.pc = target;
}

extern "C" fn branch_conditional(c: &mut Cpu, i: u32) {
    branch(c, i >> 5, 19, condition(c.r.pstate, i));
}

extern "C" fn compare_zero(c: &mut Cpu, i: u32) {
    let zero = (c.x(rd(i)) & ones(bits(i))) == 0;
    branch(c, i >> 5, 19, zero ^ (i & (1 << 24) != 0));
}

extern "C" fn test_bit(c: &mut Cpu, i: u32) {
    let bit = ((i >> 19) & 31) | ((i >> 26) & 32);
    let set = (c.x(rd(i)) >> bit) & 1;
    branch(c, i >> 5, 14, set == ((i >> 24) & 1) as u64);
}

extern "C" fn compare_branch(c: &mut Cpu, i: u32) {
    let immediate = i & (1 << 24) != 0;
    let width = if immediate || i & 0x8000 == 0 {
        bits(i)
    } else {
        8 << ((i >> 14) & 1)
    };
    let mask = ones(width);
    let a = c.x(rd(i)) & mask;
    let b = if immediate {
        ((i >> 15) & 63) as u64
    } else {
        c.x(rm(i)) & mask
    };
    let signed_a = sext(a, width) as i64;
    let signed_b = sext(b, width) as i64;
    let taken = match (i >> 21) & 7 {
        0 => signed_a > signed_b,
        1 if immediate => signed_a < signed_b,
        1 => signed_a >= signed_b,
        2 => a > b,
        3 if immediate => a < b,
        3 => a >= b,
        6 => a == b,
        7 => a != b,
        _ => {
            c.fail(i);
            return;
        }
    };
    branch(c, i >> 5, 9, taken);
}

pub fn decode(i: u32) -> Option<Op> {
    let wide = i >> 31 != 0;
    let n_matches = ((i >> 22) & 1) == (i >> 31);
    let shift_valid = ((i >> 10) & 63) < bits(i);
    match (i >> 25) & 15 {
        8 | 9 => match i & 0x1f80_0000 {
            0x1000_0000 | 0x1080_0000 => Some(pc_relative),
            0x1100_0000 => Some(add_immediate),
            0x1180_0000 if i & 0x7ff0_0000 == 0x11c0_0000 => Some(minmax),
            0x1200_0000 if logical_immediate(i).is_some() => Some(logical_imm),
            0x1280_0000 if (i >> 29) & 3 != 1 && (wide || i & (1 << 22) == 0) => Some(move_wide),
            0x1300_0000
                if n_matches
                    && shift_valid
                    && (wide || i & (1 << 21) == 0)
                    && (i >> 29) & 3 != 3 =>
            {
                Some(bitfield)
            }
            0x1380_0000 if n_matches && shift_valid && i & 0x6020_0000 == 0 => Some(extract),
            _ => None,
        },
        5 => match i & 0x1f00_0000 {
            0x0a00_0000 if shift_valid => Some(logical_reg),
            0x0b00_0000 if i & (1 << 21) == 0 && i & 0x00c0_0000 != 0x00c0_0000 && shift_valid => {
                Some(add_shifted)
            }
            0x0b00_0000 if i & 0x00e0_0000 == 0x0020_0000 && (i >> 10) & 7 <= 4 => {
                Some(add_extended)
            }
            _ => None,
        },
        13 if i & (1 << 24) != 0 => {
            if i & 0x6000_0000 != 0 {
                return None;
            }
            match (i >> 21) & 7 {
                0 => Some(multiply),
                1 | 5 if wide => Some(multiply),
                2 | 6 if wide && i & 0xfc00 == 0x7c00 => Some(multiply),
                _ => None,
            }
        }
        13 => match (i >> 21) & 7 {
            0 if i & 0xfc00 == 0 => Some(add_carry),
            0 if i & 0xffe0_7c10 == 0xba00_0400 => Some(rotate_flags),
            0 if i & 0xffff_bc1f == 0x3a00_080d => Some(evaluate_flags),
            2 if i & 0x2000_0410 == 0x2000_0000 => Some(compare_conditional),
            4 if i & 0x2000_0800 == 0 => Some(select_conditional),
            6 if i & 0x601f_0000 == 0x4000_0000 => match (i >> 10) & 63 {
                3 if !wide => None,
                0..=8 => Some(unary),
                _ => None,
            },
            6 if i & 0x6000_0000 == 0 => match (i >> 10) & 63 {
                2 | 3 => Some(divide),
                8..=11 => Some(variable_shift),
                16..=23 if wide == (((i >> 10) & 3) == 3) => Some(crc),
                24..=27 => Some(minmax),
                _ => None,
            },
            _ => None,
        },
        10 | 11 => match i & 0x7e00_0000 {
            0x1400_0000 | 0x1600_0000 => Some(branch_immediate),
            0x3400_0000 => Some(compare_zero),
            0x3600_0000 => Some(test_bit),
            0x5400_0000 if i >> 24 == 0x54 => Some(branch_conditional),
            0x5600_0000 => match i & 0xffff_fc1f {
                0xd61f_0000 | 0xd63f_0000 | 0xd65f_0000 => Some(branch_register),
                _ => None,
            },
            0x7400_0000 if i & 0x00c0_0000 != 0x0080_0000 => {
                let valid = if i & (1 << 24) != 0 {
                    i & (1 << 14) == 0
                } else {
                    i & 0xc000 == 0 || (!wide && i & 0x8000 != 0)
                };
                if valid {
                    Some(compare_branch)
                } else {
                    None
                }
            }
            _ => None,
        },
        _ => None,
    }
}
#[cfg(test)]
mod tests {
    use super::*;

    fn run(c: &mut Cpu, i: u32) {
        decode(i).unwrap_or_else(|| panic!("ARM64 opcode {i:08x} not recognized"))(c, i);
    }

    #[test]
    fn all_conditions() {
        for state in 0..16 {
            let (n, z, c, v) = (
                state & 8 != 0,
                state & 4 != 0,
                state & 2 != 0,
                state & 1 != 0,
            );
            let expected = [
                z,
                !z,
                c,
                !c,
                n,
                !n,
                v,
                !v,
                c && !z,
                !c || z,
                n == v,
                n != v,
                !z && n == v,
                z || n != v,
                true,
                true,
            ];
            for (code, take) in expected.iter().enumerate() {
                assert_eq!(condition((state << 28) | 0x44, code as u32), *take);
            }
        }
    }

    #[test]
    fn carry_and_signed_overflow_at_both_widths() {
        let mut cpu = Cpu::default();
        let values = [
            0,
            1,
            2,
            0x7fff_ffff,
            0x8000_0000,
            0xffff_ffff,
            i64::MAX as u64,
            1 << 63,
            u64::MAX,
        ];
        for width in [32, 64] {
            let sf = if width == 64 { 1 << 31 } else { 0 };
            let modulo = 1u128 << width;
            let half = (modulo / 2) as i128;
            for a in values {
                for b in values {
                    for carry in [0, 1] {
                        for sub in [false, true] {
                            cpu.r.x[0] = a;
                            cpu.r.x[1] = b;
                            cpu.r.pstate = ((carry as u32) << 29) | 0x45;
                            run(&mut cpu, sf | 0x3a01_0004 | ((sub as u32) << 30));
                            let x = (a as u128 % modulo) as i128;
                            let y = (b as u128 % modulo) as i128;
                            let signed = |v: i128| if v >= half { v - modulo as i128 } else { v };
                            let real = if sub {
                                signed(x) - signed(y) - 1 + carry
                            } else {
                                signed(x) + signed(y) + carry
                            };
                            let unsigned = if sub {
                                x - y - 1 + carry
                            } else {
                                x + y + carry
                            };
                            let result = unsigned.rem_euclid(modulo as i128);
                            let overflow = real < -half || real >= half;
                            let carry_out = if sub {
                                unsigned >= 0
                            } else {
                                unsigned >= modulo as i128
                            };
                            let nzcv = ((result >= half) as u32) << 31
                                | ((result == 0) as u32) << 30
                                | (carry_out as u32) << 29
                                | (overflow as u32) << 28;
                            assert_eq!(cpu.r.x[4], result as u64);
                            assert_eq!(cpu.r.pstate, nzcv | 0x45);
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn sp_and_zero_operands() {
        let mut c = Cpu::default();
        c.r.sp = 0x1000;
        run(&mut c, 0x9140_07ff);
        assert_eq!(c.r.sp, 0x2000);
        run(&mut c, 0x5100_0be0);
        assert_eq!(c.r.x[0], 0x1ffe);
        c.r.x[8] = 0xffff_ffff;
        run(&mut c, 0x8b28_cbe5);
        assert_eq!(c.r.x[5], 0x1ffc);
        run(&mut c, 0xf100_07ff);
        assert_eq!(c.r.pstate, C);
        assert_eq!(c.r.sp, 0x2000);
        run(&mut c, 0xb201_03e5);
        assert_eq!(c.r.x[5], 0x8000_0000_8000_0000);
        run(&mut c, 0x92c2_4682);
        assert_eq!(c.r.x[2], !(0x1234u64 << 32));
        run(&mut c, 0x72aa_cf02);
        assert_eq!(c.r.x[2], 0x5678_ffff);
    }

    #[test]
    fn masks_extracts_and_sign_extension() {
        let mut c = Cpu::default();
        c.r.x[0] = 0x12;
        run(&mut c, 0x9374_1003);
        assert_eq!(c.r.x[3], (-14i64 << 12) as u64);
        c.r.x[3] = u64::MAX;
        run(&mut c, 0xb348_0c03);
        assert_eq!(c.r.x[3], 0xf2ff_ffff_ffff_ffff);
        c.r.x[1] = 0x1234_5678_9abc_def0;
        run(&mut c, 0x93c1_0003);
        assert_eq!(c.r.x[3], c.r.x[1]);
        run(&mut c, 0x1381_2003);
        assert_eq!(c.r.x[3], 0x129a_bcde);
        c.r.x[0] = u64::MAX;
        run(&mut c, 0x1208_9c04);
        assert_eq!(c.r.x[4], 0xff00_ff00);
    }

    #[test]
    fn shifts_division_and_widening_multiply() {
        let mut c = Cpu::default();
        c.r.x[0] = 1 << 63;
        run(&mut c, 0x9ac1_0c05);
        assert_eq!(c.r.x[5], 0);
        c.r.x[1] = u64::MAX;
        run(&mut c, 0x9ac1_0c05);
        assert_eq!(c.r.x[5], 1 << 63);
        c.r.x[0] = 0x8000_0000;
        run(&mut c, 0x1ac1_0c05);
        assert_eq!(c.r.x[5], 0x8000_0000);
        run(&mut c, 0x1ac1_2805);
        assert_eq!(c.r.x[5], 0xffff_ffff);
        c.r.x[0] = u64::MAX;
        run(&mut c, 0x9b41_7c05);
        assert_eq!(c.r.x[5], 0);
        run(&mut c, 0x9bc1_7c05);
        assert_eq!(c.r.x[5], u64::MAX - 1);
        c.r.x[2] = 1;
        run(&mut c, 0x9b21_0805);
        assert_eq!(c.r.x[5], 2);
        c.r.x[1] = 65;
        run(&mut c, 0x1ac1_2005);
        assert_eq!(c.r.x[5], 0xffff_fffe);
    }

    #[test]
    fn branch_pc_and_link_register() {
        let mut c = Cpu::default();
        c.r.pc = 0x1ffc;
        run(&mut c, 0x30ff_ffc0);
        assert_eq!(c.r.x[0], 0x1ff5);
        run(&mut c, 0xf0ff_ffe1);
        assert_eq!(c.r.x[1], 0);
        run(&mut c, 0x9400_0004);
        assert_eq!((c.r.pc, c.r.x[30]), (0x200c, 0x2000));
        run(&mut c, 0xd63f_03c0);
        assert_eq!((c.r.pc, c.r.x[30]), (0x2000, 0x2010));
        run(&mut c, 0xd65f_03c0);
        assert_eq!(c.r.pc, 0x2010);
        run(&mut c, 0x17ff_fffc);
        assert_eq!(c.r.pc, 0x2000);
        c.r.x[0] = 1 << 63;
        run(&mut c, 0x3400_00c0);
        assert_eq!(c.r.pc, 0x2018);
        run(&mut c, 0xb6ff_ff00);
        assert_eq!(c.r.pc, 0x201c);
        c.r.pstate = C;
        run(&mut c, 0x54ff_ffa8);
        assert_eq!(c.r.pc, 0x2010);
        c.r.pstate = Z;
        run(&mut c, 0x54ff_ffa8);
        assert_eq!(c.r.pc, 0x2014);
    }

    #[test]
    fn crc_known_vectors() {
        let mut c = Cpu::default();
        c.r.x[1] = u64::from_le_bytes(*b"12345678");
        c.r.x[2] = u64::from(b'9');
        for (base, tail, expected) in [
            (0x9ac1_4c00, 0x1ac2_4000, 0xcbf4_3926u32),
            (0x9ac1_5c00, 0x1ac2_5000, 0xe306_9283),
        ] {
            c.r.x[0] = 0xffff_ffff;
            run(&mut c, base);
            run(&mut c, tail);
            assert_eq!(!(c.r.x[0] as u32), expected);
        }
    }

    #[test]
    fn reserved_encodings_and_other_families() {
        for word in [
            0,
            0xffff_ffff,
            0x1200_fc00,
            0x52c0_0000,
            0x1300_8000,
            0x1380_8000,
            0x0bc0_0000,
            0x0b20_1400,
            0x1ac0_4c00,
            0x9ac0_4000,
            0x5ac0_0c00,
            0xd400_0001,
            0xd503_201f,
            0x3dc0_0000,
            0xf940_0020,
            0x4e20_8400,
        ] {
            assert!(decode(word).is_none(), "{word:08x}");
        }
    }

    #[test]
    fn all_logical_immediate_patterns() {
        for width in [32, 64] {
            let sf = if width == 64 { 1u32 << 31 } else { 0 };
            let mut count = 0;
            for period in [2, 4, 8, 16, 32, 64] {
                if period > width {
                    continue;
                }
                let n = ((period == 64) as u32) << 22;
                for run in 1..period {
                    let s = ((!(2 * period - 1) & 63) | (run - 1)) << 10;
                    for rotation in 0..64 {
                        let opcode = sf | 0x1200_0000 | n | s | (rotation << 16);
                        let mut expected = 0u64;
                        for bit in 0..width {
                            if (bit + rotation) % period < run {
                                expected |= 1u64 << bit;
                            }
                        }
                        assert_eq!(logical_immediate(opcode), Some(expected), "{opcode:08x}");
                        count += 1;
                    }
                }
            }
            assert_eq!(count, if width == 64 { 7680 } else { 3648 });
        }
    }

    #[test]
    fn register_and_immediate_comparisons() {
        let mut c = Cpu::default();
        c.r.x[0] = u64::MAX;
        c.r.x[1] = 1;
        c.r.pstate = Z;
        run(&mut c, 0xfa41_0009);
        assert_eq!(c.r.pstate, N | C);
        run(&mut c, 0x3a41_0805);
        assert_eq!(c.r.pstate, Z | V);
        run(&mut c, 0x3a41_0805);
        assert_eq!(c.r.pstate, Z | C);
        run(&mut c, 0x9a81_0005);
        assert_eq!(c.r.x[5], u64::MAX);
        c.r.pstate = 0;
        run(&mut c, 0x1a81_0405);
        assert_eq!(c.r.x[5], 2);
        run(&mut c, 0xda81_0005);
        assert_eq!(c.r.x[5], !1u64);
        run(&mut c, 0x5a81_0405);
        assert_eq!(c.r.x[5], 0xffff_ffff);
    }

    #[test]
    fn cssc_and_flag_manipulation() {
        let mut c = Cpu::default();
        c.r.x[1] = (-6i64) as u64;
        run(&mut c, 0x91c3_f420);
        assert_eq!(c.r.x[0], (-3i64) as u64);
        run(&mut c, 0x11c4_8420);
        assert_eq!(c.r.x[0], 0xffff_fffa);
        run(&mut c, 0x11c8_3c20);
        assert_eq!(c.r.x[0], 0xffff_fffa);
        run(&mut c, 0x91cc_8420);
        assert_eq!(c.r.x[0], 33);
        run(&mut c, 0xdac0_1c20);
        assert_eq!(c.r.x[0], 62);
        c.r.x[3] = 0x80;
        run(&mut c, 0x5ac0_1862);
        assert_eq!(c.r.x[2], 7);
        c.r.x[6] = 0x8000_0000_0000_0000;
        run(&mut c, 0xdac0_20c5);
        assert_eq!(c.r.x[5], c.r.x[6]);
        c.r.pstate = C;
        run(&mut c, 0x3a00_086d);
        assert_eq!(c.r.pstate, N | C | V);
        c.r.x[5] = 4 << 31;
        run(&mut c, 0xba0f_84a6);
        assert_eq!(c.r.pstate, N | Z | V);
    }

    #[test]
    fn compare_branches_preserve_flags() {
        let mut c = Cpu::default();
        c.r.pc = 100;
        c.r.pstate = Z | N;
        c.r.x[1] = 3;
        c.r.x[2] = 2;
        run(&mut c, 0xf402_0061);
        assert_eq!(c.r.pc, 112);
        c.r.x[2] = 0x80;
        c.r.x[3] = 0x7f;
        run(&mut c, 0x7403_8042);
        assert_eq!(c.r.pc, 116);
        run(&mut c, 0x7443_c042);
        assert_eq!(c.r.pc, 124);
        run(&mut c, 0xf523_bfc1);
        assert_eq!(c.r.pc, 116);
        assert_eq!(c.r.pstate, Z | N);
    }
}
