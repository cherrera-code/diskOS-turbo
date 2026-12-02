//! FiiO's stock V2.57 rootfs, rebuilt from FiiO's own update package (never shipped with discfw).

use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use aes::Aes256;
use cbc::cipher::{BlockModeDecrypt, KeyIvInit, block_padding::Pkcs7};
use sha2::{Digest, Sha256};

use crate::image::{STOCK_LEN, STOCK_SHA256, hex};
use crate::{Error, Reporter, Result, cache};

pub const ZIP_NAME: &str = "SNOWSKY_DISC_update_20260909_v257.zip";
pub const ZIP_URL: &str = "https://fiio-firmware.fiio.net/DISC/SNOWSKY_DISC_update_20260909_v257.zip";
pub const ZIP_SHA256: &str = "2bfad000609440bcbf492468e9e5f8f3d5e0bade797323431a15b5755688bfcf";
const PASSWORD: &[u8] = b"fo123";
const IMAGE_NAME: &str = "stock-rootfs-v257.squashfs";

/// `openssl enc -d -aes-256-cbc -pbkdf2 -k fo123`
pub fn decrypt(enc: &[u8]) -> Result<Vec<u8>> {
    if enc.len() < 32 || &enc[..8] != b"Salted__" || !(enc.len() - 16).is_multiple_of(16) {
        return Err(Error::Image("FiiO update part is not an OpenSSL salted file".into()));
    }
    let mut kiv = [0u8; 48];
    pbkdf2::pbkdf2_hmac::<Sha256>(PASSWORD, &enc[8..16], 10_000, &mut kiv);
    let mut buf = enc[16..].to_vec();
    let n = cbc::Decryptor::<Aes256>::new_from_slices(&kiv[..32], &kiv[32..])
        .map_err(|_| Error::Image("bad key".into()))?
        .decrypt_padded::<Pkcs7>(&mut buf)
        .map_err(|_| Error::Image("FiiO update part does not decrypt".into()))?
        .len();
    buf.truncate(n);
    Ok(buf)
}

fn part_index(name: &str) -> Option<u32> {
    let rest = name.strip_prefix("main_os/ota_v")?;
    let file = &rest[rest.find('/')? + 1..];
    let n = file.strip_prefix("rootfs.squashfs.")?;
    if !file.ends_with(".enc") {
        return None;
    }
    n.split('.').next()?.parse().ok()
}

/// Decrypts the rootfs parts of FiiO's update zip into the cache and returns the verified image.
pub fn build_from_zip(zip_path: &Path, dir: &Path, rep: &Reporter) -> Result<PathBuf> {
    rep.stage("Decrypting FiiO's V2.57 rootfs");
    let f = File::open(zip_path).map_err(|e| Error::Image(format!("{}: {e}", zip_path.display())))?;
    let mut z = zip::ZipArchive::new(f).map_err(|e| Error::Image(format!("{}: {e}", zip_path.display())))?;
    let mut parts: Vec<(u32, usize)> = (0..z.len())
        .filter_map(|i| {
            let name = z.name_for_index(i)?.ok()?;
            part_index(&name).map(|n| (n, i))
        })
        .collect();
    parts.sort();
    if parts.is_empty() || parts.iter().enumerate().any(|(k, &(n, _))| n as usize != k) {
        return Err(Error::Image(format!("{} is not FiiO's V2.57 update", zip_path.display())));
    }
    let mut h = Sha256::new();
    let mut out = Vec::with_capacity(STOCK_LEN as usize);
    for (k, &(_, i)) in parts.iter().enumerate() {
        rep.check()?;
        let mut enc = Vec::new();
        z.by_index(i).map_err(|e| Error::Image(e.to_string()))?.read_to_end(&mut enc)?;
        let plain = decrypt(&enc)?;
        h.update(&plain);
        out.extend_from_slice(&plain);
        rep.progress(k as u64 + 1, parts.len() as u64);
    }
    let sha = hex(&h.finalize());
    if out.len() as u64 != STOCK_LEN || sha != STOCK_SHA256 {
        return Err(Error::Image(format!("decrypted rootfs is {} bytes, sha256 {sha}; expected FiiO's V2.57", out.len())));
    }
    fs::create_dir_all(dir)?;
    let dest = dir.join(IMAGE_NAME);
    let tmp = dir.join(format!("{IMAGE_NAME}.part"));
    File::create(&tmp)?.write_all(&out)?;
    fs::rename(&tmp, &dest)?;
    Ok(dest)
}

/// The stock image from the cache, from a given zip, or downloaded from FiiO.
pub fn image(zip: Option<&Path>, rep: &Reporter) -> Result<PathBuf> {
    let cached = cache::dir().join(IMAGE_NAME);
    if zip.is_none() && cached.is_file() && cache::file_sha256(&cached)? == STOCK_SHA256 {
        rep.log(format!("using cached {}", cached.display()));
        return Ok(cached);
    }
    let zip_path = match zip {
        Some(p) => p.to_path_buf(),
        None => cache::fetch(ZIP_URL, ZIP_NAME, ZIP_SHA256, rep)?,
    };
    build_from_zip(&zip_path, &cache::dir(), rep)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_part_names() {
        assert_eq!(part_index("main_os/ota_v257/rootfs.squashfs.0039.d5227910.enc"), Some(39));
        assert_eq!(part_index("recovery/ota_v18/rootfs.squashfs.0000.73b0.enc"), None);
        assert_eq!(part_index("main_os/ota_v257/xImage.0001.abcd.enc"), None);
    }
}
