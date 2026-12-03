use std::io::{BufRead, Write};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Instant;

use clap::{Parser, Subcommand};
use discfw_flasher_core::image::{self, Flavor, Image};
use discfw_flasher_core::maskrom::session::{self, Job};
use discfw_flasher_core::platform::udev;
use discfw_flasher_core::serial::update;
use discfw_flasher_core::{AFTER_FULL_WRITE, Error, Event, Reporter, release, stock};

#[derive(Parser)]
#[command(name = "discfw-flasher", version = crate::VERSION, about = "Install, update or remove discfw on the FiiO Snowsky Disc. Without arguments: the graphical flasher.")]
pub struct Cli {
    #[command(subcommand)]
    pub cmd: Option<Cmd>,
}

#[derive(Subcommand)]
pub enum Cmd {
    /// Full write over USB in mask-ROM mode (power off, hold Volume Down, plug USB)
    Install {
        /// discfw image (*.squashfs); omit with --latest
        image: Option<PathBuf>,
        /// download the newest discfw image from GitHub (nightly included)
        #[arg(long, conflicts_with = "image")]
        latest: bool,
        /// rewrite blocks even when they already hold the same data
        #[arg(long)]
        no_skip: bool,
        /// do not ask for confirmation
        #[arg(long, short)]
        yes: bool,
    },
    /// Full write of FiiO's stock V2.57 rootfs (downloads FiiO's update unless --zip is given)
    RestoreStock {
        /// FiiO's SNOWSKY_DISC_update_20260909_v257.zip
        #[arg(long)]
        zip: Option<PathBuf>,
        #[arg(long, short)]
        yes: bool,
    },
    /// Update a player that runs discfw, over its USB serial console (no mask-ROM needed)
    Update {
        image: Option<PathBuf>,
        #[arg(long, conflicts_with = "image")]
        latest: bool,
        /// serial port (default: the one discfw player found)
        #[arg(long)]
        port: Option<String>,
        #[arg(long, short)]
        yes: bool,
    },
    /// Mask-ROM, read only: NAND, bad blocks, stock base, timings
    Probe {
        /// also save the raw status words here
        #[arg(long)]
        dump: Option<PathBuf>,
    },
    /// Mask-ROM, read only: print the status a writer left in the Disc's RAM (after a failed run)
    #[command(hide = true)]
    Attach {
        #[arg(long)]
        dump: Option<PathBuf>,
    },
    /// Check an image file (no device needed)
    Check {
        image: Option<PathBuf>,
        #[arg(long, conflicts_with = "image")]
        latest: bool,
    },
    /// Open the window with an image already chosen
    #[cfg(feature = "gui")]
    Gui { image: Option<PathBuf> },
    /// Linux: show or install the udev rule for USB access without root
    Udev {
        #[arg(long)]
        install: bool,
    },
    #[cfg(windows)]
    #[command(hide = true)]
    BindWinusb,
}

fn reporter() -> Reporter {
    let last = Arc::new(Mutex::new((Instant::now(), 0u64)));
    Reporter::new(move |e| {
        let mut err = std::io::stderr().lock();
        match e {
            Event::Stage(s) => {
                let _ = writeln!(err, "\r\x1b[K==> {s}");
            }
            Event::Log(s) => {
                let _ = writeln!(err, "\r\x1b[K    {s}");
            }
            Event::Progress { done, total } => {
                let mut l = last.lock().unwrap();
                let pct = (done * 100).checked_div(total).unwrap_or(0);
                if pct != l.1 || l.0.elapsed().as_millis() > 500 || done == total {
                    *l = (Instant::now(), pct);
                    let _ = write!(err, "\r\x1b[K    {pct:3}%  {done}/{total}");
                    if done == total {
                        let _ = writeln!(err);
                    }
                    let _ = err.flush();
                }
            }
        }
    })
}

fn confirm(what: &str, yes: bool) -> Result<(), Error> {
    eprintln!("{what}");
    if yes {
        return Ok(());
    }
    eprint!("Type 'flash' to continue: ");
    let _ = std::io::stderr().flush();
    let mut line = String::new();
    std::io::stdin().lock().read_line(&mut line)?;
    if line.trim() == "flash" { Ok(()) } else { Err(Error::Cancelled) }
}

fn resolve(image: Option<PathBuf>, latest: bool, rep: &Reporter) -> Result<Image, Error> {
    let path = match (image, latest) {
        (Some(p), _) => p,
        (None, true) => {
            rep.stage("Looking up the newest discfw image");
            let r = release::latest()?;
            rep.log(format!("{} ({}), {}", r.tag, r.published, r.asset));
            release::download(&r, rep)?
        }
        (None, false) => return Err(Error::Image("give an image file, or --latest".into())),
    };
    image::open(&path)
}

fn full_write(img: &Image, skip_same: bool, yes: bool, rep: &Reporter) -> Result<(), Error> {
    eprintln!("image: {} ({})\nsha256: {}", img.path.display(), img.describe(), img.sha256);
    confirm(
        "Writes only the rootfs partition, after the Disc proves its kernel and recovery are FiiO V2.57. Takes about a minute; do not unplug.",
        yes,
    )?;
    let out = session::run(Job::Write { image: img, skip_same }, rep)?;
    eprintln!("{}\n{AFTER_FULL_WRITE}", out.summary);
    Ok(())
}

pub fn run(cmd: Cmd) -> Result<(), Error> {
    let rep = reporter();
    match cmd {
        Cmd::Check { image, latest } => {
            let img = resolve(image, latest, &rep)?;
            println!("{}: {}\nsha256 {}", img.path.display(), img.describe(), img.sha256);
            if let Flavor::Discfw { .. } = img.flavor {
                println!("update over USB serial: {}", if img.has_discflash { "yes" } else { "no (no /usr/sbin/discflash)" });
            }
            Ok(())
        }
        Cmd::Install { image, latest, no_skip, yes } => {
            let img = resolve(image, latest, &rep)?;
            if img.flavor == Flavor::Stock {
                eprintln!("this is FiiO's stock rootfs");
            }
            full_write(&img, !no_skip, yes, &rep)
        }
        Cmd::RestoreStock { zip, yes } => {
            let path = stock::image(zip.as_deref(), &rep)?;
            let img = image::open(&path)?;
            full_write(&img, true, yes, &rep)
        }
        Cmd::Update { image, latest, port, yes } => {
            let img = resolve(image, latest, &rep)?;
            eprintln!("image: {} ({})", img.path.display(), img.describe());
            confirm("Copies the image to the player, restarts it into the image once, then writes the NAND blocks that differ.", yes)?;
            let summary = update::update(&img, port.as_deref(), &rep)?;
            eprintln!("{summary}\nThe player now runs the new image; it boots it from the NAND from now on.");
            Ok(())
        }
        Cmd::Probe { dump } => {
            let out = session::run(Job::Probe, &rep)?;
            println!("{}", out.summary);
            if let Some(p) = dump {
                let text: String = out.status.iter().enumerate().map(|(i, w)| format!("{i} {w:#010x}\n")).collect();
                std::fs::write(&p, text)?;
                eprintln!("status words saved to {}", p.display());
            }
            eprintln!("Nothing was written. {AFTER_FULL_WRITE}");
            Ok(())
        }
        Cmd::Attach { dump } => {
            let s = session::attach(&rep)?;
            println!("{}", session::status_lines(&s));
            if let Some(p) = dump {
                let text: String = s.iter().enumerate().map(|(i, w)| format!("{i} {w:#010x}\n")).collect();
                std::fs::write(&p, text)?;
            }
            Ok(())
        }
        Cmd::Udev { install } => udev_cmd(install),
        #[cfg(feature = "gui")]
        Cmd::Gui { image } => {
            crate::gui::run(image);
            Ok(())
        }
        #[cfg(windows)]
        Cmd::BindWinusb => discfw_flasher_core::platform::winusb::bind().map(|msg| println!("{msg}")),
    }
}

fn udev_cmd(install: bool) -> Result<(), Error> {
    if !cfg!(target_os = "linux") {
        println!("udev rules are only needed on Linux");
        return Ok(());
    }
    if !install {
        println!("{}", udev::RULE);
        println!("state: {:?}\ninstall with:\n{}", udev::state(), udev::install_command());
        return Ok(());
    }
    if udev::is_root() {
        udev::install_as_root()?;
    } else if udev::has_pkexec() {
        udev::install_with_pkexec()?;
    } else {
        return Err(Error::Io(std::io::Error::other(format!("run as root, or:\n{}", udev::install_command()))));
    }
    println!("installed {}", Path::new(udev::RULE_PATH).display());
    Ok(())
}
