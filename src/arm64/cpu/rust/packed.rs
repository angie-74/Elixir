use super::{Emitter, Registers};
use std::mem::offset_of;

const V: u32 = offset_of!(Registers, v) as u32;

impl Emitter {
    fn packed(&mut self, op: u8, xmm: u8, reg: u32) {
        self.bytes(&[0x66, 0x0f, op, 0x83 | (xmm << 3)]);
        self.dword(V + reg * 16);
    }

    fn save_packed(&mut self, i: u32) {
        if i & (1 << 30) == 0 {
            self.bytes(&[0xf3, 0x0f, 0x7e, 0xc0]);
        }
        self.packed(0x7f, 0, i & 31);
    }

    fn xmm(&mut self, op: u8, dst: u8, src: u8) {
        self.bytes(&[0x66, 0x0f, op, 0xc0 | (dst << 3) | src]);
    }

    fn xmm38(&mut self, op: u8, dst: u8, src: u8) {
        self.bytes(&[0x66, 0x0f, 0x38, op, 0xc0 | (dst << 3) | src]);
    }

    fn shift_words(&mut self, width: usize, register: u8, left: bool, bits: u8) {
        self.bytes(&[
            0x66,
            0x0f,
            0x70 + width as u8,
            if left {
                0xf0 | register
            } else {
                0xd0 | register
            },
            bits,
        ]);
    }

    fn vec_pair(&mut self, n: u32, m: u32) {
        self.packed(0x6f, 0, n);
        self.packed(0x6f, 1, m);
    }

    fn permute_lanes(&mut self, i: u32, size: usize, n: u32, m: u32, q: bool) -> bool {
        let form = i >> 12 & 3;
        let high = i & (1 << 14) != 0;
        if form == 0
            || !q && size == 3
            || form == 1 && size == 1 && !std::is_x86_feature_detected!("sse4.1")
        {
            return false;
        }
        let bits = 8u8 << size;
        if form == 3 || size == 3 || size == 2 && !q {
            let unpack = if high && q {
                [0x68, 0x69, 0x6a, 0x6d]
            } else {
                [0x60, 0x61, 0x62, 0x6c]
            };
            if high && !q {
                self.vec_pair(n, m);
                self.bytes(&[0x66, 0x0f, 0x73, 0xd8, 4, 0x66, 0x0f, 0x73, 0xd9, 4]);
                self.xmm(unpack[size], 0, 1);
            } else {
                self.packed(0x6f, 0, n);
                self.packed(unpack[size], 0, m);
            }
        } else if form == 2 {
            self.vec_pair(n, m);
            let keep = high as u8;
            self.shift_words(size + 1, keep, !high, bits);
            self.shift_words(size + 1, 0, false, bits);
            self.shift_words(size + 1, 1, true, bits);
            self.xmm(0xeb, 0, 1);
        } else if size == 2 {
            self.vec_pair(n, m);
            self.bytes(&[0x0f, 0xc6, 0xc1, if high { 0xdd } else { 0x88 }]);
        } else {
            self.packed(0x6f, 0, n);
            if q {
                self.packed(0x6f, 1, m);
            } else {
                self.packed(0x6c, 0, m);
            }
            for reg in 0..=q as u8 {
                if !high {
                    self.shift_words(size + 1, reg, true, bits);
                }
                self.shift_words(size + 1, reg, false, bits);
            }
            if size == 0 {
                self.xmm(0x67, 0, q as u8);
            } else {
                self.xmm38(0x2b, 0, q as u8);
            }
        }
        true
    }

    fn vector_product(
        &mut self,
        i: u32,
        n: u32,
        m: u32,
        size: usize,
        accumulate: bool,
        subtract: bool,
    ) -> bool {
        if size == 3 || (size == 2 && !std::is_x86_feature_detected!("sse4.1")) {
            return false;
        }
        match size {
            0 => {
                self.vec_pair(n, m);
                self.xmm(0x6f, 2, 0);
                self.xmm(0xd5, 2, 1);
                self.shift_words(1, 2, true, 8);
                self.shift_words(1, 2, false, 8);
                self.shift_words(1, 0, false, 8);
                self.shift_words(1, 1, false, 8);
                self.xmm(0xd5, 0, 1);
                self.shift_words(1, 0, true, 8);
                self.xmm(0xeb, 0, 2);
            }
            1 => {
                self.packed(0x6f, 0, n);
                self.packed(0xd5, 0, m);
            }
            _ => {
                self.vec_pair(n, m);
                self.xmm38(0x40, 0, 1);
            }
        }
        if accumulate {
            if subtract {
                self.packed(0x6f, 1, i & 31);
                self.xmm(0xf8 + size as u8, 1, 0);
                self.xmm(0x6f, 0, 1);
            } else {
                self.packed(0xfc + size as u8, 0, i & 31);
            }
        }
        true
    }

    fn extremum(&mut self, size: usize, unsigned: bool, max: bool, dst: u8) {
        let key = 2 * size + unsigned as usize;
        if key == 1 || key == 2 {
            self.xmm(
                if key == 1 { 0xda } else { 0xea } | ((max as u8) << 2),
                dst,
                1,
            );
        } else {
            self.xmm38(
                [0x38, 0, 0, 0x3a, 0x39, 0x3b][key] | ((max as u8) << 2),
                dst,
                1,
            );
        }
    }

    fn vector_compare(
        &mut self,
        n: u32,
        m: u32,
        size: usize,
        unsigned: bool,
        inclusive: bool,
    ) -> bool {
        if size == 3 && !std::is_x86_feature_detected!("sse4.2") {
            return false;
        }
        let (lhs, rhs) = if inclusive { (m, n) } else { (n, m) };
        self.vec_pair(lhs, rhs);
        if unsigned {
            self.xmm(0x76, 2, 2);
            self.shift_words(size.max(1), 2, true, (8u8 << size) - 1);
            if size == 0 {
                self.xmm(0x63, 2, 2);
            }
            self.xmm(0xef, 0, 2);
            self.xmm(0xef, 1, 2);
        }
        if size == 3 {
            self.xmm38(0x37, 0, 1);
        } else {
            self.xmm(0x64 + size as u8, 0, 1);
        }
        if inclusive {
            self.xmm(0x76, 1, 1);
            self.xmm(0xef, 0, 1);
        }
        true
    }

    fn integer_lanes(&mut self, i: u32, n: u32, m: u32, size: usize, op: u32, u: bool) -> bool {
        let d = i & 31;
        if size == 3 && op != 3 && i & (1 << 30) == 0 {
            return false;
        }
        match op {
            2 if u && size < 2 => {
                self.packed(0x6f, 0, n);
                self.packed(if size == 0 { 0xe0 } else { 0xe3 }, 0, m);
            }
            3 => match (u, size) {
                (false, 3) => {
                    self.xmm(0x76, 0, 0);
                    self.packed(0xef, 0, m);
                    self.packed(0xeb, 0, n);
                }
                (true, 1..=3) => {
                    let (base, choice, mask) = match size {
                        1 => (m, n, d),
                        2 => (d, n, m),
                        _ => (n, d, m),
                    };
                    self.vec_pair(choice, base);
                    self.xmm(0xef, 0, 1);
                    self.packed(0xdb, 0, mask);
                    self.xmm(0xef, 0, 1);
                }
                _ => {
                    let swapped = !u && size == 1;
                    self.packed(0x6f, 0, if swapped { m } else { n });
                    self.packed(
                        if u { 0xef } else { [0xdb, 0xdf, 0xeb][size] },
                        0,
                        if swapped { n } else { m },
                    );
                }
            },
            6 | 7 => return self.vector_compare(n, m, size, u, op == 7),
            12..=15 if size < 3 => {
                if !matches!((size, u), (0, true) | (1, false))
                    && !std::is_x86_feature_detected!("sse4.1")
                {
                    return false;
                }
                self.vec_pair(n, m);
                if op < 14 {
                    self.extremum(size, u, op == 12, 0);
                } else {
                    self.xmm(0x6f, 2, 0);
                    self.extremum(size, u, true, 0);
                    self.extremum(size, u, false, 2);
                    self.xmm(0xf8 + size as u8, 0, 2);
                    if op == 15 {
                        self.packed(0xfc + size as u8, 0, d);
                    }
                }
            }
            16 => {
                self.packed(0x6f, 0, n);
                self.packed(
                    if u {
                        [0xf8, 0xf9, 0xfa, 0xfb]
                    } else {
                        [0xfc, 0xfd, 0xfe, 0xd4]
                    }[size],
                    0,
                    m,
                );
            }
            17 if u && size < 3 => {
                self.packed(0x6f, 0, n);
                self.packed(0x74 + size as u8, 0, m);
            }
            17 => {
                if size == 3 && !std::is_x86_feature_detected!("sse4.1") {
                    return false;
                }
                self.packed(0x6f, 0, n);
                if u {
                    self.packed(0x6f, 1, m);
                } else {
                    self.packed(0xdb, 0, m);
                    self.xmm(0xef, 1, 1);
                }
                if size == 3 {
                    self.xmm38(0x29, 0, 1);
                } else {
                    self.xmm(0x74 + size as u8, 0, 1);
                }
                if !u {
                    self.xmm(0x76, 1, 1);
                    self.xmm(0xef, 0, 1);
                }
            }
            18 => return self.vector_product(i, n, m, size, true, u),
            19 if !u => return self.vector_product(i, n, m, size, false, false),
            _ => return false,
        }
        true
    }

    pub(super) fn vector(&mut self, i: u32) -> bool {
        let n = i >> 5 & 31;
        let m = i >> 16 & 31;
        let op = i >> 11 & 31;
        let size = (i >> 22 & 3) as usize;
        let u = i & (1 << 29) != 0;
        let q = i & (1 << 30) != 0;
        if i & 0x9f20_0400 == 0x0e20_0400 {
            if !self.integer_lanes(i, n, m, size, op, u) {
                return false;
            }
        } else if i & 0xbf20_8c00 == 0x0e00_0800 {
            if !self.permute_lanes(i, size, n, m, q) {
                return false;
            }
        } else if i & 0x9f80_0400 == 0x0f00_0400 && (op == 10 || (op == 8 && u) || (op == 0 && u)) {
            let imm = i >> 16 & 127;
            let (lane, width) = match imm {
                16..=31 => (0x71, 16),
                32..=63 => (0x72, 32),
                64..=127 if q => (0x73, 64),
                _ => return false,
            };
            let left = (imm - width) as u8;
            let right = (2 * width - imm) as u8;
            self.packed(0x6f, 0, n);
            if op == 10 {
                self.bytes(&[0x66, 0x0f, lane, 0xf0, left]);
            } else {
                self.bytes(&[0x66, 0x0f, lane, 0xd0, right]);
            }
            if u && op != 0 {
                self.packed(0x6f, 1, i & 31);
                if op == 10 {
                    self.bytes(&[0x66, 0x0f, lane, 0xf1, right, 0x66, 0x0f, lane, 0xd1, right]);
                } else {
                    self.bytes(&[0x66, 0x0f, lane, 0xd1, left, 0x66, 0x0f, lane, 0xf1, left]);
                }
                self.bytes(&[0x66, 0x0f, 0xeb, 0xc1]);
            }
        } else if i & 0xbfe0_fc00 == 0x0e00_0000 && std::is_x86_feature_detected!("ssse3") {
            self.packed(0x6f, 0, n);
            self.packed(0x6f, 1, m);
            self.mov_imm(0x7070_7070);
            self.bytes(&[0x66, 0x0f, 0x6e, 0xd0, 0x66, 0x0f, 0x70, 0xd2, 0]);
            self.bytes(&[0x66, 0x0f, 0xdc, 0xca, 0x66, 0x0f, 0x38, 0x00, 0xc1]);
        } else if i & 0xffe0_8400 == 0x6e00_0000 && std::is_x86_feature_detected!("ssse3") {
            self.packed(0x6f, 0, m);
            self.bytes(&[0x66, 0x0f, 0x3a, 0x0f, 0x83]);
            self.dword(V + n * 16);
            self.bytes(&[(op & 15) as u8]);
        } else {
            return false;
        }
        self.save_packed(i);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{cache, simd, Cpu};

    #[test]
    fn reserved_and_optional_vector_encodings() {
        let mut emitter = Emitter::default();
        for word in [
            0x0ec0_3800,
            0x4ee0_9c00,
            0x4ee0_9400,
            0x4ee0_7400,
            0x0ee0_3400,
            0x0ee0_8c00,
            0x6e20_9c00,
        ] {
            assert!(!emitter.vector(word), "{word:08x}");
            assert!(emitter.code.is_empty());
        }
        for word in [
            0x4e20_9c00,
            0x2e20_9400,
            0x4e60_7400,
            0x6e20_6400,
            0x4e60_1c00,
            0x6e60_1c00,
            0x0e00_7800,
            0x4e40_6800,
            0x4e80_1800,
        ] {
            assert!(emitter.vector(word), "{word:08x}");
            emitter.code.clear();
        }
        for (word, supported) in [
            (0x4ea0_9c00, std::is_x86_feature_detected!("sse4.1")),
            (0x4ee0_3400, std::is_x86_feature_detected!("sse4.2")),
        ] {
            assert_eq!(emitter.vector(word), supported, "{word:08x}");
            if !supported {
                assert!(emitter.code.is_empty());
            }
            emitter.code.clear();
        }
    }

    #[test]
    fn native_vectors_match_lane_handlers() {
        let mut samples = Vec::new();
        let mut emitter = Emitter::default();
        for q in [0, 1 << 30] {
            for u in [0, 1 << 29] {
                for size in 0..4 {
                    for op in [2, 3, 6, 7, 12, 13, 14, 15, 16, 17, 18, 19] {
                        samples.push(0x0e20_0400 | q | u | size << 22 | op << 11);
                    }
                }
                for imm in 16..=127 {
                    for op in [0, 8, 10] {
                        samples.push(0x0f00_0400 | q | u | imm << 16 | op << 11);
                    }
                }
            }
            for size in 0..4 {
                for op in [1, 2, 3, 5, 6, 7] {
                    samples.push(0x0e00_0800 | q | size << 22 | op << 12);
                }
            }
            samples.push(0x0e00_0000 | q);
        }
        for byte in 0..16 {
            samples.push(0x6e00_0000 | byte << 11);
        }
        let mut code = Vec::new();
        for word in samples {
            for (d, n, m) in [(0, 1, 2), (1, 1, 2), (2, 1, 2), (15, 16, 16), (31, 31, 31)] {
                let i = word | d | n << 5 | if word >> 24 & 1 == 0 { m << 16 } else { 0 };
                if emitter.vector(i) {
                    code.push([i, 0xd65f_03c0]);
                    emitter.code.clear();
                }
            }
        }
        assert!(code.len() > 1400);
        let _guard = cache::TEST_EXECUTION.lock().unwrap();
        let memory = cache::current().unwrap();
        let mut hot = cache::Hot::new();
        let mut seed = 0xe3d875240235a4da67cf9b02b10da5cdu128;
        for entry in &code {
            let i = entry[0];
            let pc = entry.as_ptr() as u64;
            let body = hot.get(&memory, pc).ok().unwrap();
            for sample in 0..8 {
                let mut c = Cpu::default();
                c.r.pc = pc;
                c.r.x[30] = 0x10000;
                for value in &mut c.r.v {
                    seed ^= seed << 17;
                    seed ^= seed >> 35;
                    seed ^= seed << 29;
                    *value = seed;
                }
                if sample < 2 {
                    let edges = [
                        0x7fff_8000_7fff_ffff_8000_0000_807f_00ffu128,
                        0x8000_7fff_8000_0000_7fff_ffff_7f80_ff00,
                    ];
                    c.r.v[1] = edges[sample];
                    c.r.v[2] = edges[1 - sample];
                    c.r.fpsr = 1 << 27;
                }
                let mut expected = Cpu {
                    r: c.r,
                    ..Cpu::default()
                };
                simd::decode(i).unwrap()(&mut expected, i);
                unsafe { hot.run(body, &mut c, 0x10000, 1) };
                assert_eq!(c.stop, 0, "{i:08x}");
                assert_eq!(expected.stop, 0, "{i:08x}");
                assert_eq!(c.r.pc, 0x10000);
                assert_eq!(c.r.v, expected.r.v, "{i:08x}");
                assert_eq!(c.r.fpsr, expected.r.fpsr);
            }
        }
        cache::invalidate(code.as_ptr() as u64, code.len() * 8);
    }
}
