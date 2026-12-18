#[path = "arithmetic.rs"]
mod arithmetic;

use crate::{cache::Error, integer, memory, simd, system, Cpu, Op, Registers};
use std::mem::offset_of;

extern "C" {
    fn arm_read(addr: u64, out: *mut u128, bytes: u32) -> bool;
}

const PC: u32 = offset_of!(Registers, pc) as u32;
const SP: u32 = offset_of!(Registers, sp) as u32;
const STOP: u32 = offset_of!(Cpu, stop) as u32;

#[derive(Default)]
pub struct Emitter {
    code: Vec<u8>,
    exits: Vec<usize>,
    pending: u32,
    pub(crate) chain_id: u64,
    pending_nzcv: Option<bool>,
}

fn branch(i: u32) -> bool {
    matches!(i >> 24, 0x54 | 0xd6 | 0xd7)
        || i & 0x7c00_0000 == 0x1400_0000
        || i & 0x7c00_0000 == 0x3400_0000
        || i & 0x7e00_0000 == 0x7400_0000
}

extern "C" fn unsupported(cpu: &mut Cpu, i: u32) {
    cpu.fail(i);
}

fn decode(i: u32) -> Op {
    match (i >> 25) & 15 {
        4 | 6 | 12 | 14 => memory::decode(i),
        7 | 15 => simd::decode(i),
        10 if i >> 24 == 0xd4 || i >> 24 == 0xd5 => system::decode(i),
        _ => integer::decode(i),
    }
    .unwrap_or(unsupported)
}

impl Emitter {
    fn bytes(&mut self, value: &[u8]) {
        self.code.extend_from_slice(value);
    }
    fn dword(&mut self, value: u32) {
        self.bytes(&value.to_le_bytes());
    }
    fn mov_imm(&mut self, value: u64) {
        if value <= u32::MAX as u64 {
            self.bytes(&[0xb8]);
            self.dword(value as u32);
        } else {
            self.bytes(&[0x48, 0xb8]);
            self.bytes(&value.to_le_bytes());
        }
    }
    fn store(&mut self, offset: u32) {
        self.bytes(&[0x48, 0x89, 0x83]);
        self.dword(offset);
    }
    fn load(&mut self, index: u32, wide: bool, sp: bool) {
        if index == 31 && !sp {
            self.bytes(&[0x31, 0xc0]);
            return;
        }
        if wide {
            self.bytes(&[0x48]);
        }
        self.bytes(&[0x8b, 0x83]);
        self.dword(if index == 31 { SP } else { index * 8 });
    }
    fn advance(&mut self) {
        if self.pending == 0 {
            return;
        }
        self.bytes(&[0x48, 0x81, 0x83]);
        self.dword(PC);
        self.dword(self.pending);
        self.pending = 0;
    }
    fn helper(&mut self, op: Op, i: u32) {
        self.advance();
        self.bytes(&[0x48, 0x89, 0xd9, 0xba]);
        self.dword(i);
        self.mov_imm(op as usize as u64);
        self.bytes(&[0xff, 0xd0]);
        self.bytes(&[0x83, 0xbb]);
        self.dword(STOP);
        self.bytes(&[0, 0x0f, 0x85]);
        self.exits.push(self.code.len());
        self.dword(0);
    }
    fn direct(&mut self, pc: u64, i: u32) -> bool {
        if self.arithmetic(pc, i) {
            return true;
        }
        let d = i & 31;
        let n = i >> 5 & 31;
        let m = i >> 16 & 31;
        let wide = i >> 31 != 0;
        if i == 0xd503201f {
            return true;
        }
        if i & 0x7c00_0000 == 0x1400_0000 {
            if wide {
                self.mov_imm(pc.wrapping_add(4));
                self.store(30 * 8);
            }
            let target = pc.wrapping_add_signed(((i << 6) as i32 >> 4) as i64);
            self.mov_imm(target);
            self.store(PC);
            return true;
        }
        if matches!(i & 0xffff_fc1f, 0xd61f_0000 | 0xd65f_0000 | 0xd63f_0000) {
            self.load(n, true, false);
            self.store(PC);
            if i & 0xffff_fc1f == 0xd63f_0000 {
                self.mov_imm(pc.wrapping_add(4));
                self.store(30 * 8);
            }
            return true;
        }
        if i & 0x1f00_0000 == 0x1000_0000 {
            let imm = ((i >> 5 & 0x7ffff) << 2) | (i >> 29 & 3);
            let rel = ((imm << 11) as i32 >> 11) as i64;
            let value = if wide {
                (pc & !4095).wrapping_add_signed(rel << 12)
            } else {
                pc.wrapping_add_signed(rel)
            };
            self.mov_imm(value);
        } else if i & 0x3f80_0000 == 0x1100_0000 {
            self.load(n, wide, true);
            if wide {
                self.bytes(&[0x48]);
            }
            self.bytes(&[if i & (1 << 30) == 0 { 0x05 } else { 0x2d }]);
            self.dword((i >> 10 & 4095) << if i & (1 << 22) == 0 { 0 } else { 12 });
            self.store(if d == 31 { SP } else { d * 8 });
            return true;
        } else if i & 0x7fe0_ffe0 == 0x2a00_03e0 {
            self.load(m, wide, false);
        } else if matches!(
            i & 0x7fe0_fc00,
            0x0b00_0000 | 0x4b00_0000 | 0x0a00_0000 | 0x2a00_0000 | 0x4a00_0000
        ) && m != 31
        {
            self.load(n, wide, false);
            if wide {
                self.bytes(&[0x48]);
            }
            let op = match i & 0x7f00_0000 {
                0x0b00_0000 => 0x03,
                0x4b00_0000 => 0x2b,
                0x0a00_0000 => 0x23,
                0x2a00_0000 => 0x0b,
                _ => 0x33,
            };
            self.bytes(&[op, 0x83]);
            self.dword(m * 8);
        } else if i & 0x3f80_0000 == 0x1280_0000 && (wide || i & (1 << 22) == 0) {
            let imm = ((i >> 5 & 65535) as u64) << ((i >> 21 & 3) * 16);
            let value = if i & (1 << 30) == 0 { !imm } else { imm };
            self.mov_imm(if wide { value } else { value & u32::MAX as u64 });
        } else {
            return false;
        }
        if d != 31 {
            self.store(d * 8);
        }
        true
    }
    fn exit_mismatch(&mut self) {
        self.bytes(&[0x0f, 0x85]);
        self.exits.push(self.code.len());
        self.dword(0);
    }
    fn repeat(&mut self, body: usize, start: u64, pc: u64, i: u32) {
        if self.chain_id == 0
            || self.chain_id > i32::MAX as u64
            || pc == start
            || !self.exits.is_empty()
        {
            return;
        }
        let offset = if i & 0x7e00_0000 == 0x3600_0000 {
            ((i << 13) as i32 >> 18) << 2
        } else if i & 0x7e00_0000 == 0x3400_0000 || i >> 24 == 0x54 {
            ((i << 8) as i32 >> 13) << 2
        } else {
            return;
        };
        if pc.wrapping_add_signed(offset as i64) != start {
            return;
        }
        self.code.splice(body..body, [0x41, 0xba, 32, 0, 0, 0]);
        self.mov_imm(start);
        self.bytes(&[0x48, 0x39, 0x83]);
        self.dword(PC);
        self.exit_mismatch();
        self.mov_imm(crate::cache::GENERATION.as_ptr() as u64);
        self.bytes(&[0x48, 0x81, 0x38]);
        self.dword(self.chain_id as u32);
        self.exit_mismatch();
        self.mov_imm(crate::STOP.as_ptr() as u64);
        self.bytes(&[0x48, 0x8b, 0x00, 0x48, 0x39, 0x83]);
        self.dword(offset_of!(Cpu, epoch) as u32);
        self.exit_mismatch();
        self.bytes(&[0x41, 0xff, 0xca, 0x0f, 0x85]);
        self.dword((body + 6).wrapping_sub(self.code.len() + 4) as u32);
    }
    pub fn translate(&mut self, start: u64) -> Result<&[u8], Error> {
        self.code.clear();
        self.exits.clear();
        self.pending = 0;
        self.pending_nzcv = None;
        self.bytes(&[0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xcb]);
        let body = self.code.len();
        for offset in 0..64 {
            let pc = start.wrapping_add(offset * 4);
            let mut word = 0u128;
            if !unsafe { arm_read(pc, &mut word, 4) } {
                if offset == 0 {
                    return Err(Error::Fault);
                }
                break;
            }
            let i = word as u32;
            if !self.direct(pc, i) {
                self.helper(decode(i), i);
            }
            if branch(i) {
                self.pending = 0;
                self.flush_nzcv();
                self.repeat(body, start, pc, i);
                break;
            }
            self.pending += 4;
            if matches!(i >> 24, 0xd4 | 0xd5) {
                break;
            }
        }
        self.flush_nzcv();
        self.advance();
        let end = self.code.len();
        self.bytes(&[0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3]);
        for &at in &self.exits {
            self.code[at..at + 4].copy_from_slice(&((end - at - 4) as u32).to_le_bytes());
        }
        Ok(&self.code)
    }
}
