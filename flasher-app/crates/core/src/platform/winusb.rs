//! Windows: binds Microsoft's in-box WinUSB driver to the Disc's mask-ROM device (a108:eaef), no INF or Zadig.
//! Port of diskOS `src/windows-driver/bind_winusb.c`. Needs administrator rights; `elevate_and_bind` relaunches
//! this program elevated with the hidden `bind-winusb` subcommand.

use std::ffi::OsStr;
use std::os::windows::ffi::OsStrExt;

use windows_sys::Win32::Devices::DeviceAndDriverInstallation::*;
use windows_sys::Win32::Foundation::{CloseHandle, GetLastError, HANDLE, INVALID_HANDLE_VALUE};
use windows_sys::Win32::Security::{GetTokenInformation, TOKEN_ELEVATION, TOKEN_QUERY, TokenElevation};
use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetExitCodeProcess, INFINITE, OpenProcessToken, WaitForSingleObject};
use windows_sys::Win32::UI::Shell::{SEE_MASK_NOCLOSEPROCESS, SHELLEXECUTEINFOW, ShellExecuteExW};

use crate::{Error, Result};

const HARDWARE: &str = "USB\\VID_A108&PID_EAEF";
const CAP: usize = 4096;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DriverState {
    Absent,
    NoDriver,
    WinUsb,
    Other,
}

fn wide(s: &str) -> Vec<u16> {
    OsStr::new(s).encode_wide().chain(Some(0)).collect()
}

fn from_wide(b: &[u16]) -> String {
    let n = b.iter().position(|&c| c == 0).unwrap_or(b.len());
    String::from_utf16_lossy(&b[..n])
}

struct DevSet(HDEVINFO);

impl Drop for DevSet {
    fn drop(&mut self) {
        unsafe { SetupDiDestroyDeviceInfoList(self.0) };
    }
}

fn find() -> Result<Option<(DevSet, SP_DEVINFO_DATA, String)>> {
    let usb = wide("USB");
    let set = unsafe { SetupDiGetClassDevsW(std::ptr::null(), usb.as_ptr(), std::ptr::null_mut(), DIGCF_ALLCLASSES | DIGCF_PRESENT) };
    if set == INVALID_HANDLE_VALUE as HDEVINFO {
        return Err(Error::Usb("SetupDiGetClassDevs failed".into()));
    }
    let set = DevSet(set);
    let mut found = None;
    for i in 0.. {
        let mut dev: SP_DEVINFO_DATA = unsafe { std::mem::zeroed() };
        dev.cbSize = std::mem::size_of::<SP_DEVINFO_DATA>() as u32;
        if unsafe { SetupDiEnumDeviceInfo(set.0, i, &mut dev) } == 0 {
            break;
        }
        let mut id = vec![0u16; CAP];
        if unsafe { SetupDiGetDeviceInstanceIdW(set.0, &dev, id.as_mut_ptr(), CAP as u32, std::ptr::null_mut()) } == 0 {
            continue;
        }
        let id = from_wide(&id);
        if id.to_ascii_uppercase().starts_with(&format!("{HARDWARE}\\")) {
            if found.is_some() {
                return Err(Error::Usb("more than one Disc in mask-ROM mode".into()));
            }
            found = Some((dev, id));
        }
    }
    Ok(found.map(|(dev, id)| (set, dev, id)))
}

fn service(set: &DevSet, dev: &SP_DEVINFO_DATA) -> String {
    let mut buf = vec![0u16; CAP];
    let mut ty = 0u32;
    let ok = unsafe {
        SetupDiGetDeviceRegistryPropertyW(set.0, dev, SPDRP_SERVICE, &mut ty, buf.as_mut_ptr() as *mut u8, (CAP * 2) as u32, std::ptr::null_mut())
    };
    if ok == 0 { String::new() } else { from_wide(&buf) }
}

pub fn driver_state() -> DriverState {
    match find() {
        Ok(Some((set, dev, _))) => {
            let svc = service(&set, &dev);
            if svc.is_empty() {
                DriverState::NoDriver
            } else if svc.eq_ignore_ascii_case("WinUSB") {
                DriverState::WinUsb
            } else {
                DriverState::Other
            }
        }
        _ => DriverState::Absent,
    }
}

fn elevated() -> bool {
    let mut token: HANDLE = std::ptr::null_mut();
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
        return false;
    }
    let mut info = TOKEN_ELEVATION { TokenIsElevated: 0 };
    let mut size = 0u32;
    let ok = unsafe {
        GetTokenInformation(token, TokenElevation, &mut info as *mut _ as *mut _, std::mem::size_of::<TOKEN_ELEVATION>() as u32, &mut size)
    };
    unsafe { CloseHandle(token) };
    ok != 0 && info.TokenIsElevated != 0
}

/// Binds WinUSB; must run elevated. Exit codes for the elevated child: 0 ok, 2 no device, 3 other driver, 4 failed.
pub fn bind() -> Result<String> {
    if !elevated() {
        return Err(Error::Usb("binding WinUSB needs administrator rights".into()));
    }
    let Some((set, mut dev, id)) = find()? else {
        return Err(Error::Usb("no Disc in mask-ROM mode".into()));
    };
    let svc = service(&set, &dev);
    if svc.eq_ignore_ascii_case("WinUSB") {
        return Ok("WinUSB is already bound".into());
    }
    if !svc.is_empty() {
        return Err(Error::Usb(format!("{id} already uses driver {svc}; not replacing it")));
    }
    let windir = std::env::var("SystemRoot").or_else(|_| std::env::var("windir")).unwrap_or_else(|_| "C:\\Windows".into());
    let inf = format!("{windir}\\INF\\winusb.inf");
    let inf_w = wide(&inf);
    let mut params: SP_DEVINSTALL_PARAMS_W = unsafe { std::mem::zeroed() };
    params.cbSize = std::mem::size_of::<SP_DEVINSTALL_PARAMS_W>() as u32;
    let err = |what: &str| Error::Usb(format!("{what} failed ({})", unsafe { GetLastError() }));
    if unsafe { SetupDiGetDeviceInstallParamsW(set.0, &dev, &mut params) } == 0 {
        return Err(err("SetupDiGetDeviceInstallParams"));
    }
    if inf_w.len() > params.DriverPath.len() {
        return Err(Error::Usb("winusb.inf path too long".into()));
    }
    params.DriverPath[..inf_w.len()].copy_from_slice(&inf_w);
    params.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
    params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if unsafe { SetupDiSetDeviceInstallParamsW(set.0, &dev, &params) } == 0 {
        return Err(err("SetupDiSetDeviceInstallParams"));
    }
    if unsafe { SetupDiBuildDriverInfoList(set.0, &mut dev, SPDIT_CLASSDRIVER) } == 0 {
        return Err(err("SetupDiBuildDriverInfoList"));
    }
    let mut chosen: Option<SP_DRVINFO_DATA_V2_W> = None;
    for i in 0.. {
        let mut node: SP_DRVINFO_DATA_V2_W = unsafe { std::mem::zeroed() };
        node.cbSize = std::mem::size_of::<SP_DRVINFO_DATA_V2_W>() as u32;
        if unsafe { SetupDiEnumDriverInfoW(set.0, &dev, SPDIT_CLASSDRIVER, i, &mut node) } == 0 {
            break;
        }
        let mut buf = vec![0u8; std::mem::size_of::<SP_DRVINFO_DETAIL_DATA_W>() + CAP * 2];
        let detail = buf.as_mut_ptr() as *mut SP_DRVINFO_DETAIL_DATA_W;
        unsafe { (*detail).cbSize = std::mem::size_of::<SP_DRVINFO_DETAIL_DATA_W>() as u32 };
        let mut required = 0u32;
        if unsafe { SetupDiGetDriverInfoDetailW(set.0, &dev, &node, detail, buf.len() as u32, &mut required) } == 0 {
            continue;
        }
        let section = from_wide(unsafe { &(*detail).SectionName });
        let provider = from_wide(&node.ProviderName);
        if section.eq_ignore_ascii_case("WINUSB") && provider.eq_ignore_ascii_case("Microsoft") {
            if chosen.is_some() {
                unsafe { SetupDiDestroyDriverInfoList(set.0, &dev, SPDIT_CLASSDRIVER) };
                return Err(Error::Usb("winusb.inf offers more than one WINUSB driver".into()));
            }
            chosen = Some(node);
        }
    }
    let Some(node) = chosen else {
        unsafe { SetupDiDestroyDriverInfoList(set.0, &dev, SPDIT_CLASSDRIVER) };
        return Err(Error::Usb("winusb.inf has no WINUSB driver for this device".into()));
    };
    let mut reboot = 0;
    let ok = unsafe {
        SetupDiSetSelectedDriverW(set.0, &mut dev, &node as *const _ as *mut _) != 0
            && DiInstallDevice(std::ptr::null_mut(), set.0, &dev, &node, 0, &mut reboot) != 0
    };
    let e = unsafe { GetLastError() };
    unsafe { SetupDiDestroyDriverInfoList(set.0, &dev, SPDIT_CLASSDRIVER) };
    if !ok {
        return Err(Error::Usb(format!("installing WinUSB failed ({e})")));
    }
    Ok(if reboot != 0 { "WinUSB installed; Windows wants a restart".into() } else { "WinUSB installed".into() })
}

/// From a normal (non-elevated) process: asks for administrator rights and runs `bind-winusb`.
pub fn elevate_and_bind() -> Result<()> {
    let exe = std::env::current_exe()?;
    let exe_w = wide(&exe.to_string_lossy());
    let verb = wide("runas");
    let args = wide("bind-winusb");
    let mut info: SHELLEXECUTEINFOW = unsafe { std::mem::zeroed() };
    info.cbSize = std::mem::size_of::<SHELLEXECUTEINFOW>() as u32;
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = verb.as_ptr();
    info.lpFile = exe_w.as_ptr();
    info.lpParameters = args.as_ptr();
    info.nShow = 0;
    if unsafe { ShellExecuteExW(&mut info) } == 0 {
        return Err(Error::Usb("administrator rights were not granted".into()));
    }
    unsafe { WaitForSingleObject(info.hProcess, INFINITE) };
    let mut code = 1u32;
    unsafe {
        GetExitCodeProcess(info.hProcess, &mut code);
        CloseHandle(info.hProcess);
    }
    if code == 0 {
        Ok(())
    } else {
        Err(Error::Usb(format!("binding WinUSB failed (exit {code}); see `discfw-flasher bind-winusb` in an administrator terminal")))
    }
}
