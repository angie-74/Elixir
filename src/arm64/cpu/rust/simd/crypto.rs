use super::*;

const fn gf_mul(mut x: u8, mut y: u8) -> u8 {
    let mut out = 0;
    while y != 0 {
        if y & 1 != 0 {
            out ^= x
        }
        x = (x << 1) ^ if x & 128 != 0 { 0x1b } else { 0 };
        y >>= 1
    }
    out
}

const fn substitution() -> [[u8; 256]; 2] {
    let mut result = [[0; 256]; 2];
    let mut i = 0;
    while i < 256 {
        let mut x = i as u8;
        let mut inv = 1u8;
        let mut exp = 254;
        while exp > 0 {
            if exp & 1 != 0 {
                inv = gf_mul(inv, x)
            }
            x = gf_mul(x, x);
            exp >>= 1;
        }
        let b = inv
            ^ inv.rotate_left(1)
            ^ inv.rotate_left(2)
            ^ inv.rotate_left(3)
            ^ inv.rotate_left(4)
            ^ 0x63;
        result[0][i] = b;
        result[1][b as usize] = i as u8;
        i += 1;
    }
    result
}

fn software_aes(a: u128, key: u128, op: u32) -> u128 {
    static SBOX: [[u8; 256]; 2] = substitution();
    let mut out = [0u8; 16];
    if op < 2 {
        let state = (a ^ key).to_le_bytes();
        for k in 0..16 {
            let row = k & 3;
            let offset = if op == 0 { row } else { 4 - row };
            out[k] = SBOX[op as usize][state[(k + 4 * offset) & 15] as usize];
        }
    } else {
        let state = key.to_le_bytes();
        let m = if op == 2 {
            [2, 3, 1, 1]
        } else {
            [14, 11, 13, 9]
        };
        for k in 0..16 {
            for j in 0..4 {
                out[k] ^= gf_mul(state[(k & 12) | ((k + j) & 3)], m[j])
            }
        }
    }
    u128::from_le_bytes(out)
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "aes")]
unsafe fn hardware_aes(a: u128, key: u128, op: u32) -> u128 {
    use core::arch::x86_64::*;
    let input = core::mem::transmute::<u128, __m128i>(key);
    let zero = _mm_setzero_si128();
    let result = match op {
        0 => _mm_aesenclast_si128(
            _mm_xor_si128(input, core::mem::transmute::<u128, __m128i>(a)),
            zero,
        ),
        1 => _mm_aesdeclast_si128(
            _mm_xor_si128(input, core::mem::transmute::<u128, __m128i>(a)),
            zero,
        ),
        2 => _mm_aesenc_si128(_mm_aesdeclast_si128(input, zero), zero),
        _ => _mm_aesimc_si128(input),
    };
    core::mem::transmute::<__m128i, u128>(result)
}

pub(super) extern "C" fn aes(c: &mut Cpu, i: u32) {
    let op = (i >> 12) & 3;
    let d = rd(i);
    let a = c.r.v[d];
    let key = c.r.v[rn(i)];
    #[cfg(target_arch = "x86_64")]
    if std::is_x86_feature_detected!("aes") {
        c.r.v[d] = unsafe { hardware_aes(a, key, op) };
        return;
    }
    c.r.v[d] = software_aes(a, key, op);
}

fn words(x: u128) -> [u32; 4] {
    [
        x as u32,
        (x >> 32) as u32,
        (x >> 64) as u32,
        (x >> 96) as u32,
    ]
}

fn vector(x: [u32; 4]) -> u128 {
    (x[0] as u128) | ((x[1] as u128) << 32) | ((x[2] as u128) << 64) | ((x[3] as u128) << 96)
}

fn sha1(mut x: [u32; 4], mut e: u32, w: [u32; 4], op: u32) -> [u32; 4] {
    for word in w {
        let [a, b, c, d] = x;
        let f = match op {
            0 => (b & c) ^ (!b & d),
            1 => b ^ c ^ d,
            _ => (b & c) | (c & d) | (d & b),
        };
        let t = a
            .rotate_left(5)
            .wrapping_add(f)
            .wrapping_add(e)
            .wrapping_add(word);
        x = [t, a, b.rotate_right(2), c];
        e = d;
    }
    x
}

fn sha256(mut abcd: [u32; 4], mut efgh: [u32; 4], w: [u32; 4], high: bool) -> [u32; 4] {
    for word in w {
        let [a, b, c, d] = abcd;
        let [e, f, g, h] = efgh;
        let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let t = h
            .wrapping_add(s1)
            .wrapping_add((e & f) ^ (!e & g))
            .wrapping_add(word);
        abcd = [
            t.wrapping_add(s0).wrapping_add((a & b) | (b & c) | (a & c)),
            a,
            b,
            c,
        ];
        efgh = [d.wrapping_add(t), e, f, g];
    }
    if high {
        efgh
    } else {
        abcd
    }
}

pub(super) extern "C" fn sha32(c: &mut Cpu, i: u32) {
    let mut d = words(c.r.v[rd(i)]);
    let n = words(c.r.v[rn(i)]);
    let m = words(c.r.v[rm(i)]);
    let op = (i >> 12) & 7;
    if bit(i, 21) {
        match op {
            0 => d = [n[0].rotate_right(2), 0, 0, 0],
            1 => {
                for k in 0..4 {
                    let x = if k == 3 { d[0] } else { n[k + 1] };
                    d[k] = (d[k] ^ x).rotate_left(1);
                }
            }
            2 => {
                for k in 0..4 {
                    let x = if k == 3 { n[0] } else { d[k + 1] };
                    d[k] = d[k].wrapping_add(x.rotate_right(7) ^ x.rotate_right(18) ^ (x >> 3))
                }
            }
            _ => return c.fail(i),
        }
    } else {
        match op {
            0..=2 => d = sha1(d, n[0], m, op),
            3 => {
                let shift = [d[2], d[3], n[0], n[1]];
                for k in 0..4 {
                    d[k] ^= m[k] ^ shift[k]
                }
            }
            4 => d = sha256(d, n, m, false),
            5 => d = sha256(n, d, m, true),
            6 => {
                let add = [n[1], n[2], n[3], m[0]];
                for k in 0..4 {
                    let x = if k < 2 { m[k + 2] } else { d[k - 2] };
                    d[k] = d[k]
                        .wrapping_add(add[k])
                        .wrapping_add(x.rotate_right(17) ^ x.rotate_right(19) ^ (x >> 10))
                }
            }
            _ => return c.fail(i),
        }
    }
    c.r.v[rd(i)] = vector(d)
}

fn sigma0(x: u64) -> u64 {
    x.rotate_right(1) ^ x.rotate_right(8) ^ (x >> 7)
}
fn sigma1(x: u64) -> u64 {
    x.rotate_right(19) ^ x.rotate_right(61) ^ (x >> 6)
}
fn round0(x: u64, y: u64, z: u64) -> u64 {
    (x.rotate_right(28) ^ x.rotate_right(34) ^ x.rotate_right(39))
        .wrapping_add((x & y) | (y & z) | (z & x))
}
fn round1(x: u64, y: u64, z: u64) -> u64 {
    (x.rotate_right(14) ^ x.rotate_right(18) ^ x.rotate_right(41)).wrapping_add((x & y) ^ (!x & z))
}
fn sha64(d: u128, n: u128, m: u128, op: u32) -> u128 {
    let (a, b) = (d as u64, (d >> 64) as u64);
    let (x, y) = (n as u64, (n >> 64) as u64);
    let (z, w) = (m as u64, (m >> 64) as u64);
    let (lo, hi) = match op {
        0 => {
            let h = b.wrapping_add(round1(w, x, y));
            (a.wrapping_add(round1(h.wrapping_add(z), w, x)), h)
        }
        1 => {
            let h = b.wrapping_add(round0(z, w, x));
            (a.wrapping_add(round0(h, z, w)), h)
        }
        2 => (
            a.wrapping_add(sigma1(x)).wrapping_add(z),
            b.wrapping_add(sigma1(y)).wrapping_add(w),
        ),
        3 => (x ^ z.rotate_left(1), y ^ w.rotate_left(1)),
        _ => (a.wrapping_add(sigma0(b)), b.wrapping_add(sigma0(x))),
    };
    lo as u128 | ((hi as u128) << 64)
}
fn perm(x: u32) -> u32 {
    x ^ x.rotate_left(15) ^ x.rotate_left(23)
}

fn sm3(d: [u32; 4], n: [u32; 4], m: [u32; 4], op: u32, index: usize) -> u128 {
    let [d, c, b, a] = d;
    let f = match op {
        0 | 2 => a ^ b ^ c,
        1 => (a & b) | (b & c) | (a & c),
        _ => (a & b) ^ (!a & c),
    };
    let ss = if op < 2 {
        n[3] ^ a.rotate_left(12)
    } else {
        n[3]
    };
    let mut val = f.wrapping_add(d).wrapping_add(ss).wrapping_add(m[index]);
    if op >= 2 {
        val ^= val.rotate_left(9) ^ val.rotate_left(17)
    }
    vector([c, b.rotate_left(if op < 2 { 9 } else { 19 }), a, val])
}

fn schedule(d: [u32; 4], n: [u32; 4], m: [u32; 4], part2: bool) -> u128 {
    let mut out = [0; 4];
    for j in 0..4 {
        if part2 {
            out[j] = d[j] ^ n[j] ^ m[j].rotate_left(7);
            if j == 3 {
                out[3] ^= perm((d[0] ^ out[0]).rotate_left(15))
            }
        } else {
            let x = if j < 3 { m[j + 1] } else { out[0] };
            out[j] = perm(d[j] ^ n[j] ^ x.rotate_left(15))
        }
    }
    vector(out)
}

fn sm4(mut state: [u32; 4], keys: [u32; 4], key_step: bool) -> u128 {
    const SBOX: [u8; 256] = [
        0xd6, 0x90, 0xe9, 0xfe, 0xcc, 0xe1, 0x3d, 0xb7, 0x16, 0xb6, 0x14, 0xc2, 0x28, 0xfb, 0x2c,
        0x05, 0x2b, 0x67, 0x9a, 0x76, 0x2a, 0xbe, 0x04, 0xc3, 0xaa, 0x44, 0x13, 0x26, 0x49, 0x86,
        0x06, 0x99, 0x9c, 0x42, 0x50, 0xf4, 0x91, 0xef, 0x98, 0x7a, 0x33, 0x54, 0x0b, 0x43, 0xed,
        0xcf, 0xac, 0x62, 0xe4, 0xb3, 0x1c, 0xa9, 0xc9, 0x08, 0xe8, 0x95, 0x80, 0xdf, 0x94, 0xfa,
        0x75, 0x8f, 0x3f, 0xa6, 0x47, 0x07, 0xa7, 0xfc, 0xf3, 0x73, 0x17, 0xba, 0x83, 0x59, 0x3c,
        0x19, 0xe6, 0x85, 0x4f, 0xa8, 0x68, 0x6b, 0x81, 0xb2, 0x71, 0x64, 0xda, 0x8b, 0xf8, 0xeb,
        0x0f, 0x4b, 0x70, 0x56, 0x9d, 0x35, 0x1e, 0x24, 0x0e, 0x5e, 0x63, 0x58, 0xd1, 0xa2, 0x25,
        0x22, 0x7c, 0x3b, 0x01, 0x21, 0x78, 0x87, 0xd4, 0x00, 0x46, 0x57, 0x9f, 0xd3, 0x27, 0x52,
        0x4c, 0x36, 0x02, 0xe7, 0xa0, 0xc4, 0xc8, 0x9e, 0xea, 0xbf, 0x8a, 0xd2, 0x40, 0xc7, 0x38,
        0xb5, 0xa3, 0xf7, 0xf2, 0xce, 0xf9, 0x61, 0x15, 0xa1, 0xe0, 0xae, 0x5d, 0xa4, 0x9b, 0x34,
        0x1a, 0x55, 0xad, 0x93, 0x32, 0x30, 0xf5, 0x8c, 0xb1, 0xe3, 0x1d, 0xf6, 0xe2, 0x2e, 0x82,
        0x66, 0xca, 0x60, 0xc0, 0x29, 0x23, 0xab, 0x0d, 0x53, 0x4e, 0x6f, 0xd5, 0xdb, 0x37, 0x45,
        0xde, 0xfd, 0x8e, 0x2f, 0x03, 0xff, 0x6a, 0x72, 0x6d, 0x6c, 0x5b, 0x51, 0x8d, 0x1b, 0xaf,
        0x92, 0xbb, 0xdd, 0xbc, 0x7f, 0x11, 0xd9, 0x5c, 0x41, 0x1f, 0x10, 0x5a, 0xd8, 0x0a, 0xc1,
        0x31, 0x88, 0xa5, 0xcd, 0x7b, 0xbd, 0x2d, 0x74, 0xd0, 0x12, 0xb8, 0xe5, 0xb4, 0xb0, 0x89,
        0x69, 0x97, 0x4a, 0x0c, 0x96, 0x77, 0x7e, 0x65, 0xb9, 0xf1, 0x09, 0xc5, 0x6e, 0xc6, 0x84,
        0x18, 0xf0, 0x7d, 0xec, 0x3a, 0xdc, 0x4d, 0x20, 0x79, 0xee, 0x5f, 0x3e, 0xd7, 0xcb, 0x39,
        0x48,
    ];
    for key in keys {
        let input = state[1] ^ state[2] ^ state[3] ^ key;
        let val = u32::from_le_bytes(input.to_le_bytes().map(|v| SBOX[v as usize]));
        let mix = if key_step {
            val.rotate_left(13) ^ val.rotate_left(23)
        } else {
            val.rotate_left(2) ^ val.rotate_left(10) ^ val.rotate_left(18) ^ val.rotate_left(24)
        };
        state = [state[1], state[2], state[3], state[0] ^ val ^ mix]
    }
    vector(state)
}

pub(super) extern "C" fn crypto(c: &mut Cpu, i: u32) {
    let d = c.r.v[rd(i)];
    let n = c.r.v[rn(i)];
    let m = c.r.v[rm(i)];
    let a = c.r.v[((i >> 10) & 31) as usize];
    c.r.v[rd(i)] = match i & 0xffe08000 {
        0xce000000 => n ^ m ^ a,
        0xce200000 => n ^ (m & !a),
        0xce400000 => {
            let v = ((n >> 96) as u32)
                .rotate_left(12)
                .wrapping_add((m >> 96) as u32)
                .wrapping_add((a >> 96) as u32);
            (v.rotate_left(7) as u128) << 96
        }
        0xce408000 if !bit(i, 14) => sm3(
            words(d),
            words(n),
            words(m),
            (i >> 10) & 3,
            ((i >> 12) & 3) as usize,
        ),
        0xce608000 => match (i >> 10) & 31 {
            0..=3 => sha64(d, n, m, (i >> 10) & 3),
            16 | 17 => schedule(words(d), words(n), words(m), bit(i, 10)),
            18 => sm4(words(n), words(m), true),
            _ => return c.fail(i),
        },
        0xce800000 | 0xce808000 => {
            let value = n ^ m;
            let k = (i >> 10) & 63;
            ((value as u64).rotate_right(k) as u128)
                | ((((value >> 64) as u64).rotate_right(k) as u128) << 64)
        }
        0xcec08000 if i & 0x001f7c00 == 0 => sha64(d, n, m, 4),
        0xcec08000 if i & 0x001f7c00 == 0x400 => sm4(words(d), words(n), false),
        _ => return c.fail(i),
    }
}
