use std::collections::BTreeMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;

const SLOTS: usize = 4096;
const TAG: u64 = !0xffff;

pub(super) struct Pages {
    recent: Box<[AtomicU64]>,
    groups: Mutex<BTreeMap<u64, u16>>,
}

fn page_bit(address: u64) -> u16 {
    1 << ((address >> 12) & 15)
}

impl Pages {
    pub(super) fn new() -> Self {
        Self {
            recent: (0..SLOTS).map(|_| AtomicU64::new(0)).collect(),
            groups: Mutex::new(BTreeMap::new()),
        }
    }

    #[inline]
    fn slot(&self, base: u64) -> &AtomicU64 {
        let hash = (base >> 16) ^ (base >> 28) ^ (base >> 40) ^ (base >> 52);
        &self.recent[hash as usize & (SLOTS - 1)]
    }

    #[inline]
    pub(super) fn track(&self, addr: u64) {
        let base = addr & TAG;
        let bit = page_bit(addr);
        let slot = self.slot(base);
        let entry = slot.load(Ordering::SeqCst);
        if entry & TAG == base && entry as u16 & bit != 0 {
            return;
        }
        let mut groups = self.groups.lock().unwrap();
        let bits = groups.entry(base).or_default();
        *bits |= bit;
        slot.store(base | u64::from(*bits), Ordering::SeqCst);
    }

    pub(super) fn intersects(&self, addr: u64, size: usize) -> bool {
        if size == 0 {
            return false;
        }
        let end = addr.saturating_add((size - 1) as u64);
        let first = addr & TAG;
        let last = end & TAG;
        let from = !(page_bit(addr) - 1);
        let through = page_bit(end) | (page_bit(end) - 1);
        if first == last {
            let entry = self.slot(first).load(Ordering::SeqCst);
            if entry == 0 || entry & TAG == first {
                return entry as u16 & from & through != 0;
            }
        }
        let groups = self.groups.lock().unwrap();
        groups.range(first..=last).any(|(&base, &bits)| {
            let lo = if base == first { from } else { u16::MAX };
            let hi = if base == last { through } else { u16::MAX };
            bits & lo & hi != 0
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeSet;

    #[test]
    fn matches_touched_pages_only() {
        let pages = Pages::new();
        assert!(!pages.intersects(0, usize::MAX));
        pages.track(0x12abc);
        pages.track(0x21abc);
        assert!(!pages.intersects(0x12abc, 0));
        assert!(pages.intersects(0x12000, 1));
        assert!(pages.intersects(0x12fff, 1));
        assert!(!pages.intersects(0x11000, 4096));
        assert!(pages.intersects(0x11000, 4097));
        assert!(!pages.intersects(0x13000, 0xe000));
        assert!(pages.intersects(0x13000, 0xe001));
        assert!(pages.intersects(0x12fff, 0xe001));
        assert!(!pages.intersects(0x22000, usize::MAX));
    }

    #[test]
    fn handles_zero_and_saturating_end() {
        let pages = Pages::new();
        pages.track(0);
        assert!(pages.intersects(1, 1));
        assert!(!pages.intersects(u64::MAX, 2));
        pages.track(u64::MAX);
        assert!(pages.intersects(u64::MAX, usize::MAX));
        assert!(pages.intersects(u64::MAX - 4096, 2));
        assert!(!pages.intersects(4096, usize::MAX - 8191));
    }

    #[test]
    fn unrelated_large_ranges_and_gib_aliases_do_not_match() {
        let pages = Pages::new();
        let pc = 0x7ffe_1234_5000;
        pages.track(pc);
        assert!(!pages.intersects(pc + (1 << 30), 64));
        assert!(!pages.intersects(pc - (1 << 30), 4096));
        assert!(!pages.intersects(pc + 4096, 1 << 34));
        assert!(pages.intersects(pc - (1 << 34), (1 << 34) + 1));
        assert!(!pages.intersects(pc - (1 << 34), 1 << 34));
    }

    #[test]
    fn front_cache_conflicts_retain_every_page() {
        let pages = Pages::new();
        let a = 0x10000;
        let b = 0x10000000;
        assert!(std::ptr::eq(pages.slot(a), pages.slot(b)));
        for k in 0..16 {
            pages.track(a + k * 4096);
            pages.track(b + 0x7000);
            assert!(pages.intersects(a, 1));
            assert!(!pages.intersects(b, 1));
        }
        pages.track(a);
        assert!(pages.intersects(a + 0xffff, 1));
        assert!(pages.intersects(b + 0x7000, 1));
        assert!(!pages.intersects(b + 0x8000, 1));
    }

    #[test]
    fn concurrent_publication_preserves_disjoint_bits() {
        let pages = Pages::new();
        std::thread::scope(|scope| {
            for k in 0..16 {
                let pages = &pages;
                scope.spawn(move || {
                    for n in 0..64 {
                        let addr = n * 0x10010000 + k * 4096;
                        pages.track(addr);
                        assert!(pages.intersects(addr + 1, 1));
                    }
                });
            }
        });
        for n in 0..64 {
            for k in 0..16 {
                assert!(pages.intersects(n * 0x10010000 + k * 4096, 1));
            }
        }
    }

    #[test]
    fn matches_an_exact_reference_set() {
        let pages = Pages::new();
        let mut expected = BTreeSet::new();
        let mut seed = 11u64;
        let mut next = || {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1);
            seed >> 32
        };
        for _ in 0..12000 {
            let pc = next();
            pages.track(pc);
            expected.insert(pc >> 12);
            let addr = next();
            let size = (next() & 0x7ffff) as usize;
            let found = size != 0
                && expected
                    .range((addr >> 12)..=((addr + size as u64 - 1) >> 12))
                    .next()
                    .is_some();
            assert_eq!(pages.intersects(addr, size), found);
        }
    }
}
