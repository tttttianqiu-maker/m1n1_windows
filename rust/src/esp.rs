// SPDX-License-Identifier: MIT
#![deny(unsafe_op_in_unsafe_fn)]

//! Small files from an EFI System Partition on the internal SSD, for the J613
//! standalone launch (hv_autonomous_runtime_j613.c): its switches file and the
//! trackpad firmware, which assisted mode reads from the host's firmware/
//! folder instead.
//!
//! Every failure is an error code, never a panic: a panic reboots the machine
//! (lib.rs panic handler), and a missing or unreadable file must only fall
//! back to the existing proxy path.

use crate::c_size_t;
use crate::gpt;
use crate::nvme;
use alloc::vec::Vec;
use core::ffi::{c_char, c_int, c_void, CStr};
use fatfs::{FileSystem, FsOptions, Read, Seek, SeekFrom};
use uuid::Uuid;

/// GPT type of an EFI System Partition.
const ESP_TYPE: Uuid = Uuid::from_u128(0xc12a7328_f81f_11d2_ba4b_00a0c93ec93b);

const ERR_ARGS: c_int = -1;
const ERR_NOT_FOUND: c_int = -2;
const ERR_TOO_BIG: c_int = -3;
const ERR_IO: c_int = -4;
const ERR_NO_MEMORY: c_int = -5;

fn read_from(offset: u64, path: &str, max: usize) -> Result<Vec<u8>, c_int> {
    let storage = nvme::NVMEStorage::new(1, offset);
    let opts = FsOptions::new().update_accessed_date(false);
    let fs = FileSystem::new(storage, opts).map_err(|_| ERR_NOT_FOUND)?;
    let mut file = fs.root_dir().open_file(path).map_err(|_| ERR_NOT_FOUND)?;

    let size = file.seek(SeekFrom::End(0)).map_err(|_| ERR_IO)? as usize;
    if size > max {
        return Err(ERR_TOO_BIG);
    }
    file.seek(SeekFrom::Start(0)).map_err(|_| ERR_IO)?;

    let mut buf: Vec<u8> = Vec::new();
    buf.try_reserve_exact(size).map_err(|_| ERR_NO_MEMORY)?;
    buf.resize(size, 0);
    let mut slice = &mut buf[..];
    while !slice.is_empty() {
        let read = file.read(slice).map_err(|_| ERR_IO)?;
        if read == 0 {
            return Err(ERR_IO);
        }
        slice = &mut slice[read..];
    }
    Ok(buf)
}

/// Reads `path` from ESP number `*esp` (the index among ESP-type GPT
/// entries), or, when `*esp` is negative, from the first ESP that has it and
/// stores that ESP's number in `*esp`.
fn read_esp_file(path: &str, max: usize, esp: &mut i32) -> Result<Vec<u8>, c_int> {
    let mut pt = gpt::GPT::new(nvme::NVMEStorage::new(1, 0)).map_err(|_| ERR_IO)?;
    let mut seen: i32 = 0;

    // A GPT normally has 128 entries; bound the scan if the header is odd.
    for i in 0..core::cmp::min(pt.count(), 256) {
        let part = match pt.index(i) {
            Ok(part) => part,
            Err(_) => return Err(ERR_IO),
        };
        if part.get_type_guid() != ESP_TYPE {
            continue;
        }
        let number = seen;
        seen += 1;
        if *esp >= 0 && number != *esp {
            continue;
        }
        match read_from(part.get_starting_lba(), path, max) {
            Ok(buf) => {
                *esp = number;
                return Ok(buf);
            }
            Err(ERR_NOT_FOUND) if *esp < 0 => continue,
            Err(err) => return Err(err),
        }
    }
    Err(ERR_NOT_FOUND)
}

/// C: int rust_esp_read_file(const char *path, size_t max, int *esp,
///                           void **data, size_t *size);
/// 0 on success (data from malloc, caller frees), negative otherwise:
/// -1 bad arguments, -2 not found, -3 larger than max, -4 I/O, -5 no memory.
/// nvme_init() must have succeeded.
#[no_mangle]
pub unsafe extern "C" fn rust_esp_read_file(
    raw_path: *const c_char,
    max: c_size_t,
    esp: *mut c_int,
    data: *mut *mut c_void,
    size: *mut c_size_t,
) -> c_int {
    if raw_path.is_null() || esp.is_null() || data.is_null() || size.is_null() {
        return ERR_ARGS;
    }
    let path = match unsafe { CStr::from_ptr(raw_path) }.to_str() {
        Ok(path) => path,
        Err(_) => return ERR_ARGS,
    };
    let mut number: i32 = unsafe { *esp };

    match read_esp_file(path, max, &mut number) {
        Ok(buf) => {
            unsafe {
                *esp = number;
                *size = buf.len();
                // An empty Vec has no allocation that C could free().
                *data = if buf.is_empty() {
                    core::ptr::null_mut()
                } else {
                    buf.leak().as_mut_ptr() as *mut c_void
                };
            }
            0
        }
        Err(err) => err,
    }
}
