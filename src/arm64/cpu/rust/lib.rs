mod cache;
mod emit;
mod integer;
mod memory;
mod services;
mod simd;
mod system;

use std::cell::{Cell, RefCell};
use std::ffi::c_void;
use std::sync::atomic::{AtomicU64, Ordering};

type Op = extern "C" fn(&mut Cpu, u32);
#[derive(Clone, Copy)]
#[repr(transparent)]
struct Block(std::num::NonZeroUsize);

#[derive(Clone, Copy, Default)]
#[repr(C, align(16))]
struct Registers {
    x: [u64; 31],
    v: [u128; 32],
    sp: u64,
    pc: u64,
    tpidr: u64,
    fpcr: u32,
    fpsr: u32,
    pstate: u32,
}

#[derive(Default, Clone, Copy, Debug, PartialEq, Eq)]
#[repr(C, u8)]
enum Reservation {
    #[default]
    Empty,
    Held((u64, u32, u128)),
}

#[derive(Default)]
#[repr(C)]
struct Cpu {
    r: Registers,
    stop: u32,
    detail: u64,
    epoch: u64,
    invocation: *mut c_void,
    exclusive: Reservation,
}

const _: () = {
    assert!(std::mem::offset_of!(Registers, v) == 256);
    assert!(std::mem::offset_of!(Registers, sp) == 768);
    assert!(std::mem::offset_of!(Registers, pc) == 776);
    assert!(std::mem::offset_of!(Registers, pstate) == 800);
    assert!(std::mem::size_of::<Registers>() == 816);
};

impl Cpu {
    #[inline(always)]
    fn x(&self, index: u32) -> u64 {
        if index == 31 {
            0
        } else {
            self.r.x[index as usize]
        }
    }
    #[inline(always)]
    fn xsp(&self, index: u32) -> u64 {
        if index == 31 {
            self.r.sp
        } else {
            self.r.x[index as usize]
        }
    }
    #[inline(always)]
    fn set(&mut self, index: u32, value: u64) {
        if index != 31 {
            self.r.x[index as usize] = value
        }
    }
    #[inline(always)]
    fn set_sp(&mut self, index: u32, value: u64) {
        if index == 31 {
            self.r.sp = value
        } else {
            self.r.x[index as usize] = value
        }
    }
    fn fail(&mut self, i: u32) {
        self.stop = 3;
        self.detail = i as u64;
    }
    fn fault(&mut self, addr: u64) {
        self.stop = 2;
        self.detail = addr;
    }
}

extern "C" {
    fn arm_leaf(call: *mut c_void, imm: u32, regs: *mut Registers) -> bool;
    fn arm_service(call: *mut c_void, imm: u32, regs: *mut Registers) -> bool;
}

static STOP: AtomicU64 = AtomicU64::new(0);

thread_local! {
    static ACTIVE: Cell<Option<u64>> = const { Cell::new(None) };
    static HOT: RefCell<cache::Hot> = RefCell::new(cache::Hot::new());
}

fn execute(c: &mut Cpu, call: *mut c_void, ret: u64, epoch: u64) -> u32 {
    c.epoch = epoch;
    c.invocation = call;
    let mut previous = std::sync::Weak::<cache::Cache>::new();
    loop {
        if STOP.load(Ordering::Acquire) != epoch {
            return 4;
        }
        c.stop = 0;
        let mut cache = previous.upgrade();
        let saved = system::enter(c);
        HOT.with_borrow_mut(|hot| 'dispatch: loop {
            if STOP.load(Ordering::Acquire) != epoch {
                c.stop = 4;
                break;
            }
            if c.r.pc == ret {
                break;
            }
            if c.r.pc & 3 != 0 || c.r.pc < 65536 {
                c.fault(c.r.pc);
                break;
            }
            let id = cache::generation();
            let code = match &cache {
                Some(existing) if cache::matches(existing, id) => existing,
                _ => {
                    drop(cache.take());
                    let Some(next) = cache::current() else {
                        c.stop = 5;
                        break;
                    };
                    previous = std::sync::Arc::downgrade(&next);
                    cache = Some(next);
                    match &cache {
                        Some(code) => code,
                        None => {
                            c.stop = 5;
                            break;
                        }
                    }
                }
            };
            for _ in 0..32 {
                match hot.get(code, c.r.pc) {
                    Ok(block) => unsafe { hot.run(block, c, ret, 32) },
                    Err(cache::Error::Fault) => {
                        c.fault(c.r.pc);
                        break 'dispatch;
                    }
                    Err(cache::Error::Full) => {
                        cache::retire(code);
                        continue 'dispatch;
                    }
                }
                if c.stop != 0 || c.r.pc == ret {
                    break 'dispatch;
                }
                if c.r.pc & 3 != 0 || c.r.pc < 65536 {
                    c.fault(c.r.pc);
                    break 'dispatch;
                }
                if cache::generation() != id {
                    continue 'dispatch;
                }
            }
        });
        drop(cache);
        system::leave(c, saved);
        if STOP.load(Ordering::Acquire) != epoch {
            return 4;
        }
        if c.stop != 1 {
            return c.stop;
        }
        c.exclusive = Reservation::Empty;
        if !unsafe { arm_service(call, c.detail as u32, &mut c.r) } {
            return 1;
        }
    }
}

#[no_mangle]
unsafe extern "C" fn arm_run(
    regs: *mut Registers,
    call: *mut c_void,
    ret: u64,
    detail: *mut u64,
) -> u32 {
    let previous = ACTIVE.get();
    let epoch = previous.unwrap_or_else(|| STOP.load(Ordering::Acquire));
    ACTIVE.set(Some(epoch));
    let mut c = Cpu {
        r: *regs,
        ..Cpu::default()
    };
    let status = execute(&mut c, call, ret, epoch);
    *regs = c.r;
    if status == 0 {
        (*regs).pc = ret + 4;
    }
    *detail = c.detail;
    ACTIVE.set(previous);
    status
}

#[no_mangle]
extern "C" fn arm_stop() {
    STOP.fetch_add(1, Ordering::AcqRel);
}

#[no_mangle]
extern "C" fn arm_invalidate(address: u64, size: usize) {
    cache::invalidate(address, size);
}

#[no_mangle]
extern "C" fn arm_release() {
    if ACTIVE.get().is_none() {
        HOT.with_borrow_mut(|hot| hot.reset());
    }
}
