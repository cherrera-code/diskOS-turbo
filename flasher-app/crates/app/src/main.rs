#![cfg_attr(all(windows, feature = "gui"), windows_subsystem = "windows")]

pub const VERSION: &str = concat!(env!("CARGO_PKG_VERSION"), " (", env!("DISCFW_FLASHER_COMMIT"), ")");

mod cli;
#[cfg(feature = "gui")]
mod gui;

use clap::Parser;

#[cfg(windows)]
fn attach_console() {
    use windows_sys::Win32::System::Console::{ATTACH_PARENT_PROCESS, AttachConsole};
    unsafe { AttachConsole(ATTACH_PARENT_PROCESS) };
}

fn has_display() -> bool {
    if cfg!(any(windows, target_os = "macos")) {
        return true;
    }
    std::env::var_os("WAYLAND_DISPLAY").is_some() || std::env::var_os("DISPLAY").is_some()
}

fn main() {
    let args: Vec<_> = std::env::args_os().collect();
    #[cfg(feature = "gui")]
    if args.len() == 1 && has_display() {
        gui::run(None);
        return;
    }
    #[cfg(windows)]
    attach_console();
    let cli = cli::Cli::parse_from(args);
    let Some(cmd) = cli.cmd else {
        if !has_display() || !cfg!(feature = "gui") {
            eprintln!("no display: use a subcommand (discfw-flasher --help)");
        }
        std::process::exit(2);
    };
    if let Err(e) = cli::run(cmd) {
        eprintln!("discfw-flasher: {e}");
        std::process::exit(1);
    }
}
