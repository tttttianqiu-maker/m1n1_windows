// SPDX-License-Identifier: MIT

//! Writes the J613 standalone log, m1n1/j613-standalone.log, to a FAT
//! filesystem (hv_j613_log.c, docs/J613-STANDALONE.md).
//!
//! Generic over the storage so the host test (tests/rust_esp_log) runs the
//! exact code on a FAT image in memory. Rules:
//! - the only file ever written is LOG_DIR/LOG_NAME; the directory must
//!   already exist (it holds j613-standalone.conf) and is never created;
//! - at most LOG_MAX bytes; the file is overwritten from offset 0 and then
//!   truncated, so it keeps its clusters when it shrinks or stays the same;
//! - a write that needs new clusters goes ahead only if the free clusters
//!   cover them plus a reserve (RESERVE_BYTES), so the log never fills the ESP;
//! - a volume marked dirty or with I/O errors (not cleanly unmounted by
//!   macOS) is left alone.

use fatfs::{FileSystem, OemCpConverter, ReadWriteSeek, Seek, SeekFrom, TimeProvider, Write};

pub const LOG_DIR: &str = "m1n1";
pub const LOG_NAME: &str = "j613-standalone.log";
/// Must match HV_J613_LOG_FILE_MAX in hv_j613_logring.h.
pub const LOG_MAX: usize = 256 * 1024;
/// Free space the log must leave on the ESP.
pub const RESERVE_BYTES: u64 = 1024 * 1024;

#[derive(Debug, PartialEq, Eq, Clone, Copy)]
pub enum LogError {
    TooBig,
    NotFound,
    Dirty,
    NoSpace,
    Io,
}

fn clusters_for(bytes: u64, cluster: u64) -> u64 {
    bytes.div_ceil(cluster)
}

/// The space rule alone: `old_size` is the existing file's size (None when
/// it has to be created).
pub fn check_space(
    old_size: Option<u64>,
    new_size: u64,
    cluster_size: u32,
    free_clusters: u32,
) -> Result<(), LogError> {
    let cluster = u64::from(cluster_size);
    if cluster == 0 {
        return Err(LogError::Io);
    }
    let have = old_size.map_or(0, |size| clusters_for(size, cluster));
    // Creating the entry may need one more directory cluster.
    let need = clusters_for(new_size, cluster).saturating_sub(have) + u64::from(old_size.is_none());
    let reserve = core::cmp::max(clusters_for(RESERVE_BYTES, cluster), 1);
    if need == 0 || u64::from(free_clusters) >= need + reserve {
        Ok(())
    } else {
        Err(LogError::NoSpace)
    }
}

/// Writes `data` as LOG_DIR/LOG_NAME and unmounts `fs`.
pub fn write_log<IO: ReadWriteSeek, TP: TimeProvider, OCC: OemCpConverter>(
    fs: FileSystem<IO, TP, OCC>,
    data: &[u8],
) -> Result<(), LogError> {
    if data.len() > LOG_MAX {
        return Err(LogError::TooBig);
    }
    let status = fs.read_status_flags().map_err(|_| LogError::Io)?;
    if status.dirty() || status.io_error() {
        return Err(LogError::Dirty);
    }
    {
        let dir = fs
            .root_dir()
            .open_dir(LOG_DIR)
            .map_err(|_| LogError::NotFound)?;
        // open_file() matches long and short names without regard to case and
        // refuses a directory of that name.
        let (mut file, old_size) = match dir.open_file(LOG_NAME) {
            Ok(mut file) => {
                let size = file.seek(SeekFrom::End(0)).map_err(|_| LogError::Io)?;
                file.seek(SeekFrom::Start(0)).map_err(|_| LogError::Io)?;
                (Some(file), Some(size))
            }
            Err(fatfs::Error::NotFound) => (None, None),
            Err(_) => return Err(LogError::Io),
        };
        let stats = fs.stats().map_err(|_| LogError::Io)?;
        check_space(
            old_size,
            data.len() as u64,
            stats.cluster_size(),
            stats.free_clusters(),
        )?;

        let mut file = match file.take() {
            Some(file) => file,
            None => dir.create_file(LOG_NAME).map_err(|_| LogError::Io)?,
        };
        file.write_all(data).map_err(|_| LogError::Io)?;
        file.truncate().map_err(|_| LogError::Io)?;
        file.flush().map_err(|_| LogError::Io)?;
    }
    fs.unmount().map_err(|_| LogError::Io)
}
