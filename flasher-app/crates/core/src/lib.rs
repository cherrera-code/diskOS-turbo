//! discfw flasher: everything except the GUI.

pub mod cache;
pub mod image;
pub mod lzo;
pub mod maskrom;
pub mod platform;
pub mod release;
pub mod serial;
pub mod squashfs;
pub mod stock;

use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};

pub const BLOCK: usize = 128 * 1024;
pub const MTD2_MAX_BLOCKS: u32 = 768;

pub const MASKROM_HOWTO: &str = "Power the Disc off, hold Volume Down, plug in USB (the screen stays black), release after 3 s.";
pub const AFTER_FULL_WRITE: &str = "Unplug USB, then hold Power about 6 s to start the player.";

#[derive(Debug)]
pub enum Error {
    Io(std::io::Error),
    Image(String),
    Net(String),
    Usb(String),
    /// A failure on the player; `written` tells whether the NAND may have changed.
    Device { msg: String, written: bool },
    Serial(String),
    Cancelled,
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Error::Io(e) => write!(f, "{e}"),
            Error::Image(s) | Error::Net(s) | Error::Usb(s) | Error::Serial(s) => f.write_str(s),
            Error::Device { msg, written: false } => write!(f, "{msg} (nothing was written)"),
            Error::Device { msg, written: true } => write!(f, "{msg} (the rootfs is incomplete: write it again before starting the player)"),
            Error::Cancelled => f.write_str("cancelled, nothing was written"),
        }
    }
}

impl std::error::Error for Error {}

impl From<std::io::Error> for Error {
    fn from(e: std::io::Error) -> Self {
        Error::Io(e)
    }
}

pub type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, Clone)]
pub enum Event {
    Stage(String),
    Progress { done: u64, total: u64 },
    Log(String),
}

/// Progress sink plus a cancel flag, shared by the CLI and the GUI worker.
#[derive(Clone)]
pub struct Reporter {
    f: Arc<dyn Fn(Event) + Send + Sync>,
    cancel: Arc<AtomicBool>,
    cancellable: Arc<AtomicBool>,
}

impl Reporter {
    pub fn new(f: impl Fn(Event) + Send + Sync + 'static) -> Self {
        Reporter { f: Arc::new(f), cancel: Arc::default(), cancellable: Arc::new(AtomicBool::new(true)) }
    }

    pub fn stage(&self, s: impl Into<String>) {
        (self.f)(Event::Stage(s.into()));
    }

    pub fn progress(&self, done: u64, total: u64) {
        (self.f)(Event::Progress { done, total });
    }

    pub fn log(&self, s: impl Into<String>) {
        (self.f)(Event::Log(s.into()));
    }

    pub fn cancel(&self) {
        self.cancel.store(true, Ordering::SeqCst);
    }

    /// From here on the operation must run to its end.
    pub fn commit(&self) {
        self.cancellable.store(false, Ordering::SeqCst);
    }

    pub fn can_cancel(&self) -> bool {
        self.cancellable.load(Ordering::SeqCst)
    }

    pub fn check(&self) -> Result<()> {
        if self.cancellable.load(Ordering::SeqCst) && self.cancel.load(Ordering::SeqCst) {
            Err(Error::Cancelled)
        } else {
            Ok(())
        }
    }
}

pub fn sha256_hex(data: &[u8]) -> String {
    use sha2::Digest;
    image::hex(&sha2::Sha256::digest(data))
}
