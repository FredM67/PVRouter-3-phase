"""The analysis on synthetic recordings (3-phase spacing, default burst pattern)."""

import math
import re

import numpy as np
import pytest

from ct_recorder import analyse
from ct_recorder.analyse import AnalysisError, burst_energy_errors, find_bursts, fit_reference, search_filter
from ct_recorder.firmware_path import firmware_current
from ct_recorder.recording import read_recording
from ct_recorder.synthetic import make_recording

SECONDS = 60.0


def rms(errors):
    return float(np.sqrt(np.mean(np.square(errors))))


def raw_current(rec):
    return firmware_current(rec.v_raw, rec.i_raw, state=rec.initial_state)


@pytest.fixture(scope="module")
def highpass(tmp_path_factory):
    """A CT with a 15 ms high-pass, filter off, and the filter the search finds for it."""
    path = make_recording(tmp_path_factory.mktemp("hp") / "off.ctr", seconds=SECONDS, tau_s=0.015)
    rec = read_recording(path)
    return path, rec, search_filter(rec)


def test_finds_filter_for_highpass_ct(highpass):
    _, rec, (alpha, gain, ct_tau_ms) = highpass
    off = burst_energy_errors(rec, raw_current(rec))
    on = burst_energy_errors(rec, firmware_current(rec.v_raw, rec.i_raw, alpha, gain, state=rec.initial_state))
    assert len(off) == len(on) >= 8
    assert gain > 0
    assert rms(on) < 0.5 * rms(off)
    assert abs(ct_tau_ms - 15.0) < 0.2 * 15.0


def test_no_filter_for_ideal_ct(tmp_path, capsys):
    path = make_recording(tmp_path / "ideal.ctr", seconds=SECONDS, tau_s=None)
    plots = tmp_path / "plots"
    assert analyse.main([str(path), "--plots", str(plots)]) == 0
    out = capsys.readouterr().out
    assert "no filter needed" in out
    assert "warning" not in out.lower()
    assert (plots / "switch_on.png").stat().st_size > 0 and (plots / "switch_off.png").stat().st_size > 0


def test_compare_reports_improvement(highpass, tmp_path, capsys):
    path_off, rec_off, (alpha, gain, _) = highpass
    path_on = make_recording(tmp_path / "on.ctr", seconds=SECONDS, tau_s=0.015, ct_filter=(alpha, gain))
    rec_on = read_recording(path_on)
    assert rec_on.filter_on.all()
    rms_off = rms(burst_energy_errors(rec_off, rec_off.i_out))
    rms_on = rms(burst_energy_errors(rec_on, rec_on.i_out))
    assert rms_on < 0.5 * rms_off
    assert analyse.main([str(path_off), "--compare", str(path_on)]) == 0
    out = capsys.readouterr().out
    assert f"{100 * rms_off:.3f} %" in out
    assert f"{100 * rms_on:.3f} %" in out
    assert "inline constexpr float lpf_gain{" in out and "inline constexpr float alpha{" in out


def test_skips_startup(tmp_path):
    """The first 5 s sit 250 counts higher: V clips at 1023 and the DC removal lags behind.

    50-cycle bursts every 3 s, so that steady ON cycles fall inside the step (the default pattern has none in the
    first 7 s). Without the skip, k moves by 0.3 %: the brief's 0.5 % would not see it, hence 0.1 %.
    """
    pattern = ((50, 100),)
    clean = read_recording(make_recording(tmp_path / "clean.ctr", seconds=30.0, tau_s=0.015, pattern=pattern))
    stepped = read_recording(
        make_recording(tmp_path / "step.ctr", seconds=30.0, tau_s=0.015, pattern=pattern, dc_step=250)
    )
    assert (stepped.v_raw[:100] == 1023).any()
    assert stepped.load_on[: int(5.0 / 624e-6)].any()  # the sketch still switches during the step
    k_clean, shift_clean = fit_reference(clean)
    k_stepped, shift_stepped = fit_reference(stepped)
    assert abs(k_stepped / k_clean - 1) < 0.001
    assert abs(shift_stepped - shift_clean) < 0.01


def test_bursts_with_overrun_excluded(tmp_path, capsys):
    clean = read_recording(make_recording(tmp_path / "clean.ctr", seconds=SECONDS, tau_s=0.015))
    path = make_recording(tmp_path / "gap.ctr", seconds=SECONDS, tau_s=0.015, overrun_at=(30.0,), uptime_s=60)
    rec = read_recording(path)
    assert rec.overrun.sum() == 1
    excluded = [b for b in find_bursts(rec) if b.excluded == "overrun"]
    assert len(excluded) == 1
    gap = int(np.flatnonzero(rec.overrun)[0])
    assert excluded[0].flag_on <= gap <= excluded[0].flag_next
    assert len(burst_energy_errors(rec, rec.i_out)) == len(burst_energy_errors(clean, clean.i_out)) - 1
    assert analyse.main([str(path)]) == 0
    out = capsys.readouterr().out
    assert f"burst {excluded[0].number} " in out and "overrun" in out
    assert "warning: recorded 60 s after power-up" in out  # the DC removal may not have settled


def test_refuses_without_load_current(tmp_path, capsys):
    path = make_recording(tmp_path / "noload.ctr", seconds=30.0, tau_s=None, i_amplitude=0)
    with pytest.raises(AnalysisError, match="no load current"):
        fit_reference(read_recording(path))
    assert analyse.main([str(path)]) != 0
    assert "no load current" in capsys.readouterr().err


def test_warns_when_tail_not_settled(tmp_path, capsys):
    path = make_recording(tmp_path / "slow.ctr", seconds=SECONDS, tau_s=2.0)
    rec = read_recording(path)
    assert rec.header["pattern"] == "5,150,10,150,25,150,50,150"
    assert analyse.main([str(path)]) == 0
    out = capsys.readouterr().out
    warnings = [line for line in out.splitlines() if line.lower().startswith("warning") and "tail" in line]
    assert len(warnings) == 1
    used = [b.number for b in find_bursts(rec) if not b.excluded]
    listed = re.search(r"bursts ([0-9, ]+)", warnings[0]).group(1)
    assert used and set(used) <= {int(x) for x in listed.replace(",", " ").split()}


def test_no_filter_at_single_phase_spacing_with_phase(tmp_path, capsys):
    """312 us, CT2 converted 208 us after V, 2 deg more from the divider and the CT: 1.02 samples of shift.

    The shift's bounds are times, not samples: the fit is not clamped, no warning, no filter needed.
    """
    path = make_recording(
        tmp_path / "ct2.ctr", seconds=40.0, spacing_us=312, tau_s=None, i_delay_us=208, i_phase_deg=2.0
    )
    rec = read_recording(path)
    expected = (208e-6 + 2.0 / 360 / 50) / 312e-6
    _, shift = fit_reference(rec)
    assert expected > 1.0 and abs(shift - expected) < 0.02
    assert analyse.main([str(path)]) == 0
    out = capsys.readouterr().out
    assert "no filter needed" in out
    assert "warning" not in out.lower()


def test_unbounded_tail_says_settling_cannot_be_confirmed(tmp_path):
    """A slow CT: its time constant has no upper bound at 10 bits. The OFF periods (3 s) cover the lower bound:
    a note that the settling cannot be confirmed, not "use longer OFF periods"; a lower bound beyond them warns."""
    rec = read_recording(make_recording(tmp_path / "slow.ctr", seconds=30.0, tau_s=None))
    ctx = analyse._context(rec)
    ctx._tail = (20.0, 0.8, math.inf, -13.0, 1.0)  # tau, tau_low, tau_high (unbounded), C, its standard error
    lines = []
    analyse._tail_lines(rec, lines)
    assert not any(line.startswith("warning") for line in lines)
    note = [line for line in lines if line.startswith("note:")]
    assert len(note) == 1 and "cannot be confirmed at 10 bits" in note[0] and "800.0 ms or more" in note[0]
    assert "longer OFF" not in note[0]
    ctx._tail = (20.0, 2.0, math.inf, -13.0, 1.0)
    lines = []
    analyse._tail_lines(rec, lines)
    warnings = [line for line in lines if line.startswith("warning")]
    assert len(warnings) == 1 and "not settled" in warnings[0] and "use longer OFF periods" in warnings[0]


def test_refuses_a_current_not_proportional_to_the_voltage(tmp_path, capsys):
    """The load on another phase: the current 120 deg from V. An ideal CT, so nothing else to blame: no filter
    may come out of it."""
    path = make_recording(tmp_path / "phase.ctr", seconds=SECONDS, tau_s=None, i_phase_deg=120.0)
    with pytest.raises(AnalysisError, match="current not proportional to the voltage"):
        fit_reference(read_recording(path))
    assert analyse.main([str(path)]) != 0
    captured = capsys.readouterr()
    assert "not resistive, or on another phase" in captured.err
    assert "filter needed" not in captured.out and "lpf_gain" not in captured.out


def test_thermostat_cut_out_bursts_excluded(tmp_path, capsys):
    """The heater's thermostat cuts out at 50 s of 90 s: the sketch still switches, no current flows. The bursts
    without current are left out and listed; the filter and the CT time constant come from the others."""
    path = make_recording(tmp_path / "cut.ctr", seconds=90.0, tau_s=0.015, current_off_s=50.0)
    rec = read_recording(path)
    bursts = find_bursts(rec)
    cut = [b for b in bursts if b.excluded == "no current (thermostat?)"]
    dt = 624e-6
    assert cut and all(b.flag_off * dt > 50.0 for b in cut)  # their ON cycles reach past the cut-out
    assert all(b.flag_off * dt < 50.0 for b in bursts if b.used)
    alpha, gain, tau_ms = search_filter(rec)
    assert gain > 0 and abs(tau_ms - 15.0) < 0.2 * 15.0
    assert analyse.main([str(path)]) == 0
    out = capsys.readouterr().out
    assert "filter needed" in out
    for b in cut:
        assert f"burst {b.number} " in out
    assert "no current (thermostat?)" in out


def test_refuses_when_too_few_bursts_carry_current(tmp_path):
    """The thermostat cuts out at 24 s: three bursts with current are left after the start-up, too few to judge
    a filter."""
    path = make_recording(tmp_path / "cut.ctr", seconds=60.0, tau_s=0.015, current_off_s=24.0)
    with pytest.raises(AnalysisError, match="too few bursts"):
        fit_reference(read_recording(path))


def test_shift_at_limit_with_a_small_residual_warns_without_refusing(tmp_path, capsys):
    """38 deg more than the conversion order (40 deg in all): the shift sits at its 2 ms (36 deg) limit, the fit
    still leaves well under 15 % of the current. A warning, not a refusal."""
    path = make_recording(tmp_path / "ph38.ctr", seconds=SECONDS, tau_s=None, i_phase_deg=38.0)
    assert analyse.main([str(path)]) == 0
    assert "warning: the shift sits at its limit" in capsys.readouterr().out


def test_fast_ct_on_single_phase_ct2_is_not_refused(tmp_path):
    """312 us, CT2 208 us after V, 2 deg, a 15 ms CT: a shift of about 1 ms, the current proportional."""
    path = make_recording(
        tmp_path / "ct2.ctr", seconds=40.0, spacing_us=312, tau_s=0.015, i_delay_us=208, i_phase_deg=2.0
    )
    _, shift = fit_reference(read_recording(path))
    assert 0.9e-3 < shift * 312e-6 < analyse.SHIFT_MAX_S


@pytest.mark.parametrize("tau_s", [0.005, 0.006])
@pytest.mark.parametrize(
    "layout",
    [dict(spacing_us=624, i_delay_us=104), dict(spacing_us=312, i_delay_us=208, i_phase_deg=2.0)],
    ids=["three_phase_I1", "single_phase_CT2"],
)
def test_fast_ct_is_not_refused_and_the_filter_is_found(tmp_path, tau_s, layout):
    """A 5 or 6 ms CT leads the current by 28 to 32 deg at 50 Hz (about 1.6 to 1.8 ms), plus the conversion order:
    the CTs that need the filter most. Not refused, and the filter found cuts the RMS burst-energy error.

    The 5 ms CT on CT2 (32.5 + 3.7 + 2 deg) sits just past the 2 ms limit: the fit is clamped, the report warns."""
    path = make_recording(tmp_path / "fast.ctr", seconds=40.0, tau_s=tau_s, **layout)
    rec = read_recording(path)
    fit_reference(rec)  # not refused
    alpha, gain, _ = search_filter(rec)
    off = burst_energy_errors(rec, raw_current(rec))
    on = burst_energy_errors(rec, firmware_current(rec.v_raw, rec.i_raw, alpha, gain, state=rec.initial_state))
    assert gain > 0
    assert rms(on) < 0.5 * rms(off)


@pytest.mark.parametrize("phase_deg, tau_s", [(120.0, 0.006), (120.0, 0.010), (240.0, None), (240.0, 0.006)])
def test_load_on_another_phase_is_refused_whatever_the_ct(tmp_path, capsys, phase_deg, tau_s):
    """+120 deg folds to -60 deg with k < 0; a fast CT's lead brings it back within 2 ms of zero. A correct setup
    only gives positive shifts (conversion order plus CT lead): a current lagging the voltage is refused."""
    path = make_recording(tmp_path / "phase.ctr", seconds=40.0, tau_s=tau_s, i_phase_deg=phase_deg)
    with pytest.raises(AnalysisError, match="current not proportional to the voltage"):
        fit_reference(read_recording(path))
    assert analyse.main([str(path)]) != 0
    assert "lpf_gain" not in capsys.readouterr().out


def test_lagging_current_message(tmp_path):
    path = make_recording(tmp_path / "phase.ctr", seconds=40.0, tau_s=0.006, i_phase_deg=120.0)
    with pytest.raises(AnalysisError, match="the current lags the voltage.*on another phase, or wrong pair"):
        fit_reference(read_recording(path))


def test_reversed_ct_with_a_positive_shift_is_accepted(tmp_path, capsys):
    """A CT clamped the wrong way round: k < 0, the shift still positive (conversion order plus CT lead)."""
    path = make_recording(tmp_path / "reversed.ctr", seconds=SECONDS, tau_s=0.015, i_amplitude=-150.0)
    k, shift = fit_reference(read_recording(path))
    assert k < 0 and 0 < shift * 624e-6 < analyse.SHIFT_MAX_S
    assert analyse.main([str(path)]) == 0
    assert "filter needed" in capsys.readouterr().out


@pytest.mark.parametrize(
    "header, expected",
    [
        ({"router": "THREE_PHASE", "board": "OLD", "pair": "GRID"}, ("lpf_gain", "alpha")),
        ({"router": "THREE_PHASE", "board": "NEW", "pair": "GRID"}, ("lpf_gain", "alpha")),
        ({"router": "SINGLE_PHASE", "board": "OLD_SEG", "pair": "GRID"}, ("lpf_gainOldBoard", "alphaOldBoard")),
        ({"router": "SINGLE_PHASE", "board": "OLD_OLED", "pair": "GRID"}, ("lpf_gainOldBoard", "alphaOldBoard")),
        ({"router": "SINGLE_PHASE", "board": "NEW", "pair": "GRID"}, ("lpf_gainNewBoard", "alphaNewBoard")),
        ({"router": "SINGLE_PHASE", "board": "NEW", "pair": "DIVERTED"}, None),
        ({"router": "SINGLE_PHASE", "board": "OLD_SEG", "pair": "DIVERTED"}, None),
        ({"router": "3-phase"}, ("lpf_gain", "alpha")),  # a recording made before the names
        ({}, ("lpf_gain", "alpha")),
    ],
)
def test_filter_settings_follow_the_header(header, expected):
    assert analyse.filter_settings(header) == expected


def test_calibration_lines_use_the_names():
    text = analyse.calibration_lines(0.0011, 9.0, names=("lpf_gainOldBoard", "alphaOldBoard"))
    assert "inline constexpr float lpf_gainOldBoard{ 9 };" in text
    assert "inline constexpr float alphaOldBoard{ 0.0011 };" in text


def test_ct2_verdict_is_for_information_only():
    text = analyse.verdict([0.05, 0.06, 0.04], [0.0, 0.001, -0.001], 0.002, 8.0, names=None)
    assert "the firmware has no CT2 filter" in text
    assert "calibration.h" not in text and "inline constexpr" not in text
    assert "alpha 0.002" in text and "gain 8" in text


def test_ct2_no_filter_needed():
    text = analyse.verdict([0.001, -0.001, 0.0], [0.001, -0.001, 0.0], 0.0, 0.0, names=None)
    assert text.startswith("no filter needed")


def test_single_phase_ct1_prints_its_board_names(tmp_path, capsys):
    path = make_recording(
        tmp_path / "ct1.ctr", seconds=SECONDS, spacing_us=312, tau_s=0.015, router="SINGLE_PHASE", board="OLD_SEG"
    )
    assert read_recording(path).header["pair"] == "GRID"
    assert analyse.main([str(path)]) == 0
    out = capsys.readouterr().out
    assert "inline constexpr float lpf_gainOldBoard{" in out and "inline constexpr float alphaOldBoard{" in out


def test_ct2_analyse_and_compare_print_no_calibration_lines(tmp_path, capsys):
    layout = dict(spacing_us=312, i_delay_us=208, router="SINGLE_PHASE", board="NEW", pair="DIVERTED")
    path_off = make_recording(tmp_path / "off.ctr", seconds=SECONDS, tau_s=0.015, **layout)
    assert analyse.main([str(path_off)]) == 0
    out = capsys.readouterr().out
    assert "the firmware has no CT2 filter" in out and "inline constexpr" not in out
    alpha, gain, _ = search_filter(read_recording(path_off))
    path_on = make_recording(tmp_path / "on.ctr", seconds=SECONDS, tau_s=0.015, ct_filter=(alpha, gain), **layout)
    assert analyse.main([str(path_off), "--compare", str(path_on)]) == 0
    out = capsys.readouterr().out
    assert "the firmware has no CT2 filter" in out and "inline constexpr" not in out


def test_synthetic_header_uses_the_sketch_strings(tmp_path):
    three = read_recording(make_recording(tmp_path / "a.ctr", seconds=12.0)).header
    assert (three["router"], three["board"], three["pair"]) == ("THREE_PHASE", "OLD", "GRID")
    single = read_recording(make_recording(tmp_path / "b.ctr", seconds=12.0, spacing_us=312)).header
    assert single["router"] == "SINGLE_PHASE"
