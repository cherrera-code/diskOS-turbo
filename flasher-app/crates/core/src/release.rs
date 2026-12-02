//! The latest discfw release on GitHub: a `*.squashfs` asset listed in the release's `sha256sums.txt`.

use std::path::PathBuf;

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

pub fn latest() -> Result<Release> {
    let api = format!("https://api.github.com/repos/{REPO}/releases/latest");
    let v = cache::get_json(&api).map_err(|e| match e {
        Error::Net(m) if m.contains("404") => Error::Net(format!("{REPO} has no published release yet; choose an image file")),
        e => e,
    })?;
    let tag = v["tag_name"].as_str().unwrap_or("").to_string();
    let published = v["published_at"].as_str().unwrap_or("").get(..10).unwrap_or("").to_string();
    let assets = v["assets"].as_array().cloned().unwrap_or_default();
    let url_of = |name: &str| {
        assets
            .iter()
            .find(|a| a["name"].as_str() == Some(name))
            .and_then(|a| a["browser_download_url"].as_str())
            .map(str::to_string)
    };
    let sums_url = url_of("sha256sums.txt").ok_or_else(|| Error::Net(format!("release {tag} has no sha256sums.txt")))?;
    let sums = cache::get_text(&sums_url)?;
    for a in &assets {
        let name = a["name"].as_str().unwrap_or("");
        if !name.ends_with(".squashfs") {
            continue;
        }
        let Some(sha) = sums.lines().find_map(|l| {
            let mut it = l.split_whitespace();
            let (h, n) = (it.next()?, it.next()?);
            (n.trim_start_matches('*') == name && h.len() == 64).then(|| h.to_ascii_lowercase())
        }) else {
            continue;
        };
        return Ok(Release {
            tag: tag.clone(),
            published: published.clone(),
            asset: name.to_string(),
            url: a["browser_download_url"].as_str().unwrap_or("").to_string(),
            size: a["size"].as_u64().unwrap_or(0),
            sha256: sha,
        });
    }
    Err(Error::Net(format!("release {tag} has no .squashfs image listed in sha256sums.txt")))
}

pub fn download(r: &Release, rep: &Reporter) -> Result<PathBuf> {
    let name = format!("{}-{}", r.tag, r.asset);
    cache::fetch(&r.url, &name, &r.sha256, rep)
}
