//! Read-only squashfs 4.0 reader for path lookups and small files (LZO or uncompressed blocks).

use std::collections::HashMap;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;
use std::sync::Mutex;

use crate::lzo;

pub const MAGIC: u32 = 0x7371_7368;
const META_SIZE: usize = 8192;
const COMP_LZO: u16 = 3;
const NO_FRAGMENT: u32 = 0xffff_ffff;

#[derive(Debug)]
pub enum Error {
    Io(std::io::Error),
    NotSquashfs,
    Unsupported(String),
    Corrupt(&'static str),
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Error::Io(e) => write!(f, "{e}"),
            Error::NotSquashfs => f.write_str("not a squashfs image"),
            Error::Unsupported(s) => write!(f, "unsupported squashfs: {s}"),
            Error::Corrupt(s) => write!(f, "corrupt squashfs: {s}"),
        }
    }
}

impl std::error::Error for Error {}

impl From<std::io::Error> for Error {
    fn from(e: std::io::Error) -> Self {
        Error::Io(e)
    }
}

impl From<lzo::LzoError> for Error {
    fn from(_: lzo::LzoError) -> Self {
        Error::Corrupt("LZO data")
    }
}

type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, Clone, Copy)]
pub struct Superblock {
    pub inode_count: u32,
    pub mkfs_time: u32,
    pub block_size: u32,
    pub fragment_count: u32,
    pub compression: u16,
    pub flags: u16,
    pub root_inode: u64,
    pub bytes_used: u64,
    pub inode_table: u64,
    pub directory_table: u64,
    pub fragment_table: u64,
}

impl Superblock {
    pub fn parse(b: &[u8]) -> Result<Self> {
        if b.len() < 96 || le32(b, 0) != MAGIC {
            return Err(Error::NotSquashfs);
        }
        if le16(b, 28) != 4 {
            return Err(Error::Unsupported(format!("version {}.{}", le16(b, 28), le16(b, 30))));
        }
        let sb = Superblock {
            inode_count: le32(b, 4),
            mkfs_time: le32(b, 8),
            block_size: le32(b, 12),
            fragment_count: le32(b, 16),
            compression: le16(b, 20),
            flags: le16(b, 24),
            root_inode: le64(b, 32),
            bytes_used: le64(b, 40),
            inode_table: le64(b, 64),
            directory_table: le64(b, 72),
            fragment_table: le64(b, 80),
        };
        if sb.bytes_used < 96 || sb.inode_table >= sb.bytes_used || sb.directory_table >= sb.bytes_used {
            return Err(Error::Corrupt("superblock"));
        }
        Ok(sb)
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Kind {
    Dir,
    File,
    Symlink(String),
    Other,
}

#[derive(Debug, Clone)]
struct Inode {
    kind: Kind,
    dir: Option<(u32, u16, u32)>,
    file: Option<FileInode>,
}

#[derive(Debug, Clone)]
struct FileInode {
    blocks_start: u64,
    size: u64,
    fragment: u32,
    fragment_offset: u32,
    block_sizes: Vec<u32>,
}

pub struct Squashfs {
    file: Mutex<File>,
    pub sb: Superblock,
    meta: Mutex<HashMap<u64, (Vec<u8>, u64)>>,
}

impl Squashfs {
    pub fn open(path: &Path) -> Result<Self> {
        let mut file = File::open(path)?;
        let mut b = [0u8; 96];
        file.read_exact(&mut b).map_err(|_| Error::NotSquashfs)?;
        let sb = Superblock::parse(&b)?;
        if sb.compression != COMP_LZO {
            return Err(Error::Unsupported(format!("compression {} (discfw uses LZO)", sb.compression)));
        }
        if file.metadata()?.len() < sb.bytes_used {
            return Err(Error::Corrupt("file shorter than bytes_used"));
        }
        Ok(Squashfs { file: Mutex::new(file), sb, meta: Mutex::new(HashMap::new()) })
    }

    fn read_at(&self, pos: u64, len: usize) -> Result<Vec<u8>> {
        if pos.checked_add(len as u64).is_none_or(|end| end > self.sb.bytes_used) {
            return Err(Error::Corrupt("read past bytes_used"));
        }
        let mut f = self.file.lock().unwrap();
        f.seek(SeekFrom::Start(pos))?;
        let mut v = vec![0u8; len];
        f.read_exact(&mut v)?;
        Ok(v)
    }

    fn meta_block(&self, pos: u64) -> Result<(Vec<u8>, u64)> {
        if let Some(b) = self.meta.lock().unwrap().get(&pos) {
            return Ok(b.clone());
        }
        let h = self.read_at(pos, 2)?;
        let h = u16::from_le_bytes([h[0], h[1]]);
        let size = (h & 0x7fff) as usize;
        if size == 0 || size > META_SIZE {
            return Err(Error::Corrupt("metadata header"));
        }
        let raw = self.read_at(pos + 2, size)?;
        let data = if h & 0x8000 != 0 { raw } else { lzo::decompress(&raw, META_SIZE)? };
        let entry = (data, pos + 2 + size as u64);
        self.meta.lock().unwrap().insert(pos, entry.clone());
        Ok(entry)
    }

    fn meta_read(&self, mut block: u64, mut offset: usize, len: usize) -> Result<Vec<u8>> {
        let mut out = Vec::with_capacity(len);
        while out.len() < len {
            let (data, next) = self.meta_block(block)?;
            if offset > data.len() {
                return Err(Error::Corrupt("metadata offset"));
            }
            let take = (len - out.len()).min(data.len() - offset);
            out.extend_from_slice(&data[offset..offset + take]);
            if out.len() < len {
                if next >= self.sb.bytes_used {
                    return Err(Error::Corrupt("metadata runs past the image"));
                }
                block = next;
                offset = 0;
            }
        }
        Ok(out)
    }

    fn inode(&self, iref: u64) -> Result<Inode> {
        let block = self.sb.inode_table + (iref >> 16);
        let off = (iref & 0xffff) as usize;
        let h = self.meta_read(block, off, 16)?;
        let ty = le16(&h, 0);
        let body = |len: usize| self.meta_read(block, off, 16 + len);
        match ty {
            1 => {
                let b = body(16)?;
                Ok(Inode { kind: Kind::Dir, dir: Some((le32(&b, 16), le16(&b, 26), le16(&b, 24) as u32)), file: None })
            }
            8 => {
                let b = body(24)?;
                Ok(Inode { kind: Kind::Dir, dir: Some((le32(&b, 24), le16(&b, 34), le32(&b, 20))), file: None })
            }
            2 | 9 => {
                let (fixed, start, size, frag, frag_off) = if ty == 2 {
                    let b = body(16)?;
                    (32, le32(&b, 16) as u64, le32(&b, 28) as u64, le32(&b, 20), le32(&b, 24))
                } else {
                    let b = body(40)?;
                    (56, le64(&b, 16), le64(&b, 24), le32(&b, 44), le32(&b, 48))
                };
                let bs = self.sb.block_size as u64;
                let nblocks = if frag == NO_FRAGMENT { size.div_ceil(bs) } else { size / bs };
                if nblocks > 1 << 20 {
                    return Err(Error::Corrupt("file inode"));
                }
                let b = self.meta_read(block, off, fixed + nblocks as usize * 4)?;
                let block_sizes = (0..nblocks as usize).map(|i| le32(&b, fixed + i * 4)).collect();
                Ok(Inode {
                    kind: Kind::File,
                    dir: None,
                    file: Some(FileInode { blocks_start: start, size, fragment: frag, fragment_offset: frag_off, block_sizes }),
                })
            }
            3 | 10 => {
                let b = body(8)?;
                let n = le32(&b, 20) as usize;
                if n > 4096 {
                    return Err(Error::Corrupt("symlink"));
                }
                let t = self.meta_read(block, off, 24 + n)?;
                Ok(Inode { kind: Kind::Symlink(String::from_utf8_lossy(&t[24..]).into_owned()), dir: None, file: None })
            }
            4..=7 | 11..=14 => Ok(Inode { kind: Kind::Other, dir: None, file: None }),
            _ => Err(Error::Corrupt("inode type")),
        }
    }

    fn dir_entries(&self, dir: (u32, u16, u32)) -> Result<Vec<(String, u64)>> {
        let (start, offset, size) = dir;
        if size < 3 {
            return Ok(Vec::new());
        }
        let data = self.meta_read(self.sb.directory_table + start as u64, offset as usize, size as usize - 3)?;
        let mut out = Vec::new();
        let mut p = 0;
        while p + 12 <= data.len() {
            let count = le32(&data, p) as usize + 1;
            let iblock = le32(&data, p + 4) as u64;
            p += 12;
            for _ in 0..count {
                if p + 8 > data.len() {
                    return Err(Error::Corrupt("directory entry"));
                }
                let ioff = le16(&data, p) as u64;
                let nlen = le16(&data, p + 6) as usize + 1;
                let name = data.get(p + 8..p + 8 + nlen).ok_or(Error::Corrupt("directory name"))?;
                out.push((String::from_utf8_lossy(name).into_owned(), (iblock << 16) | ioff));
                p += 8 + nlen;
            }
        }
        Ok(out)
    }

    fn lookup_inode(&self, path: &str, depth: u32) -> Result<Option<Inode>> {
        if depth > 16 {
            return Err(Error::Corrupt("symlink loop"));
        }
        let mut cur = self.inode(self.sb.root_inode)?;
        let mut parents: Vec<Inode> = Vec::new();
        let parts: Vec<&str> = path.split('/').filter(|s| !s.is_empty() && *s != ".").collect();
        for (i, part) in parts.iter().enumerate() {
            if *part == ".." {
                if let Some(p) = parents.pop() {
                    cur = p;
                }
                continue;
            }
            let Some(dir) = cur.dir else { return Ok(None) };
            let Some((_, iref)) = self.dir_entries(dir)?.into_iter().find(|(n, _)| n == part) else {
                return Ok(None);
            };
            let next = self.inode(iref)?;
            if let Kind::Symlink(target) = &next.kind {
                let base = if target.starts_with('/') {
                    String::new()
                } else {
                    format!("/{}", parts[..i].join("/"))
                };
                let rest = parts[i + 1..].join("/");
                return self.lookup_inode(&format!("{base}/{target}/{rest}"), depth + 1);
            }
            parents.push(std::mem::replace(&mut cur, next));
        }
        Ok(Some(cur))
    }

    /// Kind of `path` without following a final symlink's target type (symlinks resolve).
    pub fn kind(&self, path: &str) -> Result<Option<Kind>> {
        Ok(self.lookup_inode(path, 0)?.map(|i| i.kind))
    }

    fn data_block(&self, pos: u64, word: u32, out_len: usize) -> Result<Vec<u8>> {
        let size = (word & 0x00ff_ffff) as usize;
        if size == 0 {
            return Ok(vec![0; out_len]);
        }
        let raw = self.read_at(pos, size)?;
        if word & 0x0100_0000 != 0 {
            Ok(raw)
        } else {
            Ok(lzo::decompress(&raw, self.sb.block_size as usize)?)
        }
    }

    /// Reads a regular file (symlinks resolve), up to `max` bytes.
    pub fn read_file(&self, path: &str, max: u64) -> Result<Option<Vec<u8>>> {
        let Some(inode) = self.lookup_inode(path, 0)? else { return Ok(None) };
        let Some(f) = inode.file else { return Ok(None) };
        if f.size > max {
            return Err(Error::Unsupported(format!("{path} is larger than {max} bytes")));
        }
        let bs = self.sb.block_size as usize;
        let mut out = Vec::with_capacity(f.size as usize);
        let mut pos = f.blocks_start;
        for &w in &f.block_sizes {
            let want = bs.min(f.size as usize - out.len());
            let mut b = self.data_block(pos, w, want)?;
            b.truncate(want);
            out.extend_from_slice(&b);
            pos += (w & 0x00ff_ffff) as u64;
        }
        if f.fragment != NO_FRAGMENT {
            let idx = f.fragment as u64;
            let ptr_pos = self.sb.fragment_table + (idx / 512) * 8;
            let p = self.read_at(ptr_pos, 8)?;
            let block = le64(&p, 0);
            let e = self.meta_read(block, (idx % 512) as usize * 16, 16)?;
            let frag = self.data_block(le64(&e, 0), le32(&e, 8), bs)?;
            let start = f.fragment_offset as usize;
            let need = f.size as usize - out.len();
            out.extend_from_slice(frag.get(start..start + need).ok_or(Error::Corrupt("fragment"))?);
        }
        if out.len() as u64 != f.size {
            return Err(Error::Corrupt("file size"));
        }
        Ok(Some(out))
    }
}

pub fn le16(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes([b[o], b[o + 1]])
}

pub fn le32(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes(b[o..o + 4].try_into().unwrap())
}

pub fn le64(b: &[u8], o: usize) -> u64 {
    u64::from_le_bytes(b[o..o + 8].try_into().unwrap())
}
