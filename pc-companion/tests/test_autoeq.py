"""Unit tests for Kefine Klean SV AutoEQ preset formatting and deployment."""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

from disc_companion.autoeq import KLEAN_SV_PRESETS, deploy_autoeq, format_apo_preset
from disc_companion.models import DeviceTarget


def test_klean_sv_presets_format_valid_apo():
    assert len(KLEAN_SV_PRESETS) == 3
    names = [p.name for p in KLEAN_SV_PRESETS]
    assert names == [
        "Klean SV - Warm Sub-Bass",
        "Klean SV - JM-1 Reference",
        "Klean SV - Flat",
    ]
    for p in KLEAN_SV_PRESETS:
        text = format_apo_preset(p)
        assert f"Preamp: {p.preamp_db:g} dB" in text
        assert "Filter 1: ON " in text


def test_autoeq_dry_run_with_baseline_and_activation():
    res = deploy_autoeq(
        transport="dry-run",
        output="jack44",
        activate="Klean SV - JM-1 Reference",
        apply_baseline=True,
        gain="iem",
    )
    assert res.presets_pushed == [
        "Klean SV - Warm Sub-Bass",
        "Klean SV - JM-1 Reference",
        "Klean SV - Flat",
    ]
    assert res.activated_preset == "my:Klean SV - JM-1 Reference"
    assert res.baseline_commands == [
        "discfw set audio.dre 0",
        "discfw set play.replaygain auto",
        "discfw set audio.gain iem",
        "discfw set eq.jack44 'my:Klean SV - JM-1 Reference'",
    ]


def test_autoeq_unknown_activate_raises():
    with pytest.raises(ValueError, match="Unknown preset"):
        deploy_autoeq(transport="dry-run", activate="Nonexistent Preset")


def test_autoeq_usb_and_sftp_mocked(tmp_path: Path):
    custom = tmp_path / "My Custom ParametricEQ.txt"
    custom.write_text("Preamp: -1.5 dB\nFilter 1: ON PK Fc 250 Hz Gain -1.5 dB Q 1.2\n", encoding="utf-8")
    fake_sh = tmp_path / "disc-sh"
    fake_sh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")

    seen: list[list[str]] = []

    def fake_run(cmd, **_kwargs):
        seen.append(list(cmd))
        return subprocess.CompletedProcess(cmd, 0, stdout="ok", stderr="")

    res_usb = deploy_autoeq(
        transport="usb",
        output="jack44",
        activate="My Custom",
        custom_file=custom,
        apply_baseline=True,
        disc_sh_path=fake_sh,
        runner=fake_run,
    )
    assert len(res_usb.presets_pushed) == 4
    assert sum(1 for c in seen if "--push" in c) == 4
    assert any("discfw set audio.dre 0" in c[-1] for c in seen)
    assert any("discfw set eq.jack44 'my:My Custom'" in c[-1] for c in seen)

    seen.clear()
    res_sftp = deploy_autoeq(
        target=DeviceTarget(host="10.0.0.41"),
        transport="sftp",
        output="jack35",
        activate="Klean SV - Flat",
        runner=fake_run,
        which_fn=lambda n: f"/usr/bin/{n}",
    )
    assert res_sftp.activated_preset == "my:Klean SV - Flat"
    assert sum(1 for c in seen if c[0] == "/usr/bin/scp") == 3
