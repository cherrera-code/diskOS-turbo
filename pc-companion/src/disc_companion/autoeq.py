"""AutoEQ preset management and Kefine Klean SV 4.4mm deployment for diskOS-turbo."""

from __future__ import annotations

import shlex
import shutil
import subprocess
from collections.abc import Callable
from pathlib import Path
from typing import Literal

from .ingest import default_disc_sh_path
from .models import AutoEqPreset, AutoEqResult, DeviceTarget

KLEAN_SV_PRESETS: tuple[AutoEqPreset, ...] = (
    AutoEqPreset(
        name="Klean SV - Warm Sub-Bass",
        description="Kefine Klean SV (Silver nozzle, 4.4mm): warm sub-bass lift & 6 kHz treble tame",
        preamp_db=-3.0,
        filters=(
            "Filter 1: ON LSC Fc 65 Hz Gain 2.5 dB Q 0.71",
            "Filter 2: ON PK Fc 160 Hz Gain 1.0 dB Q 1.0",
            "Filter 3: ON PK Fc 3200 Hz Gain -1.5 dB Q 2.2",
            "Filter 4: ON PK Fc 6200 Hz Gain -2.5 dB Q 3.0",
            "Filter 5: ON HSC Fc 9500 Hz Gain -1.5 dB Q 0.71",
        ),
    ),
    AutoEqPreset(
        name="Klean SV - JM-1 Reference",
        description="Kefine Klean SV (Silver nozzle, 4.4mm): JM-1 / Harman-aligned reference target",
        preamp_db=-2.0,
        filters=(
            "Filter 1: ON LSC Fc 35 Hz Gain 1.2 dB Q 0.71",
            "Filter 2: ON PK Fc 210 Hz Gain -0.8 dB Q 1.2",
            "Filter 3: ON PK Fc 1800 Hz Gain 0.8 dB Q 1.4",
            "Filter 4: ON PK Fc 3000 Hz Gain -1.2 dB Q 2.4",
            "Filter 5: ON PK Fc 5800 Hz Gain -2.0 dB Q 3.2",
            "Filter 6: ON PK Fc 11000 Hz Gain 1.0 dB Q 2.0",
        ),
    ),
    AutoEqPreset(
        name="Klean SV - Flat",
        description="Kefine Klean SV (Silver nozzle, 4.4mm): neutral 0 dB reference",
        preamp_db=0.0,
        filters=("Filter 1: ON PK Fc 1000 Hz Gain 0.0 dB Q 1.0",),
    ),
)

EQ_OUTPUT_KEYS: dict[str, str] = {
    "jack44": "eq.jack44",
    "jack35": "eq.jack35",
    "bt": "eq.bt",
    "usb": "eq.usb",
}


def format_apo_preset(preset: AutoEqPreset) -> str:
    """Render an EqualizerAPO-compatible text preset accepted by libdisc eq_parse()."""
    lines = [
        f"# {preset.description}" if preset.description else f"# {preset.name}",
        f"Preamp: {preset.preamp_db:g} dB",
        *preset.filters,
    ]
    return "\n".join(lines) + "\n"


def load_custom_preset(custom_path: Path) -> tuple[str, str]:
    """Validate and return (preset_name, text) for a user-supplied EqualizerAPO .txt file."""
    path = Path(custom_path)
    if not path.is_file():
        raise FileNotFoundError(f"Custom AutoEQ file not found: {path}")
    text = path.read_text(encoding="utf-8")
    if "Filter " not in text and "Preamp:" not in text:
        raise ValueError(f"Invalid EqualizerAPO preset file: {path}")
    name = path.stem.removesuffix(" ParametricEQ").strip()
    if not name or len(name) >= 60 or "/" in name or "\\" in name:
        raise ValueError(f"Invalid preset name derived from filename: {path.name}")
    if not text.endswith("\n"):
        text += "\n"
    return name, text


def _run_usb_cmd(
    disc_sh_path: Path,
    cmd: str,
    runner: Callable[..., subprocess.CompletedProcess[str]],
) -> None:
    proc = runner([str(disc_sh_path), cmd], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"disc-sh command failed ({proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}")


def _run_ssh_cmd(
    ssh_exe: str,
    target: DeviceTarget,
    cmd: str,
    runner: Callable[..., subprocess.CompletedProcess[str]],
) -> None:
    proc = runner(
        [ssh_exe, f"{target.ssh_user}@{target.host}", cmd],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"ssh command failed ({proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}")


def deploy_autoeq(
    target: DeviceTarget | None = None,
    transport: Literal["usb", "sftp", "dry-run"] = "dry-run",
    output: Literal["jack44", "jack35", "bt", "usb"] = "jack44",
    activate: str | None = None,
    custom_file: Path | None = None,
    apply_baseline: bool = False,
    gain: Literal["iem", "low", "high"] | None = None,
    stage_dir: Path | None = None,
    disc_sh_path: Path | None = None,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> AutoEqResult:
    """Push Kefine Klean SV (and optional custom) EqualizerAPO presets to /usr/data/discfw/eq/."""
    tgt = target or DeviceTarget()
    eq_dir = f"{tgt.remote_data_dir.rstrip('/')}/eq"

    presets_to_push: list[tuple[str, str]] = [
        (preset.name, format_apo_preset(preset)) for preset in KLEAN_SV_PRESETS
    ]
    if custom_file is not None:
        presets_to_push.append(load_custom_preset(custom_file))

    preset_names = [name for name, _ in presets_to_push]
    if activate is not None and activate not in preset_names:
        raise ValueError(f"Unknown preset to activate {activate!r}; available: {preset_names}")

    baseline_cmds: list[str] = []
    if apply_baseline:
        baseline_cmds.append("discfw set audio.dre 0")
        baseline_cmds.append("discfw set play.replaygain auto")
        if gain is not None:
            baseline_cmds.append(f"discfw set audio.gain {gain}")
    elif gain is not None:
        baseline_cmds.append(f"discfw set audio.gain {gain}")

    activated_id: str | None = None
    if activate is not None:
        activated_id = f"my:{activate}"
        eq_key = EQ_OUTPUT_KEYS[output]
        baseline_cmds.append(f"discfw set {eq_key} {shlex.quote(activated_id)}")

    if transport == "dry-run":
        return AutoEqResult(
            presets_pushed=preset_names,
            output=output,
            activated_preset=activated_id,
            baseline_commands=baseline_cmds,
            transport=transport,
        )

    import tempfile

    tmp_ctx = tempfile.TemporaryDirectory() if stage_dir is None else None
    try:
        local_dir = Path(tmp_ctx.name) if tmp_ctx is not None else Path(stage_dir)
        local_dir.mkdir(parents=True, exist_ok=True)
        local_files: list[tuple[Path, str]] = []
        for name, content in presets_to_push:
            local_path = local_dir / f"{name}.txt"
            local_path.write_text(content, encoding="utf-8")
            local_files.append((local_path, f"{eq_dir}/{name}.txt"))

        if transport == "usb":
            sh_path = disc_sh_path or default_disc_sh_path()
            if not sh_path.exists():
                raise FileNotFoundError(f"disc-sh not found at {sh_path}")
            _run_usb_cmd(sh_path, f"mkdir -p {shlex.quote(eq_dir)}", runner)
            for local_path, remote_path in local_files:
                proc = runner(
                    [str(sh_path), "--push", str(local_path), remote_path],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if proc.returncode != 0:
                    raise RuntimeError(f"disc-sh --push failed for {local_path.name}: {proc.stderr.strip()}")
            for cmd in baseline_cmds:
                _run_usb_cmd(sh_path, cmd, runner)
        elif transport == "sftp":
            ssh_exe = which_fn("ssh") or "ssh"
            scp_exe = which_fn("scp") or "scp"
            _run_ssh_cmd(ssh_exe, tgt, f"mkdir -p {shlex.quote(eq_dir)}", runner)
            for local_path, remote_path in local_files:
                proc = runner(
                    [scp_exe, str(local_path), f"{tgt.ssh_user}@{tgt.host}:{remote_path}"],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if proc.returncode != 0:
                    raise RuntimeError(f"scp failed for {local_path.name}: {proc.stderr.strip()}")
            for cmd in baseline_cmds:
                _run_ssh_cmd(ssh_exe, tgt, cmd, runner)
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()

    return AutoEqResult(
        presets_pushed=preset_names,
        output=output,
        activated_preset=activated_id,
        baseline_commands=baseline_cmds,
        transport=transport,
    )
