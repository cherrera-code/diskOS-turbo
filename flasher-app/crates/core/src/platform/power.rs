//! Keeps the computer awake while the Disc is being written.

pub struct Awake {
    #[cfg(unix)]
    child: Option<std::process::Child>,
}

pub fn keep_awake() -> Awake {
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED, SetThreadExecutionState};
        unsafe { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED) };
        Awake {}
    }
    #[cfg(unix)]
    {
        let pid = std::process::id().to_string();
        let mut cmd = if cfg!(target_os = "macos") {
            let mut c = std::process::Command::new("/usr/bin/caffeinate");
            c.args(["-dims", "-w", &pid]);
            c
        } else {
            let mut c = std::process::Command::new("systemd-inhibit");
            c.args(["--what=sleep:idle", "--who=discfw-flasher", "--why=Writing the Disc", "--mode=block", "sleep", "infinity"]);
            c
        };
        let child = cmd
            .stdin(std::process::Stdio::null())
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::null())
            .spawn()
            .ok();
        Awake { child }
    }
}

impl Drop for Awake {
    fn drop(&mut self) {
        #[cfg(unix)]
        if let Some(c) = &mut self.child {
            let _ = c.kill();
            let _ = c.wait();
        }
        #[cfg(windows)]
        unsafe {
            use windows_sys::Win32::System::Power::{ES_CONTINUOUS, SetThreadExecutionState};
            SetThreadExecutionState(ES_CONTINUOUS);
        }
    }
}
