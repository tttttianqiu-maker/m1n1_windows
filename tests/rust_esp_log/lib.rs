// SPDX-License-Identifier: MIT
//! Host test of rust/src/esp_log.rs on FAT images in memory (the "fake FS
//! layer": the same fatfs crate m1n1 links, over a Vec instead of NVMe).

#[allow(dead_code)]
#[path = "../../rust/src/esp_log.rs"]
mod esp_log;

#[cfg(test)]
mod tests {
    use super::esp_log::*;
    use fatfs::{FatType, FileSystem, FormatVolumeOptions, FsOptions, StdIoWrapper};
    use std::io::{Cursor, Read, Seek, SeekFrom, Write};

    type Img = Cursor<Vec<u8>>;

    fn image(bytes: usize, sector: u16, cluster: u32, fat: FatType) -> Img {
        let mut img = Cursor::new(vec![0u8; bytes]);
        {
            let mut io = StdIoWrapper::new(&mut img);
            fatfs::format_volume(
                &mut io,
                FormatVolumeOptions::new()
                    .bytes_per_sector(sector)
                    .bytes_per_cluster(cluster)
                    .fat_type(fat),
            )
            .unwrap();
        }
        img.seek(SeekFrom::Start(0)).unwrap();
        img
    }

    /// The stub ESP as m1n1 finds it: m1n1/ with the switches file.
    fn esp() -> Img {
        let mut img = image(48 << 20, 512, 512, FatType::Fat32);
        {
            let fs = open(&mut img);
            {
                let dir = fs.root_dir().create_dir("m1n1").unwrap();
                let mut f = dir.create_file("j613-standalone.conf").unwrap();
                f.write_all(b"standalone=on\nlog=esp\n").unwrap();
                f.flush().unwrap();
            }
            fs.unmount().unwrap();
        }
        img
    }

    fn open(img: &mut Img) -> FileSystem<StdIoWrapper<&mut Img>> {
        img.seek(SeekFrom::Start(0)).unwrap();
        FileSystem::new(img, FsOptions::new()).unwrap()
    }

    fn write(img: &mut Img, data: &[u8]) -> Result<(), LogError> {
        img.seek(SeekFrom::Start(0)).unwrap();
        let fs = FileSystem::new(&mut *img, FsOptions::new().update_accessed_date(false)).unwrap();
        write_log(fs, data)
    }

    fn read(img: &mut Img, path: &str) -> Option<Vec<u8>> {
        img.seek(SeekFrom::Start(0)).unwrap();
        let fs = FileSystem::new(&mut *img, FsOptions::new()).unwrap();
        let mut f = fs.root_dir().open_file(path).ok()?;
        let mut v = Vec::new();
        f.read_to_end(&mut v).unwrap();
        Some(v)
    }

    /// Every entry of the volume (path, size) and the free clusters.
    fn tree(img: &mut Img) -> (Vec<(String, u64)>, u32, bool) {
        img.seek(SeekFrom::Start(0)).unwrap();
        let fs = FileSystem::new(&mut *img, FsOptions::new()).unwrap();
        let mut out = Vec::new();
        fn walk<IO: fatfs::ReadWriteSeek, TP: fatfs::TimeProvider, OCC: fatfs::OemCpConverter>(
            dir: fatfs::Dir<IO, TP, OCC>,
            prefix: &str,
            out: &mut Vec<(String, u64)>,
        ) {
            for e in dir.iter() {
                let e = e.unwrap();
                let name = e.file_name();
                if name == "." || name == ".." {
                    continue;
                }
                let path = format!("{prefix}/{name}");
                if e.is_dir() {
                    out.push((path.clone(), 0));
                    walk(e.to_dir(), &path, out);
                } else {
                    out.push((path, e.len()));
                }
            }
        }
        walk(fs.root_dir(), "", &mut out);
        out.sort();
        let free = fs.stats().unwrap().free_clusters();
        let dirty = fs.read_status_flags().unwrap().dirty();
        (out, free, dirty)
    }

    fn text(n: usize, seed: u8) -> Vec<u8> {
        (0..n).map(|i| b'a' + ((i as u8).wrapping_add(seed)) % 26).collect()
    }

    #[test]
    fn creates_then_overwrites_only_the_log() {
        let mut img = esp();
        let (before, free0, _) = tree(&mut img);
        assert_eq!(before, vec![("/m1n1".into(), 0), ("/m1n1/j613-standalone.conf".into(), 22)]);

        let first = text(10_000, 1);
        write(&mut img, &first).unwrap();
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), first);
        let (after, free1, dirty) = tree(&mut img);
        assert!(!dirty, "unmount must clear the dirty flag");
        assert_eq!(
            after,
            vec![
                ("/m1n1".into(), 0),
                ("/m1n1/j613-standalone.conf".into(), 22),
                ("/m1n1/j613-standalone.log".into(), 10_000),
            ]
        );
        assert_eq!(free0 - free1, 10_000u32.div_ceil(512));
        assert_eq!(read(&mut img, "m1n1/j613-standalone.conf").unwrap(), b"standalone=on\nlog=esp\n");

        // Shorter: truncated, clusters handed back, no stale tail.
        let second = text(700, 2);
        write(&mut img, &second).unwrap();
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), second);
        let (_, free2, _) = tree(&mut img);
        assert_eq!(free0 - free2, 2);

        // The bound itself is fine; one byte more is refused and changes nothing.
        let full = text(LOG_MAX, 3);
        write(&mut img, &full).unwrap();
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), full);
        assert_eq!(write(&mut img, &text(LOG_MAX + 1, 4)), Err(LogError::TooBig));
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), full);

        // Empty log: an empty file, no clusters.
        write(&mut img, b"").unwrap();
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), b"");
        assert_eq!(tree(&mut img).1, free0);
        assert_eq!(tree(&mut img).0.len(), 3);
    }

    #[test]
    fn reuses_an_existing_entry_whatever_its_case() {
        let mut img = esp();
        {
            let fs = open(&mut img);
            let mut f = fs.root_dir().create_file("M1N1/J613-STANDALONE.LOG").unwrap();
            f.write_all(&text(5000, 9)).unwrap();
            drop(f);
            fs.unmount().unwrap();
        }
        write(&mut img, b"new\n").unwrap();
        let (entries, _, _) = tree(&mut img);
        assert_eq!(entries.len(), 3, "no second entry: {entries:?}");
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), b"new\n");
    }

    #[test]
    fn never_creates_the_directory() {
        let mut img = image(48 << 20, 512, 512, FatType::Fat32);
        let before = img.get_ref().clone();
        assert_eq!(write(&mut img, b"x"), Err(LogError::NotFound));
        assert!(img.get_ref() == &before, "a refused write must not touch the volume");
        assert!(tree(&mut img).0.is_empty());
    }

    #[test]
    fn refuses_a_directory_named_like_the_log() {
        let mut img = esp();
        {
            let fs = open(&mut img);
            fs.root_dir().create_dir("m1n1/j613-standalone.log").unwrap();
            fs.unmount().unwrap();
        }
        assert_eq!(write(&mut img, b"x"), Err(LogError::Io));
    }

    #[test]
    fn leaves_a_dirty_volume_alone() {
        let mut img = esp();
        // FAT32 BPB status flags (fatfs set_dirty_flag(): offset 0x41, bit 0).
        img.get_mut()[0x41] |= 1;
        let before = img.get_ref().clone();
        assert_eq!(write(&mut img, b"x"), Err(LogError::Dirty));
        assert!(img.get_ref() == &before);
    }

    #[test]
    fn never_fills_the_volume() {
        // Small FAT16 with 4 KiB sectors (the SSD's LBA size).
        let mut img = image(40 << 20, 4096, 4096, FatType::Fat16);
        {
            let fs = open(&mut img);
            fs.root_dir().create_dir("m1n1").unwrap();
            fs.unmount().unwrap();
        }
        let (_, free, _) = tree(&mut img);
        let reserve = (RESERVE_BYTES / 4096) as u32;
        // Leave room for the reserve plus 10 clusters.
        let filler = (u64::from(free - reserve - 10)) * 4096;
        {
            let fs = open(&mut img);
            let mut f = fs.root_dir().create_file("filler.bin").unwrap();
            f.write_all(&vec![0u8; filler as usize]).unwrap();
            drop(f);
            fs.unmount().unwrap();
        }
        // 9 clusters + 1 for a new entry fit; 10 + 1 do not.
        assert_eq!(write(&mut img, &text(10 * 4096, 0)), Err(LogError::NoSpace));
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log"), None);
        write(&mut img, &text(9 * 4096, 0)).unwrap();
        let (_, free_now, _) = tree(&mut img);
        assert!(free_now >= reserve, "free {free_now} < reserve {reserve}");
        // Growing past the room is refused and keeps the old file; the same
        // size needs no new cluster and is always allowed.
        assert_eq!(write(&mut img, &text(LOG_MAX, 1)), Err(LogError::NoSpace));
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), text(9 * 4096, 0));
        write(&mut img, &text(9 * 4096, 5)).unwrap();
        assert_eq!(read(&mut img, "m1n1/j613-standalone.log").unwrap(), text(9 * 4096, 5));
    }

    #[test]
    fn space_rule() {
        let r = (RESERVE_BYTES / 4096) as u32;
        assert_eq!(check_space(None, 4096, 4096, r + 2), Ok(()));
        assert_eq!(check_space(None, 4096, 4096, r + 1), Err(LogError::NoSpace));
        assert_eq!(check_space(Some(4096), 8192, 4096, r + 1), Ok(()));
        assert_eq!(check_space(Some(4096), 8192, 4096, r), Err(LogError::NoSpace));
        // Not growing: allowed even on a full volume.
        assert_eq!(check_space(Some(8192), 8000, 4096, 0), Ok(()));
        assert_eq!(check_space(Some(0), 0, 4096, 0), Ok(()));
        assert_eq!(check_space(Some(1), 1, 0, 100), Err(LogError::Io));
        // Huge clusters: the reserve is at least one cluster.
        assert_eq!(check_space(None, 1, 4 << 20, 2), Err(LogError::NoSpace));
        assert_eq!(check_space(None, 1, 4 << 20, 3), Ok(()));
    }
}
