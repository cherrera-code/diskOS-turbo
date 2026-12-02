//! Update a player that runs discfw: trial-boot the new image from /usr/data, then let its `discflash` write the
//! NAND blocks that differ (the `disc-update` flow).

use std::time::{Duration, Instant};

use super::console::{Console, find_ports};
use crate::image::{Flavor, Image};
use crate::{Error, Reporter, Result};

const B: &str = "/usr/data/discfw/boot";
const SHORT: Duration = Duration::from_secs(20);

pub fn port(explicit: Option<&str>) -> Result<String> {
    if let Some(p) = explicit {
        return Ok(p.to_string());
    }
    let ports = find_ports();
    match ports.len() {
        0 => Err(Error::Serial(
            "no discfw player on USB: connect it while it runs discfw in Player mode (USB DAC mode has no console)".into(),
        )),
        1 => Ok(ports[0].name.clone()),
        _ => Err(Error::Serial(format!(
            "several discfw players connected ({}); pick one",
            ports.iter().map(|p| p.name.as_str()).collect::<Vec<_>>().join(", ")
        ))),
    }
}

fn ready(c: &mut Console, sha: &str) -> Result<bool> {
    let (out, rc) = c.run(&format!("discflash -n {B}/rootfs.sqfs > /dev/null 2>&1 && sha256sum {B}/rootfs.sqfs"), SHORT)?;
    Ok(rc == 0 && out.lines().any(|l| l.starts_with(&format!("{sha} "))))
}

fn boot_id(c: &mut Console) -> Result<String> {
    Ok(c.ok("cat /proc/sys/kernel/random/boot_id", SHORT)?.trim().to_string())
}

fn free_kib(c: &mut Console) -> Result<u64> {
    let out = c.ok("df -k /usr/data | tail -1", SHORT)?;
    out.split_whitespace()
        .nth(3)
        .and_then(|v| v.parse().ok())
        .ok_or_else(|| Error::Serial(format!("cannot read free space on /usr/data: {out}")))
}

/// Waits for the console to come back after a reboot into the trial image.
fn reconnect(name_hint: &str, old_boot: &str, sha: &str, rep: &Reporter) -> Result<Console> {
    let end = Instant::now() + Duration::from_secs(180);
    let mut booted: Option<Instant> = None;
    std::thread::sleep(Duration::from_secs(5));
    while Instant::now() < end {
        let ports = find_ports();
        let name = ports.iter().find(|p| p.name == name_hint).or(ports.first()).map(|p| p.name.clone());
        if let Some(name) = name
            && let Ok(mut c) = Console::open(&name)
            && let Ok(id) = boot_id(&mut c)
            && id != old_boot
        {
            if ready(&mut c, sha)? {
                return Ok(c);
            }
            if booted.get_or_insert_with(Instant::now).elapsed() > Duration::from_secs(30) {
                return Err(Error::Device {
                    msg: "the player restarted from its NAND image, not the new one; the new image may not boot".into(),
                    written: false,
                });
            }
        }
        rep.check()?;
        std::thread::sleep(Duration::from_secs(2));
    }
    Err(Error::Device { msg: "the player did not come back within 180 s".into(), written: false })
}

pub fn update(img: &Image, explicit_port: Option<&str>, rep: &Reporter) -> Result<String> {
    if !matches!(img.flavor, Flavor::Discfw { .. }) {
        return Err(Error::Image("update installs discfw images only; use a full write for the stock firmware".into()));
    }
    if !img.has_discflash {
        return Err(Error::Image("this image has no /usr/sbin/discflash; use a full write".into()));
    }
    let data = img.load_used()?;
    let name = port(explicit_port)?;
    rep.stage("Connecting to the player");
    rep.log(format!("console {name}"));
    let mut c = Console::open(&name)?;
    let running = c.ok("head -1 /etc/discfw-release", SHORT)?;
    if !running.trim().starts_with("discfw ") {
        return Err(Error::Serial(format!("{name} is not a discfw player ({})", running.trim())));
    }
    rep.log(format!("player runs {}", running.trim()));
    if c.run(&format!("grep -q ' /usr/data ubifs' /proc/mounts && mkdir -p {B} && echo ok"), SHORT)?.0 != "ok" {
        return Err(Error::Serial("the player has no writable /usr/data".into()));
    }
    if ready(&mut c, &img.sha256)? {
        rep.log("the player already runs this image as a trial boot");
    } else {
        rep.check()?;
        c.ok(&format!("rm -f {B}/try {B}/rootfs.sqfs {B}/rootfs.sqfs.new"), SHORT)?;
        let need = data.len() as u64 / 1024 + 2048;
        let free = free_kib(&mut c)?;
        if free < need {
            return Err(Error::Serial(format!("/usr/data has {} MiB free, the image needs {} MiB", free / 1024, need / 1024)));
        }
        let old = boot_id(&mut c)?;
        rep.stage("Copying the image to the player");
        c.push(&data, &format!("{B}/rootfs.sqfs"), rep)?;
        rep.check()?;
        c.ok(&format!("touch {B}/try && sync"), SHORT)?;
        rep.stage("Restarting into the new image");
        let (out, _) = c.run(
            "cp /usr/sbin/discreset /tmp/discreset && chmod +x /tmp/discreset && setsid sh -c '/etc/init.d/rcK > /dev/null 2>&1; sync; /tmp/discreset' < /dev/null > /dev/null 2>&1 & echo fired",
            SHORT,
        )?;
        if !out.contains("fired") {
            return Err(Error::Serial(format!("could not restart the player: {out}")));
        }
        drop(c);
        c = reconnect(&name, &old, &img.sha256, rep)?;
        rep.log(format!("trial boot: {}", c.ok("head -1 /etc/discfw-release", SHORT)?.trim()));
    }
    rep.stage("Writing the NAND (discflash)");
    rep.commit();
    let (out, rc) = c.run(&format!("discflash {B}/rootfs.sqfs 2>&1"), Duration::from_secs(600)).map_err(|e| Error::Device {
        msg: format!("{e}; discflash may still be writing: wait, then run the update again before restarting the player"),
        written: true,
    })?;
    for l in out.lines() {
        rep.log(l);
    }
    if rc != 0 {
        return Err(Error::Device { msg: format!("discflash failed: {}", out.lines().last().unwrap_or("")), written: true });
    }
    c.ok(&format!("rm -f {B}/try {B}/rootfs.sqfs {B}/rootfs.sqfs.new"), SHORT)?;
    Ok(out.lines().find(|l| l.starts_with("rootfs:")).unwrap_or("").to_string())
}
