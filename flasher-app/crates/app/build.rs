fn main() {
    println!("cargo:rerun-if-env-changed=GITHUB_SHA");
    println!("cargo:rerun-if-changed=../../../.git/logs/HEAD");
    let from_env = std::env::var("GITHUB_SHA").ok().filter(|s| s.len() >= 7).map(|s| s[..7].to_string());
    let commit = from_env.or_else(|| {
        let out = std::process::Command::new("git").args(["rev-parse", "--short=7", "HEAD"]).output().ok()?;
        out.status.success().then(|| String::from_utf8_lossy(&out.stdout).trim().to_string())
    });
    println!("cargo:rustc-env=DISCFW_FLASHER_COMMIT={}", commit.unwrap_or_else(|| "dev".into()));
}
