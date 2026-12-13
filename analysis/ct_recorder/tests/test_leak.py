"""ct_recorder.leak: the leak of V into a shorted current input, on recordings built in memory."""

import numpy as np
import pytest

from ct_recorder.leak import measure, whole_cycles
from ct_recorder.recording import Recording


def shorted_recording(leak, spacing_us=624, seconds=40.0, seed=3, overrun_at=()):
    """V: 50 Hz, 360 steps peak on 511. I: bias 509.3, Gaussian noise 0.6 step, plus leak x (V - 511), floored."""
    rng = np.random.default_rng(seed)
    n = int(seconds * 1e6 / spacing_us)
    t = np.arange(n) * spacing_us * 1e-6
    sine = np.sin(2 * np.pi * 50 * t)
    v = 511 + 360 * sine
    i = 509.3 + rng.normal(0, 0.6, n) + leak * (v - 511)
    cycle_start = np.r_[False, (sine[1:] > 0) & (sine[:-1] <= 0)]
    overrun = np.zeros(n, dtype=bool)
    for when in overrun_at:
        overrun[int(when * 1e6 / spacing_us)] = True
    return Recording(
        header={"spacing_us": str(spacing_us), "measured_spacing_us": str(spacing_us)},
        v_raw=np.floor(v + rng.normal(0, 0.5, n)).astype(np.int64),
        i_raw=np.floor(i).astype(np.int64),
        i_out=np.zeros(n, dtype=np.int64),
        load_on=np.zeros(n, dtype=bool),
        filter_on=np.zeros(n, dtype=bool),
        cycle_start=cycle_start,
        overrun=overrun,
        dropped_bytes=0,
    )


@pytest.mark.parametrize("leak", [-1e-4, 5e-5])
def test_finds_the_leak(leak):
    rec = shorted_recording(leak, seconds=130.0)
    result = measure(rec.v_raw, rec.i_raw, whole_cycles(rec))
    leak_err = result.mean_vi_err / result.v_rms**2
    assert leak_err < abs(leak) / 5  # 120 s of samples resolve it
    assert abs(result.leak - leak) < 4 * leak_err


def test_no_leak_no_power():
    rec = shorted_recording(0.0)
    result = measure(rec.v_raw, rec.i_raw, whole_cycles(rec))
    assert abs(result.mean_vi) < 4 * result.mean_vi_err
    assert sum(result.i_codes.values()) == pytest.approx(1.0)


@pytest.mark.parametrize("spacing_us", [624, 312])
def test_skip_follows_the_spacing(spacing_us):
    rec = shorted_recording(0.0, spacing_us=spacing_us)
    cycles = whole_cycles(rec, skip_s=10.0)
    assert rec.cycle_start[cycles[0][0]]
    # the first cycle starts within one mains cycle after 10 s, the last ends at the last cycle start
    assert 10.0 <= cycles[0][0] * spacing_us * 1e-6 < 10.02
    assert len(cycles) == pytest.approx(30 * 50, abs=2)


def test_cycles_with_an_overrun_are_left_out():
    rec = shorted_recording(0.0, overrun_at=(20.005, 30.005))
    cycles = whole_cycles(rec)
    assert len(cycles) == len(whole_cycles(shorted_recording(0.0))) - 2
    for a, b in cycles:
        assert not rec.overrun[a + 1 : b + 1].any()


def test_mean_vi_weights_each_sample():
    # two cycles of 2 and 4 samples: per sample, (V - mean) x (I - mean) averages 2/3; the mean of the two
    # cycle means would be 1
    v = np.array([0, 4, 0, 4, 0, 4])
    i = np.array([0, 2, 1, 1, 1, 1])
    result = measure(v, i, [(0, 2), (2, 6)])
    dv = v - v.mean()
    di = i - i.mean()
    assert result.mean_vi == pytest.approx((dv * di).mean())
    assert result.leak == pytest.approx(result.mean_vi / (dv**2).mean())
