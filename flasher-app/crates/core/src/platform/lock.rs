//! One program at a time on the Disc: the same lock diskOS and `disc-flash` take.

use crate::{Error, Result};

pub struct Lock {
    #[cfg(unix)]
    _file: std::fs::File,
    #[cfg(windows)]
    handle: windows_sys::Win32::Foundation::HANDLE,
}

const BUSY: &str = "another flasher (discfw-flasher, disc-flash or the diskOS installer) is using the Disc";

#[cfg(unix)]
pub fn acquire() -> Result<Lock> {
    use std::fs::OpenOptions;
    use std::os::unix::fs::{FileTypeExt, OpenOptionsExt};
    let path = "/tmp/diskos-installer.lock";
    let file = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o666)
        .custom_flags(libc_o_nofollow())
        .open(path)
        .or_else(|_| OpenOptions::new().read(true).custom_flags(libc_o_nofollow()).open(path))
        .map_err(|e| Error::Io(std::io::Error::new(e.kind(), format!("{path}: {e}"))))?;
    let ft = file.metadata()?.file_type();
    if !ft.is_file() || ft.is_symlink() || ft.is_fifo() {
        return Err(Error::Usb(format!("{path} is not a regular file")));
    }
    match file.try_lock() {
        Ok(()) => Ok(Lock { _file: file }),
        Err(std::fs::TryLockError::WouldBlock) => Err(Error::Usb(BUSY.into())),
        Err(std::fs::TryLockError::Error(e)) => Err(e.into()),
    }
}

#[cfg(target_os = "linux")]
fn libc_o_nofollow() -> i32 {
    0o400000
}

#[cfg(target_os = "macos")]
fn libc_o_nofollow() -> i32 {
    0x0100
}

#[cfg(windows)]
pub fn acquire() -> Result<Lock> {
    use windows_sys::Win32::Foundation::{WAIT_ABANDONED, WAIT_OBJECT_0};
    use windows_sys::Win32::System::Threading::{CreateMutexW, WaitForSingleObject};
    let name: Vec<u16> = "Global\\diskos-installer\0".encode_utf16().collect();
    let handle = unsafe { CreateMutexW(std::ptr::null(), 0, name.as_ptr()) };
    if handle.is_null() {
        return Err(Error::Usb(BUSY.into()));
    }
    match unsafe { WaitForSingleObject(handle, 0) } {
        WAIT_OBJECT_0 | WAIT_ABANDONED => Ok(Lock { handle }),
        _ => {
            unsafe { windows_sys::Win32::Foundation::CloseHandle(handle) };
            Err(Error::Usb(BUSY.into()))
        }
    }
}

#[cfg(windows)]
impl Drop for Lock {
    fn drop(&mut self) {
        unsafe {
            windows_sys::Win32::System::Threading::ReleaseMutex(self.handle);
            windows_sys::Win32::Foundation::CloseHandle(self.handle);
        }
    }
}

#[cfg(windows)]
unsafe impl Send for Lock {}
