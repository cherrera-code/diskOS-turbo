//! Linux: the udev rule that gives the desktop user access to the Disc (mask ROM and discfw's serial console).

use std::path::{Path, PathBuf};
use std::process::Command;

use crate::{Error, Result};

pub const RULE: &str = include_str!("../../../../udev/70-discfw.rules");
pub const RULE_PATH: &str = "/etc/udev/rules.d/70-discfw.rules";
const RULE_DIRS: &[&str] = &["/etc/udev/rules.d", "/run/udev/rules.d", "/usr/lib/udev/rules.d", "/lib/udev/rules.d"];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    NotLinux,
    Root,
    Installed,
    /// Only diskOS's rule: mask ROM works, the serial console may not.
    MaskRomOnly,
    Missing,
}

fn rule_files() -> Vec<(PathBuf, String)> {
    let mut out = Vec::new();
    for d in RULE_DIRS {
        let Ok(rd) = std::fs::read_dir(d) else { continue };
        for e in rd.flatten() {
            if let Ok(text) = std::fs::read_to_string(e.path()) {
                out.push((e.path(), text.to_ascii_lowercase()));
            }
        }
    }
    out
}

pub fn state() -> State {
    if !cfg!(target_os = "linux") {
        return State::NotLinux;
    }
    if is_root() {
        return State::Root;
    }
    let files = rule_files();
    let maskrom = files.iter().any(|(_, t)| t.contains("a108") && t.contains("eaef"));
    let serial = files.iter().any(|(_, t)| t.contains("0525") && t.contains("discfw"));
    match (maskrom, serial) {
        (true, true) => State::Installed,
        (true, false) => State::MaskRomOnly,
        _ => State::Missing,
    }
}

pub fn is_root() -> bool {
    #[cfg(unix)]
    {
        std::fs::metadata("/proc/self").map(|m| std::os::unix::fs::MetadataExt::uid(&m) == 0).unwrap_or(false)
    }
    #[cfg(not(unix))]
    false
}

pub fn install_command() -> String {
    format!(
        "sudo tee {RULE_PATH} > /dev/null <<'EOF'\n{}EOF\nsudo udevadm control --reload-rules && sudo udevadm trigger",
        RULE
    )
}

const SCRIPT: &str = "install -m 0644 \"$1\" /etc/udev/rules.d/70-discfw.rules && udevadm control --reload-rules && udevadm trigger --subsystem-match=usb --subsystem-match=tty";

/// As root: writes the rule and reloads udev.
pub fn install_as_root() -> Result<()> {
    std::fs::write(RULE_PATH, RULE)?;
    run(Command::new("udevadm").args(["control", "--reload-rules"]))?;
    run(Command::new("udevadm").args(["trigger", "--subsystem-match=usb", "--subsystem-match=tty"]))
}

/// As a desktop user: asks for the admin password through polkit (pkexec).
pub fn install_with_pkexec() -> Result<()> {
    let dir = private_dir()?;
    let file = dir.join("70-discfw.rules");
    std::fs::write(&file, RULE)?;
    let r = run(Command::new("pkexec").args(["/bin/sh", "-c", SCRIPT, "sh"]).arg(&file));
    let _ = std::fs::remove_file(&file);
    let _ = std::fs::remove_dir(&dir);
    r
}

pub fn has_pkexec() -> bool {
    ["/usr/bin/pkexec", "/bin/pkexec"].iter().any(|p| Path::new(p).exists())
}

fn private_dir() -> Result<PathBuf> {
    let base = std::env::var_os("XDG_RUNTIME_DIR").map(PathBuf::from).unwrap_or_else(std::env::temp_dir);
    for i in 0..100 {
        let d = base.join(format!("discfw-flasher-{}-{i}", std::process::id()));
        #[cfg(unix)]
        {
            use std::os::unix::fs::DirBuilderExt;
            if std::fs::DirBuilder::new().mode(0o700).create(&d).is_ok() {
                return Ok(d);
            }
        }
        #[cfg(not(unix))]
        if std::fs::create_dir(&d).is_ok() {
            return Ok(d);
        }
    }
    Err(Error::Io(std::io::Error::other("cannot create a private temporary directory")))
}

fn run(cmd: &mut Command) -> Result<()> {
    let st = cmd.status().map_err(|e| Error::Io(std::io::Error::new(e.kind(), format!("{:?}: {e}", cmd.get_program()))))?;
    if st.success() {
        Ok(())
    } else {
        Err(Error::Io(std::io::Error::other(format!("{:?} failed ({st})", cmd.get_program()))))
    }
}
