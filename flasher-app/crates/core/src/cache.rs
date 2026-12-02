//! Per-user cache directory and verified HTTPS downloads.

use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};

use crate::{Error, Reporter, Result};

pub fn dir() -> PathBuf {
    let base = if cfg!(windows) {
        std::env::var_os("LOCALAPPDATA").map(PathBuf::from)
    } else if cfg!(target_os = "macos") {
        std::env::var_os("HOME").map(|h| PathBuf::from(h).join("Library/Caches"))
    } else {
        std::env::var_os("XDG_CACHE_HOME")
            .filter(|v| !v.is_empty())
            .map(PathBuf::from)
            .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".cache")))
    };
    base.unwrap_or_else(std::env::temp_dir).join("discfw-flasher")
}

pub fn agent() -> ureq::Agent {
    ureq::Agent::config_builder()
        .user_agent(concat!("discfw-flasher/", env!("CARGO_PKG_VERSION")))
        .timeout_connect(Some(std::time::Duration::from_secs(20)))
        .build()
        .into()
}

pub fn get_json(url: &str) -> Result<serde_json::Value> {
    let mut resp = agent()
        .get(url)
        .header("Accept", "application/vnd.github+json")
        .call()
        .map_err(|e| Error::Net(format!("{url}: {e}")))?;
    let body = resp.body_mut().read_to_string().map_err(|e| Error::Net(format!("{url}: {e}")))?;
    serde_json::from_str(&body).map_err(|e| Error::Net(format!("{url}: {e}")))
}

pub fn get_text(url: &str) -> Result<String> {
    let mut resp = agent().get(url).call().map_err(|e| Error::Net(format!("{url}: {e}")))?;
    resp.body_mut().read_to_string().map_err(|e| Error::Net(format!("{url}: {e}")))
}

pub fn file_sha256(path: &Path) -> Result<String> {
    let mut f = File::open(path)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(crate::image::hex(&h.finalize()))
}

/// Downloads `url` into the cache as `name` unless a copy with `sha256` is already there.
pub fn fetch(url: &str, name: &str, sha256: &str, rep: &Reporter) -> Result<PathBuf> {
    let dir = dir();
    fs::create_dir_all(&dir)?;
    let dest = dir.join(name);
    if dest.is_file() && file_sha256(&dest)? == sha256 {
        rep.log(format!("using cached {}", dest.display()));
        return Ok(dest);
    }
    rep.stage(format!("Downloading {name}"));
    let mut resp = agent().get(url).call().map_err(|e| Error::Net(format!("{url}: {e}")))?;
    let total = resp
        .headers()
        .get("content-length")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.parse::<u64>().ok())
        .unwrap_or(0);
    let tmp = dir.join(format!("{name}.part"));
    let mut out = File::create(&tmp)?;
    let mut body = resp.body_mut().with_config().limit(1 << 30).reader();
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 16];
    let mut done = 0u64;
    loop {
        rep.check()?;
        let n = body.read(&mut buf).map_err(|e| Error::Net(format!("{url}: {e}")))?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
        out.write_all(&buf[..n])?;
        done += n as u64;
        rep.progress(done, total.max(done));
    }
    out.sync_all()?;
    drop(out);
    let got = crate::image::hex(&h.finalize());
    if got != sha256 {
        let _ = fs::remove_file(&tmp);
        return Err(Error::Net(format!("{name}: sha256 {got}, expected {sha256}")));
    }
    fs::rename(&tmp, &dest)?;
    Ok(dest)
}
