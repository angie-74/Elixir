use super::{Slot, GENERATION, SLOTS};
use crate::{Registers, STOP};
use std::mem::{offset_of, size_of};

pub(super) const HEADER: usize = 256;
const LINK: usize = 112;
const EXIT: usize = 192;
const INFO: usize = 208;
const TABLE: usize = 232;
const FRAME: u8 = 64;
const SAVED: [u8; 7] = [3, 6, 7, 12, 13, 14, 15];

#[repr(C)]
pub(super) struct RunArgs {
    pub cpu: *mut std::ffi::c_void,
    pub block: usize,
    pub slots: *const Slot,
    pub ret: u64,
    pub epoch: u64,
    pub generation: u64,
    pub budget: u32,
    pub fault_offset: u32,
    pub fault_address: u64,
}

const _: () = {
    assert!(size_of::<RunArgs>() == 64);
    assert!(offset_of!(RunArgs, cpu) == 0);
    assert!(offset_of!(RunArgs, block) == 8);
    assert!(offset_of!(RunArgs, slots) == 16);
    assert!(offset_of!(RunArgs, ret) == 24);
    assert!(offset_of!(RunArgs, epoch) == 32);
    assert!(offset_of!(RunArgs, generation) == 40);
    assert!(offset_of!(RunArgs, budget) == 48);
    assert!(offset_of!(RunArgs, fault_offset) == 52);
    assert!(offset_of!(RunArgs, fault_address) == 56);
    assert!(SLOTS.is_power_of_two());
    assert!((8 + SAVED.len() * 8 + FRAME as usize) % 16 == 0);
    assert!(FRAME >= 64 && FRAME % 8 == 0 && FRAME < 128);
    assert!(INFO % 4 == 0 && TABLE % 4 == 0 && TABLE + 12 <= HEADER);
};

#[link(name = "kernel32")]
extern "system" {
    fn RtlAddFunctionTable(table: *const u32, count: u32, base: u64) -> u8;
    fn RtlDeleteFunctionTable(table: *const u32) -> u8;
}

extern "C" {
    pub(super) fn arm_dispatch(entry: usize, args: *mut RunArgs, size: usize) -> bool;
}

fn entry(base: u64, size: u32) -> Vec<u8> {
    let mut bytes = Vec::<u8>::with_capacity(HEADER);
    let mut records = Vec::with_capacity(8);
    for reg in SAVED {
        if reg >= 8 {
            bytes.push(0x41);
        }
        bytes.push(0x50 | (reg & 7));
        records.push([bytes.len() as u8, reg << 4]);
    }
    bytes.extend([0x48, 0x83, 0xec, FRAME]);
    let prologue = bytes.len() as u8;
    records.push([prologue, ((FRAME / 8 - 1) << 4) | 2]);
    bytes.extend([0x48, 0x8b, 0x19, 0x48, 0x8b, 0x71, 16, 0x48, 0xbf]);
    bytes.extend((GENERATION.as_ptr() as u64).to_le_bytes());
    bytes.extend([0x4c, 0x8b, 0x61, 24, 0x49, 0xbd]);
    bytes.extend((STOP.as_ptr() as u64).to_le_bytes());
    bytes.extend([0x4c, 0x8b, 0x71, 32, 0x44, 0x8b, 0x79, 48]);
    bytes.extend([0x48, 0x8b, 0x41, 40, 0x48, 0x89, 0x44, 0x24, 48]);
    for (offset, target) in [(32, EXIT), (40, LINK)] {
        bytes.extend([0x48, 0xb8]);
        bytes.extend((base + target as u64).to_le_bytes());
        bytes.extend([0x48, 0x89, 0x44, 0x24, offset]);
    }
    bytes.extend([0xff, 0x61, 8]);
    assert!(bytes.len() <= LINK && EXIT - LINK < 128);
    bytes.resize(LINK, 0x90);
    let leave = |v: &mut Vec<u8>, cc| {
        v.extend([cc, (EXIT - v.len() - 2) as u8]);
    };
    bytes.extend([0x41, 0xff, 0xcf]);
    leave(&mut bytes, 0x74);
    bytes.extend([0x4d, 0x39, 0x75, 0]);
    leave(&mut bytes, 0x75);
    bytes.extend([0x48, 0x8b, 0x0f, 0x48, 0x3b, 0x4c, 0x24, 48]);
    leave(&mut bytes, 0x75);
    bytes.extend([0x48, 0x8b, 0x83]);
    bytes.extend((offset_of!(Registers, pc) as u32).to_le_bytes());
    bytes.extend([0x4c, 0x39, 0xe0]);
    leave(&mut bytes, 0x74);
    bytes.extend([0x48, 0x85, 0xc0]);
    leave(&mut bytes, 0x74);
    bytes.extend([
        0x89, 0xc1, 0x89, 0xc2, 0xc1, 0xe9, 2, 0xc1, 0xea, 15, 0x31, 0xd1, 0x81, 0xe1,
    ]);
    bytes.extend(((SLOTS - 1) as u32).to_le_bytes());
    bytes.extend([0xc1, 0xe1, 4, 0x48, 0x39, 0x04, 0x0e]);
    leave(&mut bytes, 0x75);
    bytes.extend([0xff, 0x64, 0x0e, 8]);
    assert!(bytes.len() <= EXIT);
    bytes.resize(EXIT, 0x90);
    bytes.extend([0x48, 0x83, 0xc4, FRAME]);
    for reg in SAVED.into_iter().rev() {
        if reg >= 8 {
            bytes.push(0x41);
        }
        bytes.push(0x58 | (reg & 7));
    }
    bytes.push(0xc3);
    assert_eq!(bytes.len(), INFO);
    bytes.extend([1, prologue, records.len() as u8, 0]);
    for record in records.into_iter().rev() {
        bytes.extend(record);
    }
    assert!(bytes.len() <= TABLE);
    bytes.resize(TABLE, 0);
    for word in [0, size, INFO as u32] {
        bytes.extend(word.to_le_bytes());
    }
    bytes.resize(HEADER, 0);
    bytes
}

pub(super) unsafe fn register(write: *mut u8, execute: *mut u8, size: usize) -> bool {
    if !(HEADER..=u32::MAX as usize).contains(&size) {
        return false;
    }
    let header = entry(execute as u64, size as u32);
    std::ptr::copy_nonoverlapping(header.as_ptr(), write, HEADER);
    super::FlushInstructionCache(super::INVALID, execute, HEADER) != 0
        && RtlAddFunctionTable(execute.add(TABLE).cast(), 1, execute as u64) != 0
}

pub(super) unsafe fn unregister(execute: *mut u8) -> bool {
    RtlDeleteFunctionTable(execute.add(TABLE).cast()) != 0
}
