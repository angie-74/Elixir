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
            self.dword(index * 8);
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
            self.dword(reg * 8 + bit / 8);
            self.bytes(&[1 << (bit & 7)]);
        } else {
            self.width_prefix(i >> 31 != 0);
            self.bytes(&[0x83, 0xbb]);
            self.dword(reg * 8);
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
            self.dword(m * 8);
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
