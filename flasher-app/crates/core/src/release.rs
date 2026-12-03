//! The newest discfw release on GitHub (the nightly prerelease included): a `*.squashfs` asset listed in the release's
//! `sha256sums.txt`.

use std::fs;
use std::path::PathBuf;

use serde_json::Value;

use crate::{Error, Reporter, Result, cache};

pub const REPO: &str = "olegantonyan/discfw";

#[derive(Debug, Clone)]
pub struct Release {
    pub tag: String,
    pub published: String,
    pub asset: String,
    pub url: String,
    pub size: u64,
    pub sha256: String,
}

fn assets(release: &Value) -> Vec<Value> {
    release["assets"].as_array().cloned().unwrap_or_default()
}

fn url_of(assets: &[Value], name: &str) -> Option<String> {
    assets.iter().find(|a| a["name"].as_str() == Some(name)).and_then(|a| a["browser_download_url"].as_str()).map(str::to_string)
}

/// The image of one release: its first `.squashfs` asset that `sums` (the release's sha256sums.txt) lists.
pub fn pick(release: &Value, sums: &str) -> Option<Release> {
    assets(release).iter().find_map(|a| {
        let name = a["name"].as_str()?;
        if !name.ends_with(".squashfs") {
            return None;
        }
        let sha = sums.lines().find_map(|l| {
            let mut it = l.split_whitespace();
            let (h, n) = (it.next()?, it.next()?);
            (n.trim_start_matches('*') == name && h.len() == 64).then(|| h.to_ascii_lowercase())
        })?;
        Some(Release {
            tag: release["tag_name"].as_str().unwrap_or("").to_string(),
            published: release["published_at"].as_str().unwrap_or("").get(..10).unwrap_or("").to_string(),
            asset: name.to_string(),
            url: a["browser_download_url"].as_str().unwrap_or("").to_string(),
            size: a["size"].as_u64().unwrap_or(0),
            sha256: sha,
        })
    })
}

pub fn latest() -> Result<Release> {
    let v = cache::get_json(&format!("https://api.github.com/repos/{REPO}/releases?per_page=30"))?;
    for r in v.as_array().map(Vec::as_slice).unwrap_or_default() {
        let a = assets(r);
        if !a.iter().any(|x| x["name"].as_str().is_some_and(|n| n.ends_with(".squashfs"))) {
            continue;
        }
        let Some(sums_url) = url_of(&a, "sha256sums.txt") else { continue };
        if let Some(rel) = pick(r, &cache::get_text(&sums_url)?) {
            return Ok(rel);
        }
    }
    Err(Error::Net(format!("{REPO} has no release with a discfw image yet; choose an image file")))
}

/// Downloads the image into the cache and removes older discfw images there.
pub fn download(r: &Release, rep: &Reporter) -> Result<PathBuf> {
    let path = cache::fetch(&r.url, &r.asset, &r.sha256, rep)?;
    for e in fs::read_dir(cache::dir())?.flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        if name != r.asset && name.starts_with("discfw-") && name.ends_with(".squashfs") {
            let _ = fs::remove_file(e.path());
        }
    }
    Ok(path)
}

#[cfg(test)]
mod tests {
    use super::*;

    const SHA: &str = "4f1c0d9e2b7a6c5d4e3f2a1b0c9d8e7f6a5b4c3d2e1f0a9b8c7d6e5f4a3b2c1d";

    fn nightly() -> Value {
        serde_json::json!({
            "tag_name": "nightly",
            "prerelease": true,
            "published_at": "2026-12-03T18:00:00Z",
            "assets": [
                {"name": "discfw-flasher-linux-x86_64.tar.gz", "browser_download_url": "https://x/f.tar.gz", "size": 1},
                {"name": "discfw-20261202-0000000.squashfs", "browser_download_url": "https://x/old.squashfs", "size": 2},
                {"name": "discfw-20261203-abc1234.squashfs", "browser_download_url": "https://x/new.squashfs", "size": 23000000},
                {"name": "sha256sums.txt", "browser_download_url": "https://x/sha256sums.txt", "size": 3}
            ]
        })
    }

    #[test]
    fn picks_the_listed_image() {
        let sums = format!("{}  discfw-flasher-linux-x86_64.tar.gz\n{}  discfw-20261203-abc1234.squashfs\n", "0".repeat(64), SHA.to_uppercase());
        let r = pick(&nightly(), &sums).unwrap();
        assert_eq!(r.tag, "nightly");
        assert_eq!(r.published, "2026-12-03");
        assert_eq!(r.asset, "discfw-20261203-abc1234.squashfs");
        assert_eq!(r.url, "https://x/new.squashfs");
        assert_eq!(r.size, 23000000);
        assert_eq!(r.sha256, SHA);
    }

    #[test]
    fn binary_mode_sums_line() {
        let r = pick(&nightly(), &format!("{SHA} *discfw-20261203-abc1234.squashfs\n")).unwrap();
        assert_eq!(r.asset, "discfw-20261203-abc1234.squashfs");
    }

    #[test]
    fn no_image_without_a_listed_hash() {
        assert!(pick(&nightly(), &format!("{SHA}  discfw-flasher-linux-x86_64.tar.gz\n")).is_none());
        assert!(pick(&nightly(), &format!("{}  discfw-20261203-abc1234.squashfs\n", &SHA[..63])).is_none());
    }
}
