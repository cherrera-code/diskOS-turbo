//! Ingenic X2000 mask-ROM USB boot protocol (vendor requests + bulk endpoints 0x01/0x81), over nusb.

use std::time::{Duration, Instant};

use nusb::transfer::{Buffer, Bulk, ControlIn, ControlOut, ControlType, In, Out, Recipient};
use nusb::{DeviceInfo, Endpoint, Interface, MaybeFuture};

use crate::{Error, Result};

pub const VID: u16 = 0xa108;
pub const PID: u16 = 0xeaef;

const VR_GET_CPU_INFO: u8 = 0;
const VR_SET_DATA_ADDRESS: u8 = 1;
const VR_SET_DATA_LENGTH: u8 = 2;
const VR_FLUSH_CACHES: u8 = 3;
const VR_PROGRAM_START1: u8 = 4;

const CTRL_TIMEOUT: Duration = Duration::from_secs(2);
const CHUNK: usize = 256 * 1024;
const IN_FLIGHT: usize = 4;

pub fn devices() -> Vec<DeviceInfo> {
    nusb::list_devices()
        .wait()
        .map(|it| it.filter(|d| d.vendor_id() == VID && d.product_id() == PID).collect())
        .unwrap_or_default()
}

pub fn describe(d: &DeviceInfo) -> String {
    let speed = match d.speed() {
        Some(nusb::Speed::Full) => "full speed (12 Mbit/s)",
        Some(nusb::Speed::High) => "high speed (480 Mbit/s)",
        Some(nusb::Speed::Low) => "low speed",
        Some(_) => "super speed",
        None => "unknown speed",
    };
    format!("Ingenic mask ROM {VID:04x}:{PID:04x}, bus {} address {}, {speed}", d.bus_id(), d.device_address())
}

pub struct MaskRom {
    iface: Interface,
    out: Endpoint<Bulk, Out>,
    inp: Endpoint<Bulk, In>,
}

fn usb_err(what: &str, e: impl std::fmt::Display) -> Error {
    Error::Usb(format!("{what}: {e}"))
}

fn open_hint(e: &nusb::Error) -> String {
    match e.kind() {
        nusb::ErrorKind::PermissionDenied if cfg!(target_os = "linux") => {
            format!("{e}: no permission to use the Disc over USB; install the udev rule (discfw-flasher udev --install) or run as root")
        }
        nusb::ErrorKind::PermissionDenied | nusb::ErrorKind::NotFound if cfg!(windows) => {
            format!("{e}: Windows has no WinUSB driver bound to the Disc in mask-ROM mode; install it from the flasher (needs administrator)")
        }
        nusb::ErrorKind::Busy => format!("{e}: another program is using the Disc (diskOS installer, usbboot?)"),
        _ => e.to_string(),
    }
}

impl MaskRom {
    pub fn open(info: &DeviceInfo) -> Result<Self> {
        let dev = info.open().wait().map_err(|e| Error::Usb(open_hint(&e)))?;
        if cfg!(target_os = "macos") && dev.active_configuration().is_err() {
            dev.set_configuration(1).wait().map_err(|e| usb_err("set configuration", e))?;
        }
        let iface = dev.claim_interface(0).wait().map_err(|e| Error::Usb(open_hint(&e)))?;
        let out = iface.endpoint::<Bulk, Out>(0x01).map_err(|e| usb_err("bulk OUT endpoint", e))?;
        let inp = iface.endpoint::<Bulk, In>(0x81).map_err(|e| usb_err("bulk IN endpoint", e))?;
        Ok(MaskRom { iface, out, inp })
    }

    fn vendor_out(&self, request: u8, param: u32, timeout: Duration) -> std::result::Result<(), nusb::transfer::TransferError> {
        self.iface
            .control_out(
                ControlOut {
                    control_type: ControlType::Vendor,
                    recipient: Recipient::Device,
                    request,
                    value: (param >> 16) as u16,
                    index: param as u16,
                    data: &[],
                },
                timeout,
            )
            .wait()
    }

    fn request(&self, name: &str, request: u8, param: u32) -> Result<()> {
        self.vendor_out(request, param, CTRL_TIMEOUT).map_err(|e| usb_err(name, e))
    }

    pub fn cpu_info(&self, timeout: Duration) -> Result<String> {
        let v = self
            .iface
            .control_in(
                ControlIn { control_type: ControlType::Vendor, recipient: Recipient::Device, request: VR_GET_CPU_INFO, value: 0, index: 0, length: 8 },
                timeout,
            )
            .wait()
            .map_err(|e| usb_err("GET_CPU_INFO", e))?;
        Ok(String::from_utf8_lossy(&v).trim_end_matches('\0').to_string())
    }

    pub fn flush_caches(&self) -> Result<()> {
        self.request("FLUSH_CACHES", VR_FLUSH_CACHES, 0)
    }

    pub fn start1(&self, addr: u32) -> Result<()> {
        self.request("PROGRAM_START1", VR_PROGRAM_START1, addr)
    }

    /// Writes `data` to device memory at `addr`.
    pub fn write(&mut self, addr: u32, data: &[u8], mut progress: impl FnMut(usize)) -> Result<()> {
        self.request("SET_DATA_ADDRESS", VR_SET_DATA_ADDRESS, addr)?;
        self.request("SET_DATA_LENGTH", VR_SET_DATA_LENGTH, data.len() as u32)?;
        let mut sent = 0;
        let mut chunks = data.chunks(CHUNK);
        loop {
            while self.out.pending() < IN_FLIGHT {
                let Some(c) = chunks.next() else { break };
                let mut b = self.out.allocate(c.len());
                b.extend_from_slice(c);
                self.out.submit(b);
            }
            if self.out.pending() == 0 {
                break;
            }
            let Some(done) = self.out.wait_next_complete(Duration::from_secs(60)) else {
                self.out.cancel_all();
                return Err(Error::Usb(format!("upload to {addr:#x} stalled at {sent} of {} bytes", data.len())));
            };
            done.status.map_err(|e| usb_err(&format!("upload to {addr:#x} at {sent}"), e))?;
            sent += done.actual_len;
            progress(sent);
        }
        if sent != data.len() {
            return Err(Error::Usb(format!("upload to {addr:#x}: {sent} of {} bytes", data.len())));
        }
        Ok(())
    }

    /// Uploads `data` and reads it back; code is never run from a corrupted upload.
    pub fn write_verified(&mut self, addr: u32, data: &[u8]) -> Result<()> {
        self.write(addr, data, |_| {})?;
        if self.read(addr, data.len())? != data {
            return Err(Error::Usb(format!("upload to {addr:#x} reads back different; try another cable or port")));
        }
        Ok(())
    }

    /// Reads `len` bytes of device memory at `addr`.
    pub fn read(&mut self, addr: u32, len: usize) -> Result<Vec<u8>> {
        self.request("SET_DATA_ADDRESS", VR_SET_DATA_ADDRESS, addr)?;
        self.request("SET_DATA_LENGTH", VR_SET_DATA_LENGTH, len as u32)?;
        let mps = self.inp.max_packet_size().max(1);
        let mut out = Vec::with_capacity(len);
        while out.len() < len {
            let want = (len - out.len()).min(CHUNK);
            let mut b: Buffer = self.inp.allocate(want.div_ceil(mps) * mps);
            b.set_requested_len(want.div_ceil(mps) * mps);
            let c = self.inp.transfer_blocking(b, Duration::from_secs(10));
            c.status.map_err(|e| usb_err(&format!("read {addr:#x}"), e))?;
            if c.actual_len == 0 {
                return Err(Error::Usb(format!("read {addr:#x}: no data")));
            }
            out.extend_from_slice(&c.buffer[..c.actual_len.min(len - out.len())]);
        }
        Ok(out)
    }

    /// After PROGRAM_START1 into code that runs a while: one request, left pending until the ROM answers again.
    /// Never poll with short timeouts: the ROM still answers cancelled requests later and its USB handling then
    /// stops (seen on the Disc, 2026-12-02).
    pub fn wait_ready(&self, timeout: Duration) -> Result<Duration> {
        let start = Instant::now();
        match self.vendor_out(VR_SET_DATA_ADDRESS, 0, timeout) {
            Ok(()) => Ok(start.elapsed()),
            Err(nusb::transfer::TransferError::Disconnected) => Err(Error::Usb("the Disc disconnected from USB".into())),
            Err(e) => Err(usb_err(&format!("no answer from the Disc for {} s", timeout.as_secs()), e)),
        }
    }
}
