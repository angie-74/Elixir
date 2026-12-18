#[path = "pages.rs"]
mod pages;
#[path = "unwind.rs"]
mod unwind;
use crate::{emit, Block};
use std::collections::HashMap;
use std::ffi::c_void;
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

type Handle = *mut c_void;
#[link(name = "kernel32")]
extern "system" {
    fn VirtualAlloc(base: *mut u8, size: usize, kind: u32, protect: u32) -> *mut u8;
    fn CreateFileMappingW(
        file: Handle,
        attrs: Handle,
        protection: u32,
        high: u32,
        low: u32,
        name: *const u16,
    ) -> Handle;
    fn MapViewOfFile(file: Handle, access: u32, high: u32, low: u32, bytes: usize) -> Handle;
    fn UnmapViewOfFile(view: Handle) -> i32;
    fn CloseHandle(file: Handle) -> i32;
    fn FlushInstructionCache(process: Handle, code: *const u8, size: usize) -> i32;
}

const INVALID: Handle = -1isize as Handle;
const SHARDS: usize = 64;
const SLOTS: usize = 8192;

struct Arena {
    write: *mut u8,
    execute: *mut u8,
    size: usize,
    used: AtomicUsize,
    registered: bool,
    committed: AtomicUsize,
    growth: Mutex<()>,
}
unsafe impl Send for Arena {}
unsafe impl Sync for Arena {}

impl Arena {
    fn new(size: usize) -> Option<Self> {
        unsafe {
            let reserved = size > (128 << 20);
            let flags = if reserved { 0x0400_0040 } else { 0x40 };
            let file = CreateFileMappingW(INVALID, null_mut(), flags, 0, size as u32, null());
            if file.is_null() {
                return None;
            }
            let write = MapViewOfFile(file, 2, 0, 0, size).cast();
            let execute = MapViewOfFile(file, 0x24, 0, 0, size).cast();
            CloseHandle(file);
            let mut arena = Self {
                write,
                execute,
                size,
                used: AtomicUsize::new(unwind::HEADER),
                registered: false,
                committed: AtomicUsize::new(if reserved { 0 } else { size }),
                growth: Mutex::new(()),
            };
            if write.is_null()
                || execute.is_null()
                || !arena.grow(unwind::HEADER)
                || !unwind::register(write, execute, size)
            {
                return None;
            }
            arena.registered = true;
            Some(arena)
        }
    }

    fn grow(&self, end: usize) -> bool {
        if end <= self.committed.load(Ordering::Acquire) {
            return true;
        }
        self.commit_more(end)
    }
    #[cold]
    fn commit_more(&self, end: usize) -> bool {
        let _guard = self.growth.lock().unwrap();
        let start = self.committed.load(Ordering::Acquire);
        if end <= start {
            return true;
        }
        let next = end.next_multiple_of(2 << 20).min(self.size);
        if next < end {
            return false;
        }
        if unsafe { VirtualAlloc(self.write.add(start), next - start, 0x1000, 0x04) }.is_null() {
            return false;
        }
        self.committed.store(next, Ordering::Release);
        true
    }
    fn append(&self, bytes: &[u8]) -> Result<Block, Error> {
        let offset = self
            .used
            .fetch_add(bytes.len().next_multiple_of(16), Ordering::Relaxed);
        if offset + bytes.len() > self.size || !self.grow(offset + bytes.len()) {
            return Err(Error::Full);
        }
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), self.write.add(offset), bytes.len());
            let entry = self.execute.add(offset);
            if FlushInstructionCache(INVALID, entry, bytes.len()) == 0 {
                return Err(Error::Fault);
            }
            Ok(Block(
                std::num::NonZeroUsize::new(entry as usize).ok_or(Error::Fault)?,
            ))
        }
    }
}
impl Drop for Arena {
    fn drop(&mut self) {
        unsafe {
            if !self.write.is_null() {
                UnmapViewOfFile(self.write.cast());
            }
            if !self.execute.is_null() && (!self.registered || unwind::unregister(self.execute)) {
                UnmapViewOfFile(self.execute.cast());
            }
        }
    }
}

pub enum Error {
    Fault,
    Full,
}

#[cfg(test)]
pub(crate) static TEST_EXECUTION: Mutex<()> = Mutex::new(());

static FULL: AtomicU64 = AtomicU64::new(0);
static MODIFIED: AtomicU64 = AtomicU64::new(0);

pub(crate) static GENERATION: AtomicU64 = AtomicU64::new(1);
static SHARED: Mutex<Option<Arc<Cache>>> = Mutex::new(None);

pub struct Cache {
    id: u64,
    arena: Arena,
    pages: pages::Pages,
    blocks: [Mutex<HashMap<u64, Block>>; SHARDS],
}

pub fn generation() -> u64 {
    GENERATION.load(Ordering::Acquire)
}
pub fn matches(cache: &Cache, id: u64) -> bool {
    cache.id == id
}
pub fn invalidate(address: u64, size: usize) {
    if size == 0 {
        return;
    }
    let shared = SHARED.lock().unwrap();
    let Some(cache) = shared.as_ref() else {
        return;
    };
    if cache.pages.intersects(address, size) {
        rotate(cache, &MODIFIED);
    }
}
pub fn retire(cache: &Cache) {
    rotate(cache, &FULL);
}
fn rotate(cache: &Cache, counter: &AtomicU64) {
    if GENERATION
        .compare_exchange(
            cache.id,
            cache.id.wrapping_add(1),
            Ordering::AcqRel,
            Ordering::Relaxed,
        )
        .is_ok()
    {
        counter.fetch_add(1, Ordering::Relaxed);
    }
}

#[no_mangle]
unsafe extern "C" fn arm_cache_stats(out: *mut u64) -> bool {
    let Ok(shared) = SHARED.try_lock() else {
        return false;
    };
    let Some(cache) = shared.as_ref() else {
        return false;
    };
    let values = [
        cache.arena.used.load(Ordering::Relaxed) as u64,
        cache.arena.committed.load(Ordering::Relaxed) as u64,
        cache.arena.size as u64,
        FULL.load(Ordering::Relaxed),
        MODIFIED.load(Ordering::Relaxed),
    ];
    std::ptr::copy_nonoverlapping(values.as_ptr(), out, values.len());
    true
}
pub fn current() -> Option<Arc<Cache>> {
    let mut shared = SHARED.lock().unwrap();
    let id = generation();
    if shared.as_ref().is_none_or(|cache| cache.id != id) {
        *shared = None;
        let arena = [512, 128, 64, 32, 16]
            .into_iter()
            .find_map(|mb| Arena::new(mb << 20))?;
        *shared = Some(Arc::new(Cache {
            id,
            arena,
            pages: pages::Pages::new(),
            blocks: std::array::from_fn(|_| Mutex::new(HashMap::new())),
        }));
    }
    shared.clone()
}

extern "C" {
    fn arm_tracing() -> bool;
    fn arm_metrics(blocks: u64, compiled: u64, compile_us: u64, lock_us: u64, bytes: u64);
}

#[derive(Default)]
struct Metrics {
    blocks: u64,
    compiled: u64,
    compile_ns: u64,
    lock_ns: u64,
    bytes: u64,
}

#[derive(Clone, Copy, Default)]
#[repr(C)]
struct Slot {
    pc: u64,
    body: Option<Block>,
}
const _: () = {
    assert!(std::mem::size_of::<Slot>() == 16);
    assert!(std::mem::offset_of!(Slot, body) == 8);
};

#[inline(always)]
pub(crate) fn index(pc: u64) -> usize {
    ((pc as usize >> 2) ^ (pc as usize >> 15)) & (SLOTS - 1)
}
pub struct Hot {
    tracing: bool,
    metrics: Metrics,
    slots: Vec<Slot>,
    entry: usize,
    arena_size: usize,
    id: u64,
    compiler: emit::Emitter,
}
impl Drop for Hot {
    fn drop(&mut self) {
        self.flush();
    }
}
impl Hot {
    #[cold]
    fn flush(&mut self) {
        if self.metrics.blocks == 0 {
            return;
        }
        let m = std::mem::take(&mut self.metrics);
        unsafe {
            arm_metrics(
                m.blocks,
                m.compiled,
                m.compile_ns / 1000,
                m.lock_ns / 1000,
                m.bytes,
            );
        }
    }
    pub fn new() -> Self {
        Self {
            tracing: unsafe { arm_tracing() },
            metrics: Metrics::default(),
            slots: Vec::new(),
            entry: 0,
            arena_size: 0,
            id: 0,
            compiler: emit::Emitter::default(),
        }
    }
    #[inline(always)]
    pub unsafe fn run(&self, block: Block, c: &mut crate::Cpu, ret: u64, budget: u32) {
        let mut args = unwind::RunArgs {
            cpu: std::ptr::from_mut(c).cast(),
            block: block.0.get(),
            slots: self.slots.as_ptr(),
            ret,
            epoch: c.epoch,
            generation: self.id,
            budget: budget.max(1),
            fault_offset: 0,
            fault_address: 0,
        };
        if !unwind::arm_dispatch(self.entry, &mut args, self.arena_size) {
            c.r.pc = c.r.pc.wrapping_add(args.fault_offset as u64);
            c.fault(args.fault_address);
        }
    }
    pub fn reset(&mut self) {
        *self = Self::new();
    }
    #[inline(always)]
    pub fn get(&mut self, cache: &Cache, pc: u64) -> Result<Block, Error> {
        if self.tracing {
            if self.metrics.blocks >= 262144 || self.metrics.compiled >= 4096 {
                self.flush();
                self.tracing = unsafe { arm_tracing() };
            }
            self.metrics.blocks += 1;
        }
        if self.id != cache.id {
            self.slots.clear();
            self.slots.resize(SLOTS, Slot::default());
            self.id = cache.id;
            self.entry = cache.arena.execute as usize;
            self.arena_size = cache.arena.size;
        }
        let index = index(pc);
        let slot = &mut self.slots[index];
        if slot.pc == pc {
            if let Some(block) = slot.body {
                return Ok(block);
            }
        }
        let block =
            self.compiler
                .lookup(cache, index, pc, self.tracing.then_some(&mut self.metrics))?;
        if generation() != cache.id {
            return Err(Error::Full);
        }
        *slot = Slot {
            pc,
            body: Some(block),
        };
        Ok(block)
    }
}

impl emit::Emitter {
    #[cold]
    fn lookup(
        &mut self,
        cache: &Cache,
        index: usize,
        pc: u64,
        mut metrics: Option<&mut Metrics>,
    ) -> Result<Block, Error> {
        let start = metrics.as_ref().map(|_| std::time::Instant::now());
        let mut table = cache.blocks[index % SHARDS].lock().unwrap();
        if let (Some(m), Some(begin)) = (metrics.as_deref_mut(), start) {
            m.lock_ns += begin.elapsed().as_nanos() as u64;
        }
        if let Some(&block) = table.get(&pc) {
            return Ok(block);
        }
        let compile = metrics.as_ref().map(|_| std::time::Instant::now());
        cache.pages.track(pc);
        if pc & 4095 > 4096 - 256 {
            cache.pages.track(pc.wrapping_add(255));
        }
        self.chain_id = cache.id;
        let bytes = self.translate(pc)?;
        let block = cache.arena.append(bytes)?;
        table.insert(pc, block);
        if let (Some(m), Some(begin)) = (metrics, compile) {
            m.compiled += 1;
            m.bytes += bytes.len() as u64;
            m.compile_ns += begin.elapsed().as_nanos() as u64;
        }
        Ok(block)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cache_commits_only_the_needed_chunks() {
        let arena = Arena::new(512 << 20).expect("reserve translation cache");
        assert_eq!(arena.committed.load(Ordering::Acquire), 2 << 20);
        assert!(!arena.grow(arena.size + 1));
        assert_eq!(arena.committed.load(Ordering::Acquire), 2 << 20);
        let offset = (2 << 20) - 16;
        arena.used.store(offset, Ordering::Relaxed);
        let block = arena.append(&[0x90; 32]).ok().unwrap();
        assert_eq!(arena.committed.load(Ordering::Acquire), 4 << 20);
        assert_eq!(block.0.get(), arena.execute as usize + offset);
        unsafe {
            assert_eq!(
                std::slice::from_raw_parts(arena.execute.add(offset), 32),
                &[0x90; 32]
            );
        }
        assert!(arena.grow(4096));
        assert_eq!(arena.committed.load(Ordering::Acquire), 4 << 20);
    }

    #[test]
    fn concurrent_publishers_keep_one_reservation() {
        let arena = Arena::new(512 << 20).unwrap();
        arena.used.store((2 << 20) - 32, Ordering::Relaxed);
        std::thread::scope(|scope| {
            for byte in 1..=8 {
                let cache = &arena;
                scope.spawn(move || {
                    let input = [byte; 64];
                    let block = cache.append(&input).ok().unwrap();
                    let offset = block.0.get() - cache.execute as usize;
                    unsafe {
                        assert_eq!(
                            std::slice::from_raw_parts(cache.execute.add(offset), 64),
                            &input
                        );
                    }
                });
            }
        });
        assert_eq!(arena.committed.load(Ordering::Acquire), 4 << 20);
    }
}
