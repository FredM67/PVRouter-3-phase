"""Power read with a shorted CT: how much of the voltage leaks into the current input.

    python -m ct_recorder.leak recording.ctr --powercal 0.14794

Reads a recording of ct_recorder.capture made with the CT input shorted. Prints the power the
firmware computes from these samples (f_powerCal x mean of V x I, whole mains cycles), the leak
ratio of V into I, for all cycles and split by the state of the load the sketch drives.
"""

import argparse
from dataclasses import dataclass

import numpy as np

from .recording import read_recording

MIN_CYCLES = 10


@dataclass
class Leak:
    cycles: int
    samples: int
    v_mean: float
    v_rms: float  # V minus its mean, in steps
    i_mean: float
    i_rms: float  # I minus its mean, in steps
    i_codes: dict  # code -> share of the samples
    mean_vi: float  # mean of (V - mean) x (I - mean), in steps^2
    mean_vi_err: float  # its standard error, from the spread of the cycle means
    leak: float  # mean_vi / mean of (V - mean)^2


def whole_cycles(rec, skip_s=10.0):
    """(start, end) of the whole mains cycles after skip_s seconds, with no overrun inside."""
    spacing_us = float(rec.header.get("measured_spacing_us") or rec.header.get("spacing_us", 624))
    skip_frames = int(skip_s * 1e6 / spacing_us)
    starts = np.flatnonzero(rec.cycle_start)
    starts = starts[starts >= skip_frames]
    overruns = np.flatnonzero(rec.overrun)
    return [
        (int(a), int(b))
        for a, b in zip(starts[:-1], starts[1:])
        if not np.any((overruns > a) & (overruns <= b))
    ]


def measure(v_raw, i_raw, cycles):
    """The leak of V into I over the given cycles ((start, end) frame indices)."""
    idx = np.concatenate([np.arange(a, b) for a, b in cycles])
    v = v_raw[idx].astype(float)
    i = i_raw[idx].astype(float)
    dv = v - v.mean()
    di = i - i.mean()
    vi = dv * di
    mean_vi = vi.mean()  # per sample, as the datalog averages over its sample sets
    # one mean per cycle: their spread gives the uncertainty
    ends = np.cumsum([b - a for a, b in cycles])
    per_cycle = np.array([chunk.mean() for chunk in np.split(vi, ends[:-1])])
    codes, counts = np.unique(i_raw[idx], return_counts=True)
    return Leak(
        cycles=len(cycles),
        samples=len(idx),
        v_mean=v.mean(),
        v_rms=float(np.sqrt((dv**2).mean())),
        i_mean=i.mean(),
        i_rms=float(np.sqrt((di**2).mean())),
        i_codes={int(c): n / len(idx) for c, n in zip(codes, counts)},
        mean_vi=mean_vi,
        mean_vi_err=per_cycle.std(ddof=1) / np.sqrt(len(per_cycle)),
        leak=mean_vi / (dv**2).mean(),
    )


def _report(name, result, powercal):
    print(f"\n== {name}: {result.cycles} cycles, {result.samples} samples")
    print(f"V: mean {result.v_mean:.2f}, rms {result.v_rms:.1f} steps")
    print(f"I: mean {result.i_mean:.3f}, rms {result.i_rms:.3f} steps")
    top = sorted(result.i_codes.items(), key=lambda kv: kv[1], reverse=True)[:6]
    print("I codes: " + ", ".join(f"{code} ({100 * share:.1f} %)" for code, share in top))
    print(f"mean V x I: {result.mean_vi:+.3f} +- {result.mean_vi_err:.3f} steps^2")
    print(
        f"power: {powercal * result.mean_vi:+.3f} +- {powercal * result.mean_vi_err:.3f} W"
        f"   (f_powerCal {powercal}; the datalog shows the opposite: import is positive there)"
    )
    print(f"leak I/V: {result.leak:+.3e}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("recording")
    parser.add_argument("--powercal", type=float, required=True, help="f_powerCal of the recorded phase")
    parser.add_argument("--skip", type=float, default=10.0, help="seconds left out at the start (default 10)")
    args = parser.parse_args()

    rec = read_recording(args.recording)
    print(f"{args.recording}: {len(rec.v_raw)} frames, header: " + ", ".join(f"{k}={v}" for k, v in rec.header.items()))
    cycles = whole_cycles(rec, args.skip)
    if len(cycles) < MIN_CYCLES:
        raise SystemExit(f"fewer than {MIN_CYCLES} whole cycles without overrun")
    _report("all", measure(rec.v_raw, rec.i_raw, cycles), args.powercal)
    for state, label in ((True, "load ON"), (False, "load OFF")):
        subset = [(a, b) for a, b in cycles if (rec.load_on[a:b] == state).all()]
        if len(subset) >= MIN_CYCLES:
            _report(label, measure(rec.v_raw, rec.i_raw, subset), args.powercal)


if __name__ == "__main__":
    main()
