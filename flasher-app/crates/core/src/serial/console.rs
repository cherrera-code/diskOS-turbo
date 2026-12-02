//! Root shell on discfw's USB serial console (the `disc-sh` protocol): marker-delimited commands and raw pushes.

use std::io::{ErrorKind, Read, Write};
use std::time::{Duration, Instant};

use serialport::{SerialPort, SerialPortType};

use crate::{Error, Reporter, Result};

const GADGET_VID: u16 = 0x0525;
const GADGET_PIDS: [u16; 2] = [0xa4a7, 0xa4a5];
const MAX_LINE: usize = 1000;

#[derive(Debug, Clone)]
pub struct PortInfo {
    pub name: String,
}

/// discfw's serial console: the Linux gadget IDs with manufacturer or serial "discfw". Windows reports the driver's
/// manufacturer and may drop the serial of a composite device, so there the IDs alone count; callers confirm with
/// `/etc/discfw-release` after connecting.
pub fn find_ports() -> Vec<PortInfo> {
    let Ok(ports) = serialport::available_ports() else { return Vec::new() };
    let mut out: Vec<PortInfo> = ports
        .into_iter()
        .filter(|p| match &p.port_type {
            SerialPortType::UsbPort(u) => {
                u.vid == GADGET_VID
                    && GADGET_PIDS.contains(&u.pid)
                    && (!cfg!(target_os = "linux")
                        || u.manufacturer.as_deref() == Some("discfw")
                        || u.serial_number.as_deref() == Some("discfw"))
            }
            _ => false,
        })
        .filter(|p| !(cfg!(target_os = "macos") && p.port_name.starts_with("/dev/tty.")))
        .map(|p| PortInfo { name: p.port_name })
        .collect();
    out.sort_by(|a, b| a.name.cmp(&b.name));
    out.dedup_by(|a, b| a.name == b.name);
    out
}

pub struct Console {
    port: Box<dyn SerialPort>,
    seq: u32,
}

impl Console {
    pub fn open(name: &str) -> Result<Self> {
        let port = serialport::new(name, 115_200)
            .timeout(Duration::from_millis(50))
            .open()
            .map_err(|e| Error::Serial(format!("{name}: {e}")))?;
        Self::from_port(port)
    }

    pub fn from_port(mut port: Box<dyn SerialPort>) -> Result<Self> {
        port.set_timeout(Duration::from_millis(50)).map_err(|e| Error::Serial(e.to_string()))?;
        let mut c = Console { port, seq: 0 };
        c.write(b"\x03\x15\n")?;
        c.drain(Duration::from_millis(200), Duration::from_secs(1))?;
        Ok(c)
    }

    fn write(&mut self, data: &[u8]) -> Result<()> {
        let mut off = 0;
        let mut last = Instant::now();
        while off < data.len() {
            match self.port.write(&data[off..]) {
                Ok(0) => return Err(Error::Serial("the console closed".into())),
                Ok(n) => {
                    off += n;
                    last = Instant::now();
                }
                Err(e) if matches!(e.kind(), ErrorKind::TimedOut | ErrorKind::WouldBlock | ErrorKind::Interrupted) => {
                    if last.elapsed() > Duration::from_secs(30) {
                        return Err(Error::Serial("the player stopped reading (30 s)".into()));
                    }
                }
                Err(e) => return Err(Error::Serial(format!("console write: {e}"))),
            }
        }
        Ok(())
    }

    fn read_some(&mut self, buf: &mut Vec<u8>) -> Result<usize> {
        let mut chunk = [0u8; 4096];
        match self.port.read(&mut chunk) {
            Ok(0) => Err(Error::Serial("the console closed (player rebooted or USB reset)".into())),
            Ok(n) => {
                buf.extend_from_slice(&chunk[..n]);
                Ok(n)
            }
            Err(e) if matches!(e.kind(), ErrorKind::TimedOut | ErrorKind::WouldBlock | ErrorKind::Interrupted) => Ok(0),
            Err(e) => Err(Error::Serial(format!("console closed: {e}"))),
        }
    }

    fn drain(&mut self, quiet: Duration, limit: Duration) -> Result<Vec<u8>> {
        let mut buf = Vec::new();
        let end = Instant::now() + limit;
        let mut last = Instant::now();
        while Instant::now() < end {
            if self.read_some(&mut buf)? > 0 {
                last = Instant::now();
            } else if last.elapsed() > quiet {
                break;
            }
        }
        Ok(buf)
    }

    fn wait_for(&mut self, marker: &str, timeout: Duration) -> Result<String> {
        let mut buf = Vec::new();
        let end = Instant::now() + timeout;
        while Instant::now() < end {
            self.read_some(&mut buf)?;
            let text = String::from_utf8_lossy(&buf);
            if text.contains(marker) {
                return Ok(text.into_owned());
            }
        }
        Err(Error::Serial(format!("no answer from the player within {} s", timeout.as_secs())))
    }

    fn tag(&mut self) -> String {
        self.seq += 1;
        format!("{}_{}", std::process::id(), self.seq)
    }

    /// Runs one shell command; returns its output (CR stripped) and exit code.
    pub fn run(&mut self, cmd: &str, timeout: Duration) -> Result<(String, i32)> {
        let tag = self.tag();
        let line = format!("echo __B\"\"EGIN_{tag}__; {cmd}; echo __E\"\"ND_{tag}__ rc=$?\n");
        if line.len() > MAX_LINE {
            return Err(Error::Serial("command too long for the player's shell".into()));
        }
        let (begin, end) = (format!("__BEGIN_{tag}__"), format!("__END_{tag}__ rc="));
        self.write(line.as_bytes())?;
        let text = self.wait_for(&end, timeout)?.replace('\r', "");
        let body = text.split_once(&begin).map_or(text.as_str(), |(_, b)| b);
        let (body, tail) = body.split_once(&end).unwrap_or((body, ""));
        let rc = tail.lines().next().unwrap_or("").trim().parse().unwrap_or(-1);
        Ok((body.trim_matches('\n').to_string(), rc))
    }

    /// Runs a command that must succeed; returns its output.
    pub fn ok(&mut self, cmd: &str, timeout: Duration) -> Result<String> {
        let (out, rc) = self.run(cmd, timeout)?;
        if rc != 0 {
            let detail = out.lines().last().unwrap_or("").to_string();
            return Err(Error::Serial(format!("`{cmd}` failed ({rc}): {detail}")));
        }
        Ok(out)
    }

    /// Copies `data` to `remote` on the player (raw bytes through the tty), then checks its sha256 there.
    pub fn push(&mut self, data: &[u8], remote: &str, rep: &Reporter) -> Result<()> {
        let tag = self.tag();
        let new = format!("{remote}.new");
        let line = format!(
            "o=$(stty -g); stty raw -echo; echo __RE\"\"ADY_{tag}__; head -c {} > '{new}'; stty $o; echo __PU\"\"SHED_{tag}__\n",
            data.len()
        );
        self.write(line.as_bytes())?;
        self.wait_for(&format!("__READY_{tag}__"), Duration::from_secs(10))?;
        std::thread::sleep(Duration::from_millis(200));
        let start = Instant::now();
        for (i, chunk) in data.chunks(16 * 1024).enumerate() {
            self.write(chunk)?;
            let done = ((i + 1) * 16 * 1024).min(data.len()) as u64;
            if i % 16 == 15 || done == data.len() as u64 {
                rep.progress(done, data.len() as u64);
            }
        }
        self.wait_for(&format!("__PUSHED_{tag}__"), Duration::from_secs(120))?;
        let secs = start.elapsed().as_secs_f64().max(0.001);
        rep.log(format!("pushed {} bytes in {secs:.1} s ({:.2} MB/s)", data.len(), data.len() as f64 / secs / 1e6));
        let want = crate::sha256_hex(data);
        let out = self.ok(&format!("mv '{new}' '{remote}' && sha256sum '{remote}'"), Duration::from_secs(120))?;
        if !out.contains(&want) {
            return Err(Error::Serial(format!("{remote} on the player does not match (sha256 expected {want})")));
        }
        Ok(())
    }
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::*;
    use serialport::TTYPort;
    use std::process::{Child, Command};

    fn shell() -> (Console, Child) {
        let (master, slave) = TTYPort::pair().unwrap();
        let tty = slave.name().unwrap();
        let child = Command::new("setsid")
            .args(["sh", "-c", &format!("exec sh -i < {tty} > {tty} 2>&1")])
            .spawn()
            .unwrap();
        std::thread::sleep(Duration::from_millis(300));
        std::mem::forget(slave);
        (Console::from_port(Box::new(master)).unwrap(), child)
    }

    #[test]
    fn runs_commands_and_pushes() {
        let (mut c, mut child) = shell();
        let (out, rc) = c.run("echo hello; echo world", Duration::from_secs(5)).unwrap();
        assert_eq!((out.as_str(), rc), ("hello\nworld", 0));
        assert_eq!(c.run("false", Duration::from_secs(5)).unwrap().1, 1);
        let dir = std::env::temp_dir().join(format!("discfw-flasher-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let remote = dir.join("blob");
        let data: Vec<u8> = (0..300_000u32).map(|i| (i * 7 + i / 251) as u8).collect();
        c.push(&data, remote.to_str().unwrap(), &Reporter::new(|_| {})).unwrap();
        assert_eq!(std::fs::read(&remote).unwrap(), data);
        let _ = std::fs::remove_dir_all(&dir);
        let _ = child.kill();
    }
}
