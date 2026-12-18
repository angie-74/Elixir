use crate::{emit, Block};
use std::collections::HashMap;
use std::ffi::c_void;
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

type Handle = *mut c_void;
#[link(name = "kernel32")]
extern "system" {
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
}
unsafe impl Send for Arena {}
unsafe impl Sync for Arena {}

impl Arena {
    fn new(size: usize) -> Option<Self> {
        unsafe {
            let file = CreateFileMappingW(INVALID, null_mut(), 0x40, 0, size as u32, null());
            if file.is_null() {
                return None;
            }
            let write = MapViewOfFile(file, 2, 0, 0, size).cast();
            let execute = MapViewOfFile(file, 0x24, 0, 0, size).cast();
            CloseHandle(file);
            let arena = Self {
                write,
                execute,
                size,
                used: AtomicUsize::new(0),
            };
            if write.is_null() || execute.is_null() {
                None
            } else {
                Some(arena)
            }
        }
    }

    fn append(&self, bytes: &[u8]) -> Result<Block, Error> {
        let offset = self
            .used
            .fetch_add(bytes.len().next_multiple_of(16), Ordering::Relaxed);
        if offset + bytes.len() > self.size {
            return Err(Error::Full);
        }
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), self.write.add(offset), bytes.len());
            let entry = self.execute.add(offset);
            if FlushInstructionCache(INVALID, entry, bytes.len()) == 0 {
                return Err(Error::Fault);
            }
            Ok(std::mem::transmute::<*mut u8, Block>(entry))
        }
    }
}
impl Drop for Arena {
    fn drop(&mut self) {
        unsafe {
            if !self.write.is_null() {
                UnmapViewOfFile(self.write.cast());
            }
            if !self.execute.is_null() {
                UnmapViewOfFile(self.execute.cast());
            }
        }
    }
}

pub enum Error {
    Fault,
    Full,
}

pub(crate) static GENERATION: AtomicU64 = AtomicU64::new(1);
static SHARED: Mutex<Option<Arc<Cache>>> = Mutex::new(None);

pub struct Cache {
    id: u64,
    arena: Arena,
    pages: Box<[AtomicU64]>,
    blocks: [Mutex<HashMap<u64, Block>>; SHARDS],
}

pub fn generation() -> u64 {
    GENERATION.load(Ordering::Acquire)
}
pub fn matches(cache: &Cache, id: u64) -> bool {
    cache.id == id
}
impl Cache {
    fn page(&self, number: u64) -> (&AtomicU64, u64) {
        (
            &self.pages[(number as usize >> 6) & (self.pages.len() - 1)],
            1 << (number & 63),
        )
    }
    fn track(&self, address: u64) {
        let (mask, bit) = self.page(address >> 12);
        mask.fetch_or(bit, Ordering::SeqCst);
    }
}
pub fn invalidate(address: u64, size: usize) {
    if size == 0 {
        return;
    }
    let shared = SHARED.lock().unwrap();
    let Some(cache) = shared.as_ref() else {
        return;
    };
    let first = address >> 12;
    let last = address.saturating_add(size as u64 - 1) >> 12;
    if last - first > 256
        || (first..=last).any(|page| {
            let (mask, bit) = cache.page(page);
            mask.load(Ordering::SeqCst) & bit != 0
        })
    {
        retire(cache);
    }
}
pub fn retire(cache: &Cache) {
    let _ = GENERATION.compare_exchange(
        cache.id,
        cache.id.wrapping_add(1),
        Ordering::AcqRel,
        Ordering::Relaxed,
    );
}
pub fn current() -> Option<Arc<Cache>> {
    let mut shared = SHARED.lock().unwrap();
    let id = generation();
    if shared.as_ref().is_none_or(|cache| cache.id != id) {
        *shared = None;
        let arena = [128, 64, 32, 16]
            .into_iter()
            .find_map(|mb| Arena::new(mb << 20))?;
        *shared = Some(Arc::new(Cache {
            id,
            arena,
            pages: (0..4096).map(|_| AtomicU64::new(0)).collect(),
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

pub struct Hot {
    tracing: bool,
    metrics: Metrics,
    slots: Vec<(u64, Option<Block>)>,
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
            id: 0,
            compiler: emit::Emitter::default(),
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
            self.slots.resize(SLOTS, (0, None));
            self.id = cache.id;
        }
        let index = ((pc as usize >> 2) ^ (pc as usize >> 15)) & (SLOTS - 1);
        let slot = &mut self.slots[index];
        if slot.0 == pc {
            if let Some(block) = slot.1 {
                return Ok(block);
            }
        }
        let block =
            self.compiler
                .lookup(cache, index, pc, self.tracing.then_some(&mut self.metrics))?;
        if generation() != cache.id {
            return Err(Error::Full);
        }
        *slot = (pc, Some(block));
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
        cache.track(pc);
        if pc & 4095 > 4096 - 256 {
            cache.track(pc.wrapping_add(255));
        }
        self.chain_id = if metrics.is_none() { cache.id } else { 0 };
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
