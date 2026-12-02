//! A full write (or a read-only probe) over mask-ROM: SPL, our writer, stepwise until it reports done.

use std::time::{Duration, Instant};

use super::plan::{BASE_V257, Plan};
use super::proto::*;
use super::usb::{self, MaskRom};
use crate::image::{Image, hex};
use crate::platform::{lock, power};
use crate::{Error, Reporter, Result};

pub const SPL: &[u8] = include_bytes!("../../payload/spl.bin");
pub const WRITER: &[u8] = include_bytes!("../../payload/writer.bin");
const SPL_LOAD: u32 = 0xb240_1000;
const SPL_EXEC: u32 = 0xb240_1800;
const SPL_DIAG: u32 = 0xb240_17c0;
const SPL_DIAG_MAGIC: u32 = 0xd1a6_c0de;
const STEP_TIMEOUT: Duration = Duration::from_secs(180);
const BLOCKS_PER_STEP: u32 = 4;
const MIB_PER_STEP: u32 = 1;

pub enum Job<'a> {
    Write { image: &'a Image, skip_same: bool },
    Probe,
}

pub struct Outcome {
    pub summary: String,
    pub status: Vec<u32>,
}

fn words(b: &[u8]) -> Vec<u32> {
    b.as_chunks::<4>().0.iter().map(|c| u32::from_le_bytes(*c)).collect()
}

fn sha_at(s: &[u32], at: usize) -> String {
    hex(&s[at..at + 8].iter().flat_map(|w| w.to_le_bytes()).collect::<Vec<_>>())
}

/// Waits until exactly one Disc is in mask-ROM mode.
pub fn wait_for_device(rep: &Reporter, timeout: Duration) -> Result<nusb::DeviceInfo> {
    let end = Instant::now() + timeout;
    let mut said = false;
    loop {
        let mut devs = usb::devices();
        match devs.len() {
            1 => return Ok(devs.remove(0)),
            0 => {}
            n => return Err(Error::Usb(format!("{n} devices in mask-ROM mode; connect only one Disc"))),
        }
        if !said {
            rep.stage("Waiting for the Disc in mask-ROM mode");
            rep.log(crate::MASKROM_HOWTO);
            said = true;
        }
        if Instant::now() > end {
            return Err(Error::Usb("no Disc in mask-ROM mode".into()));
        }
        rep.check()?;
        std::thread::sleep(Duration::from_millis(300));
    }
}

fn boot_spl(rom: &mut MaskRom, rep: &Reporter) -> Result<()> {
    rep.stage("Starting the Disc's RAM");
    rom.write(SPL_LOAD, SPL, |_| {})?;
    match rom.read(SPL_LOAD, SPL.len()) {
        Ok(b) if b != SPL => return Err(Error::Usb("the DRAM loader reads back different; try another cable or port".into())),
        Ok(_) => {}
        Err(e) => rep.log(format!("cannot read back the DRAM loader from TCSM ({e}); starting it anyway")),
    }
    rom.start1(SPL_EXEC)?;
    let start = Instant::now();
    rom.cpu_info(Duration::from_secs(15)).map_err(|e| Error::Usb(format!("the Disc did not come back after DRAM init: {e}")))?;
    let d = match rom.read(SPL_DIAG, 20) {
        Ok(b) => words(&b),
        Err(e) => {
            rep.log(format!("DRAM init: diagnostics unreadable ({e})"));
            return Ok(());
        }
    };
    if d[0] == SPL_DIAG_MAGIC {
        rep.log(format!("DRAM init: stage {}, failures {} (first {} status {:#x}), {} ms", d[1], d[4], d[2], d[3], start.elapsed().as_millis()));
        if d[4] != 0 {
            return Err(Error::Device { msg: format!("DRAM init failed (step {}, status {:#x})", d[2], d[3]), written: false });
        }
    } else {
        rep.log(format!("DRAM init: no diagnostics record ({:#010x})", d[0]));
    }
    Ok(())
}

fn upload(rom: &mut MaskRom, addr: u32, data: &[u8], what: &str, rep: &Reporter) -> Result<()> {
    let start = Instant::now();
    let total = data.len() as u64;
    rom.write(addr, data, |n| rep.progress(n as u64, total))?;
    let s = start.elapsed().as_secs_f64().max(0.001);
    rep.log(format!("{what}: {} bytes in {s:.1} s ({:.2} MB/s)", data.len(), data.len() as f64 / s / 1e6));
    Ok(())
}

fn stage_name(state: u32) -> &'static str {
    match state {
        ST_GATE => "Checking the stock V2.57 base",
        ST_IMAGE => "Checking the uploaded image",
        ST_SCAN => "Scanning for bad blocks",
        ST_WRITE => "Writing the rootfs",
        ST_FINAL => "Verifying the rootfs",
        _ => "Working",
    }
}

pub fn run(job: Job, rep: &Reporter) -> Result<Outcome> {
    let _lock = lock::acquire()?;
    let (plan, image_data) = match &job {
        Job::Write { image, skip_same } => {
            let data = image.load_blocks()?;
            let sha: [u8; 32] = <sha2::Sha256 as sha2::Digest>::digest(&data).into();
            let plan = Plan {
                command: CMD_WRITE,
                nblocks: image.blocks(),
                flags: if *skip_same { FLAG_SKIP_SAME } else { 0 },
                blocks_per_step: BLOCKS_PER_STEP,
                mib_per_step: MIB_PER_STEP,
                image_sha: sha,
            };
            (plan, Some(data))
        }
        Job::Probe => (
            Plan { command: CMD_PROBE, nblocks: 0, flags: 0, blocks_per_step: 1, mib_per_step: MIB_PER_STEP, image_sha: [0; 32] },
            None,
        ),
    };
    let info = wait_for_device(rep, Duration::from_secs(24 * 3600))?;
    rep.log(usb::describe(&info));
    let _awake = power::keep_awake();
    let mut rom = MaskRom::open(&info)?;
    let cpu = rom.cpu_info(Duration::from_secs(2))?;
    if !cpu.starts_with("X2000") {
        return Err(Error::Usb(format!("the device reports CPU {cpu:?}, not X2000; power the Disc off and start mask-ROM mode again")));
    }
    boot_spl(&mut rom, rep)?;
    rep.stage("Loading the writer");
    rom.write(WR_STATUS, &vec![0u8; WR_CLEAR_LEN as usize], |_| {})?;
    rom.write_verified(WR_LOAD, WRITER)?;
    rom.write_verified(WR_PLAN, &plan.bytes())?;
    rom.flush_caches()?;

    let t0 = Instant::now();
    let mut uploaded = false;
    let mut last_state = u32::MAX;
    let mut phase_start = Instant::now();
    let status = loop {
        rep.check()?;
        let s = words(&rom.read(WR_STATUS, 256)?);
        let state = s[S_STATE];
        if state != last_state {
            if last_state != u32::MAX && last_state != ST_NEW {
                rep.log(format!("{}: {:.1} s", stage_name(last_state), phase_start.elapsed().as_secs_f64()));
            }
            phase_start = Instant::now();
            last_state = state;
            if state != ST_DONE && state != ST_FAILED && state != ST_NEW {
                rep.stage(stage_name(state));
            }
        }
        match state {
            ST_DONE | ST_FAILED => break s,
            ST_IMAGE if !uploaded => {
                let data = image_data.as_ref().expect("write job");
                rep.stage("Uploading the image");
                upload(&mut rom, WR_IMAGE, data, "image upload", rep)?;
                uploaded = true;
                rep.stage(stage_name(ST_IMAGE));
            }
            ST_GATE => rep.progress(s[S_HASHED] as u64, BASE_V257.iter().map(|b| b.len as u64).sum()),
            ST_IMAGE | ST_FINAL => rep.progress(s[S_HASHED] as u64, s[S_TOTAL].max(1) as u64),
            ST_WRITE => {
                rep.commit();
                rep.progress(s[S_DONE] as u64, plan.nblocks as u64);
            }
            _ => {}
        }
        rom.start1(WR_LOAD)?;
        let took = rom.wait_ready(STEP_TIMEOUT).map_err(|e| Error::Device {
            msg: format!("{e}; the writer did not return. Unplug USB and hold Power about 6 s to reset the Disc"),
            written: rep_written(state),
        })?;
        if plan.command == CMD_PROBE || took > Duration::from_secs(3) {
            rep.log(format!("step {}: {}, {} ms", s[S_STEPS] + 1, stage_name(state), took.as_millis()));
        }
    };
    let full = if plan.command == CMD_PROBE { words(&rom.read(WR_STATUS, WR_STATUS_LEN as usize)?) } else { status.clone() };
    rep.log(format!("writer: {} steps in {:.1} s", status[S_STEPS], t0.elapsed().as_secs_f64()));
    if status[S_STATE] == ST_FAILED {
        return Err(Error::Device { msg: error_text(status[S_ERROR], status[S_DETAIL]), written: status[S_ERASED] != 0 });
    }
    let summary = match &job {
        Job::Write { image, .. } => {
            let final_sha = sha_at(&status, S_FINAL_SHA);
            let want = hex(&plan.image_sha);
            if final_sha != want {
                return Err(Error::Device { msg: format!("read-back sha256 {final_sha}, expected {want}"), written: true });
            }
            format!(
                "{}: {} blocks written, {} unchanged, {} retried, {} bad blocks skipped; read back and verified",
                image.describe(),
                status[S_WRITTEN],
                status[S_SKIPPED],
                status[S_RETRIED],
                status[S_NBAD]
            )
        }
        Job::Probe => probe_report(&full),
    };
    Ok(Outcome { summary, status: full })
}

/// Reads the status block a writer left in the Disc's RAM, without loading or running anything.
pub fn attach(rep: &Reporter) -> Result<Vec<u32>> {
    let _lock = lock::acquire()?;
    let info = wait_for_device(rep, Duration::from_secs(5))?;
    rep.log(usb::describe(&info));
    let mut rom = MaskRom::open(&info)?;
    let cpu = rom.cpu_info(Duration::from_secs(2)).map_err(|e| Error::Usb(format!("{e}: the writer may still be running")))?;
    rep.log(format!("CPU info {cpu:?}"));
    Ok(words(&rom.read(WR_STATUS, WR_STATUS_LEN as usize)?))
}

pub fn status_lines(s: &[u32]) -> String {
    let w = |i: usize| s[i];
    format!(
        "magic {:#010x} state {} error {} detail {:#x} steps {} erased {} hashed {} total {}\n{}",
        w(S_MAGIC),
        w(S_STATE),
        w(S_ERROR),
        w(S_DETAIL),
        w(S_STEPS),
        w(S_ERASED),
        w(S_HASHED),
        w(S_TOTAL),
        probe_report(s)
    )
}

fn rep_written(state: u32) -> bool {
    state >= ST_WRITE
}

pub fn probe_report(s: &[u32]) -> String {
    let mut r = String::new();
    let nand = match s[S_NAND_ID] {
        0x0b12 => "XTX XT26G02C",
        0xc892 => "GigaDevice GD5F2GM7",
        _ => "unknown",
    };
    r += &format!("NAND {:04x} ({nand}), A0 {:#04x}, B0 {:#04x}\n", s[S_NAND_ID], s[S_A0], s[S_B0]);
    r += &format!(
        "CP0 Config0 {:#010x} (kseg0 cache mode {}), ROM's CP0 Status {:#010x} (IE {}), CPCCR {:#010x}, CPAPCR {:#010x}, CPMPCR {:#010x}\n",
        s[S_CONFIG0],
        s[S_CONFIG0] & 7,
        s[S_CP0_STATUS],
        s[S_CP0_STATUS] & 1,
        s[S_CPCCR],
        s[S_CPAPCR],
        s[S_CPMPCR]
    );
    for (i, (name, base)) in ["main kernel", "recovery kernel", "recovery rootfs"].iter().zip(BASE_V257.iter()).enumerate() {
        let w = S_BASE + i * 10;
        let sha = sha_at(s, w + 2);
        let ok = s[w] == base.len && sha == base.sha256;
        r += &format!("{name}: {} bytes, {} bad blocks, sha256 {sha} {}\n", s[w], s[w + 1], if ok { "= V2.57" } else { "!= V2.57" });
    }
    let nbad = s[S_NBAD] as usize;
    let bad: Vec<String> = s[S_BAD..S_BAD + nbad.min(MAX_BAD as usize)].iter().map(|b| format!("{b} (mtd2 {})", b - MTD2_FIRST)).collect();
    r += &format!("mtd2 bad blocks (OOB bytes 0-1 of page 0, ECC off): {nbad}: {}\n", bad.join(", "));
    let odd = |base: usize, label: &str| -> String {
        let list: Vec<String> = (0..MTD2_BLOCKS as usize)
            .filter(|&i| s[base + i] & 0xffff != 0xffff)
            .map(|i| format!("{} ({:08x})", i, s[base + i]))
            .collect();
        format!("{label}: {} block(s) with OOB bytes 0-1 != ffff: {}\n", list.len(), list.join(", "))
    };
    r += &odd(S_OOB_P0, "page 0, ECC off");
    r += &odd(S_OOB_P1, "page 1, ECC off");
    r += &odd(S_OOB_P0_ECC, "page 0, ECC on");
    let names = ["init", "gate", "image", "scan", "write", "final", "done", "failed"];
    let cyc: Vec<String> = names
        .iter()
        .enumerate()
        .filter_map(|(i, n)| {
            let v = s[S_CYCLES + i * 2] as u64 | (s[S_CYCLES + i * 2 + 1] as u64) << 32;
            (v != 0).then(|| format!("{n} {v}"))
        })
        .collect();
    if !cyc.is_empty() {
        r += &format!("CP0 Count per phase: {}\n", cyc.join(", "));
    }
    r
}
