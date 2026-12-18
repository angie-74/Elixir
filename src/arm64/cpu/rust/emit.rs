#[path = "arithmetic.rs"]
mod arithmetic;
#[path = "packed.rs"]
mod packed;
#[path = "transfer.rs"]
mod transfer;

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
    fallbacks: Vec<usize>,
    pending: u32,
    last_rax: Option<(usize, u32)>,
    pub(crate) chain_id: u64,
    pending_nzcv: Option<bool>,
}

fn branch(i: u32) -> bool {
    i & 0xffe0_001f == 0xd400_0001
        || matches!(i >> 24, 0x54 | 0xd6 | 0xd7)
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
    fn reg_offset(&mut self, offset: u32) {
        if offset >= 128 {
            self.dword(offset);
            return;
        }
        let mode = self.code.last_mut().unwrap();
        debug_assert_eq!(*mode & 0xc7, 0x83);
        if offset == 0 {
            *mode ^= 0x80;
        } else {
            *mode ^= 0xc0;
            self.code.push(offset as u8);
        }
    }
    fn store(&mut self, offset: u32) {
        self.bytes(&[0x48, 0x89, 0x83]);
        self.reg_offset(offset);
        self.last_rax = Some((self.code.len(), offset));
    }
    fn load(&mut self, index: u32, wide: bool, sp: bool) {
        if index == 31 && !sp {
            self.bytes(&[0x31, 0xc0]);
            return;
        }
        let offset = if index == 31 { SP } else { index * 8 };
        if self.last_rax == Some((self.code.len(), offset)) {
            if !wide {
                self.bytes(&[0x89, 0xc0]);
            }
            return;
        }
        if wide {
            self.bytes(&[0x48]);
        }
        self.bytes(&[0x8b, 0x83]);
        self.reg_offset(offset);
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
        if self.arithmetic(pc, i) || self.vector(i) || self.transfer(i) {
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
            self.reg_offset(m * 8);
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
    fn local_fallthrough(&mut self, pc: u64, i: u32) -> bool {
        if self.chain_id == 0 || self.chain_id > i32::MAX as u64 || pc & 4095 == 4092 {
            return false;
        }
        let forward = if i >> 24 == 0x54 || i & 0x7e00_0000 == 0x3400_0000 {
            i & (1 << 23) == 0
        } else if i & 0x7e00_0000 == 0x3600_0000 {
            i & (1 << 18) == 0
        } else {
            false
        };
        if !forward {
            return false;
        }
        self.bytes(&[0x81, 0xbb]);
        self.dword(PC);
        self.dword(pc.wrapping_add(4) as u32);
        self.bytes(&[0x74, 4, 0xff, 0x64, 0x24, 40]);
        self.bytes(&[0x41, 0xff, 0xcf, 0x74, 0]);
        let budget = self.code.len() - 1;
        self.bytes(&[0x4d, 0x39, 0x75, 0, 0x75, 0]);
        let cancel = self.code.len() - 1;
        self.bytes(&[0x48, 0x81, 0x3f]);
        self.dword(self.chain_id as u32);
        self.bytes(&[0x75, 0]);
        let stale = self.code.len() - 1;
        self.bytes(&[0x4c, 0x39, 0xa3]);
        self.dword(PC);
        self.bytes(&[0x75, 4]);
        for at in [budget, cancel, stale] {
            self.code[at] = (self.code.len() - at - 1) as u8;
        }
        self.bytes(&[0xff, 0x64, 0x24, 32]);
        true
    }

    fn link(&mut self, start: u64, pc: u64, i: u32) {
        if self.chain_id == 0 {
            return;
        }
        let direct = i & 0x7c00_0000 == 0x1400_0000;
        let offset = if direct {
            (i << 6) as i32 >> 4
        } else if i & 0x7e00_0000 == 0x3600_0000 {
            ((i << 13) as i32 >> 18) << 2
        } else if i & 0x7e00_0000 == 0x3400_0000 || i >> 24 == 0x54 {
            ((i << 8) as i32 >> 13) << 2
        } else {
            self.bytes(&[0xff, 0x64, 0x24, 40]);
            return;
        };
        let target = pc.wrapping_add_signed(offset as i64);
        if self.chain_id > i32::MAX as u64 || !direct && target != start {
            self.bytes(&[0xff, 0x64, 0x24, 40]);
            return;
        }
        if target < 65536 {
            return;
        }
        if !direct {
            self.mov_imm(start);
            self.bytes(&[0x48, 0x39, 0x83]);
            self.dword(PC);
            self.bytes(&[0x74, 4, 0xff, 0x64, 0x24, 40]);
        }
        self.bytes(&[0x41, 0xff, 0xcf, 0x74, 0]);
        let budget = self.code.len() - 1;
        self.bytes(&[0x4d, 0x39, 0x75, 0, 0x75, 0]);
        let cancel = self.code.len() - 1;
        self.bytes(&[0x48, 0x81, 0x3f]);
        self.dword(self.chain_id as u32);
        self.bytes(&[0x75, 0]);
        let stale = self.code.len() - 1;
        self.bytes(&[0x4c, 0x39, 0xe0, 0x74, 0]);
        let ret = self.code.len() - 1;
        if target == start {
            self.bytes(&[0xe9]);
            self.dword((0usize.wrapping_sub(self.code.len() + 4)) as u32);
        } else {
            let offset = (crate::cache::index(target) * 16) as u32;
            self.bytes(&[0x48, 0x39, 0x86]);
            self.dword(offset);
            self.bytes(&[0x75, 6, 0xff, 0xa6]);
            self.dword(offset + 8);
        }
        for at in [budget, cancel, stale, ret] {
            self.code[at] = (self.code.len() - at - 1) as u8;
        }
    }
    pub fn translate(&mut self, start: u64) -> Result<&[u8], Error> {
        self.code.clear();
        self.exits.clear();
        self.fallbacks.clear();
        self.last_rax = None;
        self.pending = 0;
        self.pending_nzcv = None;

        let mut inline = 0;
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
                if inline < 2 && offset < 31 && self.local_fallthrough(pc, i) {
                    inline += 1;
                    continue;
                }
                self.link(start, pc, i);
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
        self.bytes(&[0xff, 0x64, 0x24, 0x20]);
        for &at in &self.exits {
            self.code[at..at + 4].copy_from_slice(&((end - at - 4) as u32).to_le_bytes());
        }
        self.finish_transfers();
        Ok(&self.code)
    }
}
