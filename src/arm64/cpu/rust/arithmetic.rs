use super::{Emitter, Registers, PC, SP};
use crate::integer;
use std::mem::offset_of;

const PSTATE: u32 = offset_of!(Registers, pstate) as u32;
const EQ: u8 = 4;
const NE: u8 = 5;

impl Emitter {
    fn width_prefix(&mut self, wide: bool) {
        if wide {
            self.bytes(&[0x48]);
        }
    }

    fn load_rhs(&mut self, index: u32, wide: bool) {
        if index == 31 {
            self.bytes(&[0x31, 0xc9]);
        } else {
            self.width_prefix(wide);
            self.bytes(&[0x8b, 0x8b]);
            self.reg_offset(index * 8);
        }
    }

    fn write_nzcv(&mut self, carry: Option<bool>) {
        self.bytes(&[0x0f, 0x98, 0xc0, 0x0f, 0x94, 0xc1]);
        if let Some(invert) = carry {
            self.bytes(&[0x0f, 0x92 + invert as u8, 0xc2, 0x41, 0x0f, 0x90, 0xc0]);
        }
        self.bytes(&[0xc1, 0xe0, 31, 0xc1, 0xe1, 30, 0x09, 0xc8]);
        if carry.is_some() {
            self.bytes(&[
                0xc1, 0xe2, 29, 0x41, 0xc1, 0xe0, 28, 0x44, 0x09, 0xc2, 0x09, 0xd0,
            ]);
        }
        self.bytes(&[0x8b, 0x8b]);
        self.dword(PSTATE);
        self.bytes(&[0x81, 0xe1]);
        self.dword(0x0fff_ffff);
        self.bytes(&[0x09, 0xc8, 0x89, 0x83]);
        self.dword(PSTATE);
    }

    fn condition_code(&mut self, cond: u32) -> u8 {
        let cc = match cond >> 1 {
            0..=3 => {
                let bit = [0x40, 0x20, 0x80, 0x10][(cond >> 1) as usize];
                self.bytes(&[0xf6, 0x83]);
                self.dword(PSTATE + 3);
                self.bytes(&[bit]);
                NE
            }
            4 => {
                self.bytes(&[0x8b, 0x83]);
                self.dword(PSTATE);
                self.bytes(&[0x25]);
                self.dword(0x6000_0000);
                self.bytes(&[0x3d]);
                self.dword(0x2000_0000);
                EQ
            }
            _ => {
                self.bytes(&[0x8b, 0x83]);
                self.dword(PSTATE);
                self.bytes(&[0x89, 0xc1, 0xc1, 0xe1, 3, 0x81, 0xe1]);
                self.dword(0x8000_0000);
                self.bytes(&[0x31, 0xc8, 0xa9]);
                self.dword(if cond >> 1 == 6 {
                    0xc000_0000
                } else {
                    0x8000_0000
                });
                EQ
            }
        };
        cc ^ (cond as u8 & 1)
    }

    fn branch_choice(&mut self, pc: u64, displacement: i32, cc: u8) {
        self.mov_imm(pc.wrapping_add(4));
        self.bytes(&[0x48, 0x8d, 0x88]);
        self.dword(displacement.wrapping_sub(4) as u32);
        self.bytes(&[0x48, 0x0f, 0x40 | cc, 0xc1]);
        self.store(PC);
    }

    fn integer_branch(&mut self, pc: u64, i: u32) -> bool {
        if i >> 24 == 0x54 {
            let delta = ((i << 8) as i32 >> 13) << 2;
            let cond = i & 15;
            if cond >= 14 {
                self.mov_imm(pc.wrapping_add_signed(delta as i64));
                self.store(PC);
            } else {
                let cc = self.condition_code(cond);
                self.branch_choice(pc, delta, cc);
            }
            return true;
        }
        if i & 0x7c00_0000 != 0x3400_0000 {
            return false;
        }
        let reg = i & 31;
        let nonzero = (i >> 24) & 1 != 0;
        let test_bit = i & (1 << 25) != 0;
        let delta = if test_bit {
            ((i << 13) as i32 >> 18) << 2
        } else {
            ((i << 8) as i32 >> 13) << 2
        };
        if reg == 31 {
            self.mov_imm(pc.wrapping_add_signed(if nonzero { 4 } else { delta as i64 }));
            self.store(PC);
            return true;
        }
        if test_bit {
            let bit = ((i >> 19) & 31) | ((i >> 26) & 32);
            self.bytes(&[0xf6, 0x83]);
            self.reg_offset(reg * 8 + bit / 8);
            self.bytes(&[1 << (bit & 7)]);
        } else {
            self.width_prefix(i >> 31 != 0);
            self.bytes(&[0x83, 0xbb]);
            self.reg_offset(reg * 8);
            self.bytes(&[0]);
        }
        self.branch_choice(pc, delta, if nonzero { NE } else { EQ });
        true
    }

    fn mask_op(&mut self, i: u32, wide: bool, d: u32, n: u32) -> bool {
        let Some(mask) = integer::logical_immediate(i) else {
            return false;
        };
        let opcode = (i >> 29) & 3;
        self.load(n, wide, false);
        if !wide || (mask as i32 as i64) as u64 == mask {
            self.width_prefix(wide);
            self.bytes(&[[0x25, 0x0d, 0x35, 0x25][opcode as usize]]);
            self.dword(mask as u32);
        } else {
            self.bytes(&[0x48, 0xb9]);
            self.bytes(&mask.to_le_bytes());
            self.bytes(&[0x48, [0x21, 0x09, 0x31, 0x21][opcode as usize], 0xc8]);
        }
        if d != 31 {
            self.store(d * 8);
        } else if opcode != 3 {
            self.store(SP);
        }
        if opcode == 3 {
            self.write_nzcv(None);
        }
        true
    }

    fn extract_bits(&mut self, i: u32, wide: bool, d: u32, n: u32) -> bool {
        let width = if wide { 64 } else { 32 };
        let r = (i >> 16) & 63;
        let s = (i >> 10) & 63;
        let op = (i >> 29) & 3;
        if (op != 0 && op != 2) || r >= width || s >= width || ((i >> 22) & 1) != wide as u32 {
            return false;
        }
        let left = width - s - 1;
        let right = (left + r) & (width - 1);
        self.load(n, wide, false);
        if left != 0 {
            self.width_prefix(wide);
            self.bytes(&[0xc1, 0xe0, left as u8]);
        }
        if right != 0 {
            self.width_prefix(wide);
            self.bytes(&[0xc1, if op == 0 { 0xf8 } else { 0xe8 }, right as u8]);
        }
        if d != 31 {
            self.store(d * 8);
        }
        true
    }

    pub(super) fn flush_nzcv(&mut self) {
        if let Some(subtract) = self.pending_nzcv.take() {
            self.write_nzcv(Some(subtract));
        }
    }

    fn consume_nzcv(&mut self, pc: u64, i: u32) -> bool {
        let Some(subtract) = self.pending_nzcv.take() else {
            return false;
        };
        let cond = i & 15;
        let fused = i >> 24 == 0x54 && cond < 14;
        if fused {
            let flip = !subtract && cond >> 1 == 4;
            let cc =
                [EQ, 2 + subtract as u8, 8, 0, 7, 13, 15][(cond >> 1) as usize] ^ (cond as u8 & 1);
            let delta = ((i << 8) as i32 >> 13) << 2;
            if flip {
                self.bytes(&[0xf5]);
            }
            self.branch_choice(pc, delta, cc);
            if flip {
                self.bytes(&[0xf5]);
            }
        }
        self.write_nzcv(Some(subtract));
        fused
    }

    fn conditional_select(&mut self, i: u32, wide: bool, d: u32, n: u32, m: u32) {
        let cond = i >> 12 & 15;
        if d == 31 {
            return;
        }
        if cond >= 14 {
            self.load(n, wide, false);
        } else {
            self.load(m, wide, false);
            if i >> 30 & 1 != 0 {
                self.width_prefix(wide);
                self.bytes(&[0xf7, 0xd0]);
            }
            if i >> 10 & 1 != 0 {
                self.width_prefix(wide);
                self.bytes(&[0xff, 0xc0]);
            }
            self.bytes(&[0x49, 0x89, 0xc0]);
            let cc = self.condition_code(cond);
            if n == 31 {
                self.mov_imm(0);
            } else {
                self.load(n, wide, false);
            }
            self.bytes(&[0x49, 0x0f, 0x40 | (cc ^ 1), 0xc0]);
        }
        self.store(d * 8);
    }

    fn multiply_add(&mut self, i: u32, wide: bool, d: u32, n: u32, m: u32) {
        if d == 31 {
            return;
        }
        let addend = i >> 10 & 31;
        if n == 31 || m == 31 {
            self.load(addend, wide, false);
        } else {
            self.load(n, wide, false);
            self.width_prefix(wide);
            self.bytes(&[0x0f, 0xaf, 0x83]);
            self.reg_offset(m * 8);
            if i >> 15 & 1 != 0 {
                self.width_prefix(wide);
                self.bytes(&[0xf7, 0xd8]);
            }
            if addend != 31 {
                self.width_prefix(wide);
                self.bytes(&[0x03, 0x83]);
                self.reg_offset(addend * 8);
            }
        }
        self.store(d * 8);
    }

    fn one_source(&mut self, opcode: u32, wide: bool, n: u32, d: u32) -> bool {
        if !matches!(opcode, 1..=4 | 6 | 7)
            || (opcode == 3 && !wide)
            || (opcode == 7 && !std::is_x86_feature_detected!("popcnt"))
        {
            return false;
        }
        if d == 31 {
            return true;
        }
        self.load(n, wide, false);
        match opcode {
            1 => {
                self.width_prefix(wide);
                self.bytes(&[0x89, 0xc1]);
                self.width_prefix(wide);
                self.bytes(&[0xc1, 0xe9, 8]);
                if wide {
                    self.bytes(&[0x48, 0xba]);
                    self.bytes(&0x00ff_00ff_00ff_00ffu64.to_le_bytes());
                    self.bytes(&[0x48, 0x21, 0xd0, 0x48, 0x21, 0xd1]);
                } else {
                    self.bytes(&[0x25]);
                    self.dword(0x00ff_00ff);
                    self.bytes(&[0x81, 0xe1]);
                    self.dword(0x00ff_00ff);
                }
                self.width_prefix(wide);
                self.bytes(&[0xc1, 0xe0, 8]);
                self.width_prefix(wide);
                self.bytes(&[0x09, 0xc8]);
            }
            2 | 3 => {
                self.width_prefix(wide);
                self.bytes(&[0x0f, 0xc8]);
                if wide && opcode == 2 {
                    self.bytes(&[0x48, 0xc1, 0xc8, 32]);
                }
            }
            4 if !std::is_x86_feature_detected!("lzcnt") => {
                self.bytes(&[0xb9]);
                self.dword(u32::MAX);
                self.width_prefix(wide);
                self.bytes(&[0x0f, 0xbd, 0xc0, 0x0f, 0x44, 0xc1, 0xb9]);
                self.dword(if wide { 63 } else { 31 });
                self.bytes(&[0x29, 0xc1, 0x89, 0xc8]);
            }
            6 if !std::is_x86_feature_detected!("bmi1") => {
                self.bytes(&[0xb9]);
                self.dword(if wide { 64 } else { 32 });
                self.width_prefix(wide);
                self.bytes(&[0x0f, 0xbc, 0xc0, 0x0f, 0x44, 0xc1]);
            }
            _ => {
                self.bytes(&[0xf3]);
                self.width_prefix(wide);
                self.bytes(&[
                    0x0f,
                    match opcode {
                        4 => 0xbd,
                        6 => 0xbc,
                        _ => 0xb8,
                    },
                    0xc0,
                ]);
            }
        }
        self.store(d * 8);
        true
    }

    fn extended_arithmetic(&mut self, i: u32, wide: bool, d: u32, n: u32, m: u32) {
        let extension = i >> 13 & 7;
        let shift = i >> 10 & 7;
        let subtract = i >> 30 & 1 != 0;
        let flags = i >> 29 & 1 != 0;
        self.load(n, wide, true);
        if m == 31 {
            self.bytes(&[0x31, 0xc9]);
        } else {
            match extension {
                0 | 1 => self.bytes(&[0x0f, 0xb6 + (extension as u8), 0x8b]),
                4 | 5 => {
                    self.width_prefix(wide);
                    self.bytes(&[0x0f, 0xbe + ((extension - 4) as u8), 0x8b]);
                }
                6 if wide => self.bytes(&[0x48, 0x63, 0x8b]),
                _ => {
                    self.width_prefix(wide && extension & 3 == 3);
                    self.bytes(&[0x8b, 0x8b]);
                }
            }
            self.reg_offset(m * 8);
            if shift > 0 {
                self.width_prefix(wide);
                self.bytes(&[0xc1, 0xe1, shift as u8]);
            }
        }
        self.width_prefix(wide);
        self.bytes(&[if subtract { 0x29 } else { 0x01 }, 0xc8]);
        if d != 31 {
            self.store(d * 8);
        } else if !flags {
            self.store(SP);
        }
        if flags {
            self.pending_nzcv = Some(subtract);
        }
    }

    pub(super) fn arithmetic(&mut self, pc: u64, i: u32) -> bool {
        if self.consume_nzcv(pc, i) {
            return true;
        }
        let d = i & 31;
        let n = (i >> 5) & 31;
        let m = (i >> 16) & 31;
        let wide = i >> 31 != 0;
        let subtract = i & (1 << 30) != 0;
        let flags = i & (1 << 29) != 0;

        if i & 0x7fff_0000 == 0x5ac0_0000 {
            return self.one_source(i >> 10 & 63, wide, n, d);
        }
        if i & 0x1fe0_0000 == 0x0b20_0000 && i >> 10 & 7 <= 4 {
            self.extended_arithmetic(i, wide, d, n, m);
            return true;
        }
        if i & 0x7fa0_0000 == 0x1380_0000 && (i >> 22 & 1) == (i >> 31) {
            let shift = i >> 10 & 63;
            if !wide && shift >= 32 {
                return false;
            }
            if d == 31 {
                return true;
            }
            self.load(m, wide, false);
            if shift != 0 {
                if m == n {
                    self.width_prefix(wide);
                    self.bytes(&[0xc1, 0xc8, shift as u8]);
                } else {
                    self.load_rhs(n, wide);
                    self.width_prefix(wide);
                    self.bytes(&[0x0f, 0xac, 0xc8, shift as u8]);
                }
            }
            self.store(d * 8);
            return true;
        }
        if i & 0x3fe0_0800 == 0x1a80_0000 {
            self.conditional_select(i, wide, d, n, m);
            return true;
        }
        if i & 0x7fe0_0000 == 0x1b00_0000 {
            self.multiply_add(i, wide, d, n, m);
            return true;
        }
        if i & 0x7f80_0000 == 0x7280_0000 && (wide || i & (1 << 22) == 0) {
            if d != 31 {
                self.bytes(&[0x66, 0xc7, 0x83]);
                self.reg_offset(d * 8 + ((i >> 21) & 3) * 2);
                self.bytes(&((i >> 5) as u16).to_le_bytes());
                if !wide {
                    self.bytes(&[0xc7, 0x83]);
                    self.reg_offset(d * 8 + 4);
                    self.dword(0);
                }
            }
            return true;
        }
        if i & 0x1c00_0000 == 0x1400_0000 {
            return self.integer_branch(pc, i);
        }
        if i & 0x3f80_0000 == 0x3100_0000 {
            let imm = (i >> 10 & 4095) << if i & (1 << 22) == 0 { 0 } else { 12 };
            self.load(n, wide, true);
            self.width_prefix(wide);
            if imm < 128 {
                self.bytes(&[0x83, if subtract { 0xe8 } else { 0xc0 }, imm as u8]);
            } else {
                self.bytes(&[if subtract { 0x2d } else { 0x05 }]);
                self.dword(imm);
            }
            if d != 31 {
                self.store(d * 8);
            }
            self.pending_nzcv = Some(subtract);
            return true;
        }
        if i & 0x1f80_0000 == 0x1200_0000 {
            return self.mask_op(i, wide, d, n);
        }
        if i & 0x1f80_0000 == 0x1300_0000 {
            return self.extract_bits(i, wide, d, n);
        }
        if i & 0x7fe0_f000 == 0x1ac0_2000 {
            self.load(n, wide, false);
            self.load_rhs(m, false);
            self.width_prefix(wide);
            self.bytes(&[0xd3, [0xe0, 0xe8, 0xf8, 0xc8][((i >> 10) & 3) as usize]]);
            if d != 31 {
                self.store(d * 8);
            }
            return true;
        }

        let add = i & 0x1f20_0000 == 0x0b00_0000;
        let logical = i & 0x1f00_0000 == 0x0a00_0000;
        if !add && !logical {
            return false;
        }
        let shift = (i >> 10) & 63;
        let direction = (i >> 22) & 3;
        let invert = logical && i & (1 << 21) != 0;
        let op = (i >> 29) & 3;
        if (!wide && shift >= 32) || (add && direction == 3) {
            return false;
        }
        if shift == 0 && !invert && (if add { !flags } else { op != 3 }) {
            return false;
        }

        self.load(n, wide, false);
        let opcode = if add {
            if subtract {
                0x2b
            } else {
                0x03
            }
        } else {
            [0x23, 0x0b, 0x33, 0x23][op as usize]
        };
        if shift == 0 && !invert && m != 31 {
            self.width_prefix(wide);
            self.bytes(&[opcode, 0x83]);
            self.reg_offset(m * 8);
        } else {
            self.load_rhs(m, wide);
            if shift != 0 {
                self.width_prefix(wide);
                self.bytes(&[
                    0xc1,
                    [0xe1, 0xe9, 0xf9, 0xc9][direction as usize],
                    shift as u8,
                ]);
            }
            if invert {
                self.width_prefix(wide);
                self.bytes(&[0xf7, 0xd1]);
            }
            self.width_prefix(wide);
            self.bytes(&[opcode, 0xc1]);
        }
        if d != 31 {
            self.store(d * 8);
        }
        if add && flags {
            self.pending_nzcv = Some(subtract);
        } else if logical && op == 3 {
            self.write_nzcv(None);
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{cache, Cpu};

    #[test]
    fn scalar_fast_paths_match_arm_semantics() {
        let mut instructions = vec![];
        for sf in [0, 1u32 << 31] {
            for opcode in [1, 2, 3, 4, 6, 7] {
                if sf == 0 && opcode == 3 {
                    continue;
                }
                instructions.push(sf | 0x5ac0_0000 | opcode << 10);
            }
            for shift in 0..if sf != 0 { 64 } else { 32 } {
                instructions.push(sf | 0x1380_0000 | (sf >> 9) | shift << 10);
            }
            for variant in 0..4 {
                for extension in 0..8 {
                    for shift in 0..5 {
                        instructions
                            .push(sf | 0x0b20_0000 | variant << 29 | extension << 13 | shift << 10);
                    }
                }
            }
        }
        let mut code = Vec::new();
        for base in instructions {
            for (d, n, m) in [
                (0, 1, 2),
                (1, 1, 2),
                (2, 1, 2),
                (0, 2, 2),
                (31, 31, 0),
                (15, 16, 31),
                (31, 31, 31),
            ] {
                let i = base
                    | d
                    | n << 5
                    | if base & 0x7fff_0000 == 0x5ac0_0000 {
                        0
                    } else {
                        m << 16
                    };
                code.push([i, 0xd65f_03c0]);
            }
        }
        let _guard = cache::TEST_EXECUTION.lock().unwrap();
        let cache = cache::current().unwrap();
        let mut hot = cache::Hot::new();
        let mut seed = 0x179c37a4ce553b15u64;
        for row in &code {
            let i = row[0];
            let pc = row.as_ptr() as u64;
            let block = hot.get(&cache, pc).ok().unwrap();
            for input in [0, 1, u64::MAX, 1 << 63, 1 << 31, 0x0080ff00, seed] {
                let mut state = Cpu::default();
                state.r.pc = pc;
                state.r.sp = 0xffff_ffff_0000_0200;
                state.r.pstate = 0x106789ab;
                seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1);
                state.r.x.fill(seed);
                state.set(i >> 5 & 31, input);
                state.r.x[30] = 0x10000;
                let mut expected = Cpu {
                    r: state.r,
                    ..Cpu::default()
                };
                integer::decode(i).unwrap()(&mut expected, i);
                unsafe {
                    hot.run(block, &mut state, 0x10000, 1);
                }
                assert_eq!(state.r.x, expected.r.x, "{i:08x}");
                assert_eq!(state.r.sp, expected.r.sp, "{i:08x}");
                assert_eq!(state.r.pstate, expected.r.pstate, "{i:08x}");
                assert_eq!(state.stop, 0);
            }
        }
        cache::invalidate(code.as_ptr() as u64, code.len() * 8);
    }
}
