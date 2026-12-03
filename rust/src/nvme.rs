// SPDX-License-Identifier: MIT
use crate::println;
use alloc::boxed::Box;
use core::cmp::min;
use core::ffi::c_void;
use fatfs::SeekFrom;

extern "C" {
    fn nvme_read(nsid: u32, lba: u64, buffer: *mut c_void) -> bool;
    fn nvme_write(nsid: u32, lba: u64, buffer: *const c_void) -> bool;
}

const SECTOR_SIZE: usize = 4096;

pub type Error = ();

#[repr(C, align(4096))]
struct SectorBuffer([u8; SECTOR_SIZE]);

fn alloc_sector_buf() -> Box<SectorBuffer> {
    let p: Box<SectorBuffer> = unsafe { Box::new_zeroed().assume_init() };
    debug_assert_eq!(0, p.0.as_ptr().align_offset(4096));
    p
}

pub struct NVMEStorage {
    nsid: u32,
    offset: u64,
    lba: Option<u64>,
    buf: Box<SectorBuffer>,
    pos: u64,
    /// Sectors from `offset` this storage may touch (None: unbounded, reads only).
    limit: Option<u64>,
    writable: bool,
}

impl NVMEStorage {
    pub fn new(nsid: u32, offset: u64) -> NVMEStorage {
        NVMEStorage {
            nsid: nsid,
            offset: offset,
            lba: None,
            buf: alloc_sector_buf(),
            pos: 0,
            limit: None,
            writable: false,
        }
    }

    /// A writable view of one partition, `sectors` long from `offset`:
    /// nothing outside it is read or written. Writes go straight to the
    /// device (read-modify-write of one 4 KiB sector), so there is no cache to
    /// lose when the filesystem drops this storage.
    pub fn new_writable(nsid: u32, offset: u64, sectors: u64) -> NVMEStorage {
        NVMEStorage {
            limit: Some(sectors),
            writable: true,
            ..NVMEStorage::new(nsid, offset)
        }
    }

    fn check(&self, lba: u64) -> Result<(), Error> {
        match self.limit {
            Some(limit) if lba >= limit => Err(()),
            _ => Ok(()),
        }
    }

    fn load(&mut self, lba: u64) -> Result<(), Error> {
        if Some(lba) == self.lba {
            return Ok(());
        }
        self.check(lba)?;
        self.lba = None;
        let dev_lba = lba + self.offset;
        if !unsafe { nvme_read(self.nsid, dev_lba, self.buf.0.as_mut_ptr() as *mut c_void) } {
            println!("nvme_read({}, {}) failed", self.nsid, dev_lba);
            return Err(());
        }
        self.lba = Some(lba);
        Ok(())
    }
}

impl fatfs::IoBase for NVMEStorage {
    type Error = Error;
}

impl fatfs::Read for NVMEStorage {
    fn read(&mut self, mut buf: &mut [u8]) -> Result<usize, Self::Error> {
        let mut read = 0;

        while !buf.is_empty() {
            let lba = self.pos / SECTOR_SIZE as u64;
            let off = self.pos as usize % SECTOR_SIZE;

            self.load(lba)?;
            let copy_len = min(SECTOR_SIZE - off, buf.len());
            buf[..copy_len].copy_from_slice(&self.buf.0[off..off + copy_len]);
            buf = &mut buf[copy_len..];
            read += copy_len;
            self.pos += copy_len as u64;
        }
        Ok(read)
    }
}

impl fatfs::Write for NVMEStorage {
    fn write(&mut self, mut buf: &[u8]) -> Result<usize, Self::Error> {
        let mut written = 0;

        if !self.writable {
            return Err(());
        }
        while !buf.is_empty() {
            let lba = self.pos / SECTOR_SIZE as u64;
            let off = self.pos as usize % SECTOR_SIZE;
            let copy_len = min(SECTOR_SIZE - off, buf.len());

            self.check(lba)?;
            if copy_len == SECTOR_SIZE {
                // Whole sector: nothing of the old contents survives.
                self.lba = Some(lba);
            } else {
                self.load(lba)?;
            }
            self.buf.0[off..off + copy_len].copy_from_slice(&buf[..copy_len]);
            let dev_lba = lba + self.offset;
            if !unsafe { nvme_write(self.nsid, dev_lba, self.buf.0.as_ptr() as *const c_void) } {
                println!("nvme_write({}, {}) failed", self.nsid, dev_lba);
                // The cached sector no longer matches the device.
                self.lba = None;
                return Err(());
            }
            buf = &buf[copy_len..];
            written += copy_len;
            self.pos += copy_len as u64;
        }
        Ok(written)
    }

    fn flush(&mut self) -> Result<(), Self::Error> {
        // Write-through: nothing buffered here.
        if self.writable {
            Ok(())
        } else {
            Err(())
        }
    }
}

impl fatfs::Seek for NVMEStorage {
    fn seek(&mut self, from: SeekFrom) -> Result<u64, Self::Error> {
        self.pos = match from {
            SeekFrom::Start(n) => n,
            // A panic reboots the machine; fail the I/O instead.
            SeekFrom::End(_n) => return Err(()),
            SeekFrom::Current(n) => self.pos.checked_add_signed(n).ok_or(())?,
        };
        Ok(self.pos)
    }
}
