use crate::{Cpu, Op};
use std::arch::asm;
use std::sync::atomic::{fence, Ordering};

extern "C" {
    fn arm_clock() -> u64;
    fn arm_write(addr: u64, data: *const u128, bytes: u32) -> bool;
}

fn mxcsr() -> u32 {
    let mut result = 0u32;
    unsafe {
        asm!("stmxcsr [{}]", in(reg) &mut result, options(nostack, preserves_flags));
    }
    result
}
fn put_mxcsr(value: u32) {
    unsafe {
        asm!("ldmxcsr [{}]", in(reg) &value, options(nostack, preserves_flags));
    }
}
fn apply_fpcr(fpcr: u32) {
    let rounding = ((fpcr >> 22 & 1) << 14) | ((fpcr >> 23 & 1) << 13);
    let flush = if fpcr & (1 << 24) != 0 { 0x8040 } else { 0 };
    put_mxcsr(0x1f80 | rounding | flush);
}
fn collect(c: &mut Cpu) {
    let status = mxcsr();
    c.r.fpsr |= (status & 1)
        | ((status & 0x3c) >> 1)
        | (if c.r.fpcr & (1 << 24) != 0 {
            (status & 2) << 6
        } else {
            0
        });
}
pub fn enter(c: &Cpu) -> u32 {
    let saved = mxcsr();
    apply_fpcr(c.r.fpcr);
    saved
}
pub fn leave(c: &mut Cpu, saved: u32) {
    collect(c);
    put_mxcsr(saved);
}

pub fn decode(_: u32) -> Option<Op> {
    Some(run)
}
extern "C" fn run(c: &mut Cpu, i: u32) {
    if i & 0xffe0_001f == 0xd400_0001 {
        c.r.pc = c.r.pc.wrapping_add(4);
        let number = i >> 5 & 0xffff;
        c.exclusive = crate::Reservation::Empty;
        if !c.invocation.is_null() && unsafe { crate::arm_leaf(c.invocation, number, &mut c.r) } {
            return;
        }
        c.stop = 1;
        c.detail = number as u64;
        return;
    }
    match i & 0xffff_f0ff {
        0xd503_305f => {
            c.exclusive = crate::Reservation::Empty;
            return;
        }
        0xd503_309f | 0xd503_30bf | 0xd503_30df => {
            fence(Ordering::SeqCst);
            return;
        }
        _ => {}
    }
    if i & 0xffff_f01f == 0xd503_201f {
        if matches!(i, 0xd503_203f | 0xd503_205f | 0xd503_207f) {
            std::thread::yield_now();
        }
        return;
    }
    let reg = i & 31;
    let x = c.x(reg);
    let val = match i & !31 {
        0xd53b_d040 => c.r.tpidr,
        0xd51b_d040 => {
            c.r.tpidr = x;
            return;
        }
        0xd53b_d060 => 0,
        0xd53b_e000 => 1_000_000_000,
        0xd53b_e020 | 0xd53b_e040 => unsafe { arm_clock() },
        0xd53b_4200 => (c.r.pstate & 0xf0000000) as u64,
        0xd51b_4200 => {
            c.r.pstate = x as u32 & 0xf0000000;
            return;
        }
        0xd53b_4400 => c.r.fpcr as u64,
        0xd51b_4400 => {
            collect(c);
            c.r.fpcr = x as u32;
            apply_fpcr(c.r.fpcr);
            return;
        }
        0xd53b_4420 => {
            collect(c);
            c.r.fpsr as u64
        }
        0xd51b_4420 => {
            c.r.fpsr = x as u32;
            apply_fpcr(c.r.fpcr);
            return;
        }
        0xd53b_0020 => 0x8444_c004,
        0xd53b_00e0 => 4,
        0xd50b_7420 => {
            let base = x & !63;
            for offset in [0, 16, 32, 48] {
                if !unsafe { arm_write(base + offset, &0, 16) } {
                    c.fault(base + offset);
                    break;
                }
            }
            return;
        }
        0xd50b_7520 => {
            crate::cache::invalidate(x & !63, 64);
            return;
        }
        0xd50b_7b20 | 0xd50b_7a20 | 0xd50b_7e20 => return,
        _ => {
            c.fail(i);
            return;
        }
    };
    c.set(reg, val);
}
