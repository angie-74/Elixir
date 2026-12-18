use super::{memory, Cpu, Emitter, Registers, SP};
use std::mem::offset_of;

const V: u32 = offset_of!(Registers, v) as u32;
const MONITOR: u32 = offset_of!(Cpu, exclusive) as u32;

extern "C" fn fallback(c: &mut Cpu, context: u64) {
    c.r.pc = c.r.pc.wrapping_add(context >> 32);
    let word = context as u32;
    match memory::decode(word) {
        Some(handler) => handler(c, word),
        None => c.fail(word),
    }
    if c.stop == 0 {
        c.r.pc = c.r.pc.wrapping_add(4);
    }
}

impl Emitter {
    fn slow_if(&mut self, condition: u8) {
        self.bytes(&[0x0f, condition]);
        self.fallbacks.push(self.code.len());
        self.dword(0);
    }

    pub(super) fn finish_transfers(&mut self) {
        if self.fallbacks.is_empty() {
            return;
        }
        let target = self.code.len();
        for &at in &self.fallbacks {
            self.code[at..at + 4].copy_from_slice(&((target - at - 4) as u32).to_le_bytes());
        }
        self.bytes(&[0x48, 0x89, 0xd9]);
        self.mov_imm(fallback as *const () as usize as u64);
        self.bytes(&[0xff, 0xd0, 0xff, 0x64, 0x24, 0x20]);
    }

    fn displacement(&mut self, offset: i32) {
        if offset == 0 {
            return;
        }
        if let Ok(small) = i8::try_from(offset) {
            self.bytes(&[0x48, 0x83, 0xc0, small as u8]);
        } else {
            self.bytes(&[0x48, 0x05]);
            self.dword(offset as u32);
        }
    }

    fn transfer_address(&mut self, i: u32, disp: i32, write: bool, pair: bool, scale: Option<u32>) {
        self.load(i >> 5 & 31, true, true);
        if let Some(shift) = scale {
            let m = i >> 16 & 31;
            if m != 31 {
                match i >> 13 & 7 {
                    2 => self.bytes(&[0x8b, 0x8b]),
                    6 => self.bytes(&[0x48, 0x63, 0x8b]),
                    _ => self.bytes(&[0x48, 0x8b, 0x8b]),
                }
                self.reg_offset(m * 8);
                self.bytes(&[0x48, 0x8d, 0x04, 0x08 | ((shift as u8) << 6)]);
            }
        } else {
            self.displacement(disp);
        }
        if self.pending == 0 {
            self.bytes(&[0xba]);
            self.dword(i);
        } else {
            self.bytes(&[0x48, 0xba]);
            self.dword(i);
            self.dword(self.pending);
        }
        self.bytes(&[0x48, 0x3d, 0, 0, 1, 0]);
        self.slow_if(0x82);
        if pair {
            self.bytes(&[0xa8, 15]);
            self.slow_if(0x85);
        }
        if write {
            self.bytes(&[0x80, 0xbb]);
            self.dword(MONITOR);
            self.bytes(&[0]);
            self.slow_if(0x85);
        }
    }

    fn write_base(&mut self, n: u32, mode: u32, offset: i32) {
        if mode & 1 == 0 {
            return;
        }
        if mode == 1 {
            self.displacement(offset);
        }
        self.store(if n == 31 { SP } else { n * 8 });
    }

    fn xpair(&mut self, i: u32) -> bool {
        let t = i & 31;
        let t2 = i >> 10 & 31;
        if t == 31 || t2 == 31 {
            return false;
        }
        let n = i >> 5 & 31;
        let mode = i >> 23 & 3;
        let load = i >> 22 & 1 != 0;
        let disp = ((i << 10) as i32 >> 25) * 8;
        self.transfer_address(i, if mode == 1 { 0 } else { disp }, !load, true, None);
        if load {
            self.bytes(&[0x0f, 0x28, 0x00]);
            if t2 == t + 1 {
                self.bytes(&[0x0f, 0x11, 0x83]);
                self.reg_offset(t * 8);
            } else {
                self.bytes(&[0x0f, 0x13, 0x83]);
                self.reg_offset(t * 8);
                self.bytes(&[0x0f, 0x17, 0x83]);
                self.reg_offset(t2 * 8);
            }
        } else {
            if t2 == t + 1 {
                self.bytes(&[0x0f, 0x10, 0x83]);
                self.reg_offset(t * 8);
            } else {
                self.bytes(&[0xf3, 0x0f, 0x7e, 0x83]);
                self.reg_offset(t * 8);
                self.bytes(&[0x0f, 0x16, 0x83]);
                self.reg_offset(t2 * 8);
            }
            self.bytes(&[0x0f, 0x29, 0x00]);
        }
        self.write_base(n, mode, disp);
        true
    }

    pub(super) fn transfer(&mut self, i: u32) -> bool {
        if i & 0xfe00_0000 == 0xa800_0000 {
            return self.xpair(i);
        }
        let t = i & 31;
        let n = i >> 5 & 31;
        let size = i >> 30;
        let op = i >> 22 & 3;
        let vector = i >> 26 & 1 != 0;
        if i & 0x3a00_0000 != 0x3800_0000
            || (!vector && (t == 31 || (size == 3 && op >= 2) || (size == 2 && op == 3)))
            || (vector && (size == 0 && op < 2 || size == 1 || size != 0 && op > 1))
        {
            return false;
        }
        let load = op & 1 != 0 || (!vector && op == 2);
        let width = if vector && op > 1 { 4 } else { size };
        let (disp, mode, scale) = if i & (1 << 24) != 0 {
            (((i >> 10 & 4095) << width) as i32, 0, None)
        } else if i & (1 << 21) == 0 {
            let mode = i >> 10 & 3;
            if mode == 2 {
                return false;
            }
            ((i << 11) as i32 >> 23, mode, None)
        } else {
            if i >> 10 & 3 != 2 || i & (1 << 14) == 0 || width > 3 {
                return false;
            }
            (0, 0, Some(if i & (1 << 12) == 0 { 0 } else { width }))
        };
        self.transfer_address(i, if mode == 1 { 0 } else { disp }, !load, false, scale);
        if vector {
            if load {
                match width {
                    2 => self.bytes(&[0xf3, 0x0f, 0x10, 0x00]),
                    3 => self.bytes(&[0xf3, 0x0f, 0x7e, 0x00]),
                    _ => self.bytes(&[0x0f, 0x10, 0x00]),
                }
                self.bytes(&[0x0f, 0x29, 0x83]);
                self.dword(V + t * 16);
            } else {
                self.bytes(&[0x0f, 0x28, 0x83]);
                self.dword(V + t * 16);
                match width {
                    2 => self.bytes(&[0xf3, 0x0f, 0x11, 0x00]),
                    3 => self.bytes(&[0x66, 0x0f, 0xd6, 0x00]),
                    _ => self.bytes(&[0x0f, 0x11, 0x00]),
                }
            }
        } else if load {
            match (size, op) {
                (0, 1) => self.bytes(&[0x0f, 0xb6, 0x08]),
                (1, 1) => self.bytes(&[0x0f, 0xb7, 0x08]),
                (2, 1) => self.bytes(&[0x8b, 0x08]),
                (3, 1) => self.bytes(&[0x48, 0x8b, 0x08]),
                (2, 2) => self.bytes(&[0x48, 0x63, 0x08]),
                _ => {
                    if op == 2 {
                        self.bytes(&[0x48]);
                    }
                    self.bytes(&[0x0f, 0xbe + size as u8, 0x08]);
                }
            }
            self.bytes(&[0x48, 0x89, 0x8b]);
            self.reg_offset(t * 8);
        } else {
            if size == 3 {
                self.bytes(&[0x48]);
            }
            self.bytes(&[0x8b, 0x8b]);
            self.reg_offset(t * 8);
            match size {
                0 => self.bytes(&[0x88, 0x08]),
                1 => self.bytes(&[0x66, 0x89, 0x08]),
                2 => self.bytes(&[0x89, 0x08]),
                _ => self.bytes(&[0x48, 0x89, 0x08]),
            }
        }
        self.write_base(n, mode, disp);
        true
    }
}
