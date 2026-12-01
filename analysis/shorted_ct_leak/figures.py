"""The figures of README.md, from the recordings of a shorted CT (not in the repository).

    cd analysis
    python shorted_ct_leak/figures.py DIR

DIR holds the seven recordings: v1i1_shorted.ctr, v2i2_shorted.ctr, v3i3_shorted.ctr (first chip),
v3i3_shorted_chip2.ctr, v1i3_shorted_chip2.ctr, v1i3_shorted_chip2_i3first.ctr and
v1i3_shorted_chip2_l3open.ctr (second chip).

Writes the PNG files to shorted_ct_leak/img/ and prints the figures quoted in README.md.
"""

import sys
from pathlib import Path
from statistics import NormalDist
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # analysis/, for ct_recorder
from ct_recorder.leak import whole_cycles  # noqa: E402
from ct_recorder.recording import read_recording  # noqa: E402

RECORDINGS = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(".")

OUT = str(Path(__file__).resolve().parent / "img") + "/"
COL = {"L1": "#257de0", "L2": "#f47230", "L3": "#00b894"}
TXT, TXT2, GRID = "#191919", "#666666", "#e6e6e6"
N = NormalDist()
plt.rcParams.update({"font.size": 10, "axes.edgecolor": TXT2, "axes.labelcolor": TXT, "xtick.color": TXT2,
                     "ytick.color": TXT2, "axes.spines.top": False, "axes.spines.right": False,
                     "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.8, "axes.axisbelow": True})

data = {}
for ph, f in (("L1", "v1i1_shorted.ctr"), ("L2", "v2i2_shorted.ctr"), ("L3", "v3i3_shorted.ctr")):
    r = read_recording(RECORDINGS / f)
    cyc = whole_cycles(r, 10.0)
    idx = np.concatenate([np.arange(a, b) for a, b in cyc])
    v = r.v_raw[idx].astype(float); i = r.i_raw[idx].astype(float)
    dv = v - v.mean(); di = i - i.mean()
    codes, counts = np.unique(r.i_raw[idx], return_counts=True)
    data[ph] = dict(dv=dv, di=di, leak=(dv * di).mean() / (dv**2).mean(),
                    frac={int(c): n / len(idx) for c, n in zip(codes, counts)})
    print(ph, data[ph]["leak"], data[ph]["frac"])

# --- noise model: sigma and bias position from the code fractions
def model(frac):
    main = max(frac, key=frac.get)
    p_lo = sum(p for c, p in frac.items() if c < main)
    p_hi = sum(p for c, p in frac.items() if c > main)
    return p_lo, p_hi

def gain(x, s):
    return sum(N.pdf((x - k) / s) / s for k in range(-4, 6))

est = {}
for ph in ("L1", "L2"):
    p_lo, p_hi = model(data[ph]["frac"])
    z_lo, z_hi = N.inv_cdf(1 - p_lo), N.inv_cdf(1 - p_hi)
    s = 1 / (z_lo + z_hi); x = z_lo * s
    g = gain(x, s)
    est[ph] = dict(s=s, x=x, g=g, real=data[ph]["leak"] / g)
# L3: two codes only; bias above the boundary by z*sigma, sigma 0.2 to 0.35
p_lo, _ = model(data["L3"]["frac"])
z = N.inv_cdf(1 - p_lo)
est["L3"] = {s: dict(s=s, x=z * s, g=gain(z * s, s), real=data["L3"]["leak"] / gain(z * s, s)) for s in (0.2, 0.35)}
for k, e in est.items():
    print(k, e)

# --- figure 1: V and mean I against the position in the mains cycle (two panels, one axis each)
prof = {}
for ph, f in (("L1", "v1i1_shorted.ctr"), ("L2", "v2i2_shorted.ctr"), ("L3", "v3i3_shorted.ctr")):
    r = read_recording(RECORDINGS / f)
    cs = [a for a, b in whole_cycles(r, 10.0) if b - a == 32]
    k = np.array(cs)[:, None] + np.arange(32)[None, :]
    V = (r.v_raw[k] - r.v_raw.mean()).mean(0); I = (r.i_raw[k] - r.i_raw.mean()).mean(0)
    prof[ph] = (V, I)
    vi = V * (I - I.mean())
    spikes = [0, 15, 16, 31]
    print(ph, "VxI per sample", vi.mean(), "from the 4 crossing samples", vi[spikes].sum() / 32)
t = np.arange(32) * 0.624
fig, (a1, a2) = plt.subplots(2, 1, figsize=(7.2, 5.4), dpi=150, sharex=True, gridspec_kw={"height_ratios": [1, 2.2]})
V = prof["L3"][0]
a1.plot(t, V, color=TXT2, lw=2)
a1.axhline(0, color=TXT2, lw=0.8)
a1.set_ylabel("V minus mean\n(steps)")
a1.set_title("Mean of 8000 cycles, from the cycle start (V crossing upwards)", loc="left", color=TXT, fontsize=11)
for ph in ("L1", "L2", "L3"):
    I = prof[ph][1] * 1000
    a2.plot(t, I, color=COL[ph], lw=2, marker="o", ms=4.5, mec="white", mew=1, label=f"I{ph[1]}")
    a2.annotate(f"I{ph[1]}", (t[-1], I[-1]), xytext=(8, {"L1": -6, "L2": 6, "L3": 0}[ph]), textcoords="offset points", va="center", color=TXT, fontsize=9)
a2.axhline(0, color=TXT2, lw=0.8)
for x0, x1 in ((t[0], t[0]), (t[15], t[16]), (t[31], t[31])):
    a2.axvspan(x0 - 0.3, x1 + 0.3, color="#efefef", zorder=0)
a2.set_ylabel("Mean current sample minus its mean\n(thousandths of a step)")
a2.set_xlabel("Time in the mains cycle (ms); grey: the first two samples of each half cycle")
a2.legend(frameon=False, loc="lower left", ncol=3)
fig.tight_layout(); fig.savefig(OUT + "current_over_cycle.png"); plt.close(fig)

# --- figure 2: share of a small leak the ADC passes, against the bias position
fig, ax = plt.subplots(figsize=(7.2, 4.0), dpi=150)
x = np.linspace(0, 1, 401)
ax.plot(x, [gain(t, 0.2) for t in x], color=TXT2, lw=2, label="noise 0.2 step")
ax.plot(x, [gain(t, 0.35) for t in x], color=TXT2, lw=1.2, ls="--", label="noise 0.35 step")
for ph in ("L1", "L2"):
    e = est[ph]
    ax.plot([e["x"]], [e["g"]], "o", color=COL[ph], ms=9, mec="white", mew=2, zorder=3)
    ax.annotate(f"I{ph[1]}: {e['g']*100:.0f} %", (e["x"], e["g"]), xytext=(0, 12) if ph == "L1" else (0, -18),
                textcoords="offset points", ha="center", color=TXT, fontsize=9)
for s, off in ((0.2, (10, 4)), (0.35, (10, -4))):
    e = est["L3"][s]
    ax.plot([e["x"]], [e["g"]], "o", color=COL["L3"], ms=9, mec="white", mew=2, zorder=3)
    ax.annotate(f"I3 (noise {s}): {e['g']*100:.0f} %", (e["x"], e["g"]), xytext=off,
                textcoords="offset points", va="center", color=TXT, fontsize=9)
ax.set_xlabel("Bias position inside an ADC code (0 and 1: on a boundary, 0.5: mid-code)")
ax.set_ylabel("Share of a small leak seen")
ax.yaxis.set_major_formatter(matplotlib.ticker.PercentFormatter(1.0))
ax.set_title("How much of a sub-step signal the 10-bit ADC lets through", loc="left", color=TXT, fontsize=11)
ax.legend(frameon=False, loc="upper center")
ax.set_xlim(0, 1); ax.set_ylim(0, 2.2)
fig.tight_layout(); fig.savefig(OUT + "adc_small_signal_gain.png"); plt.close(fig)

# --- figure 3: seen leak against estimated real leak
fig, ax = plt.subplots(figsize=(7.2, 2.8), dpi=150)
rows = {"L1": 2, "L2": 1, "L3": 0}
for ph, y in rows.items():
    seen = data[ph]["leak"] * 1e5
    if ph == "L3":
        real_txt = "not proportional to V3 (CPU activity): no estimate"; rx = seen + 0.3
    else:
        r = est[ph]["real"] * 1e5
        ax.plot([r], [y], "o", color=COL[ph], ms=9, mfc="white", mew=2)
        real_txt = f"real ≈ {r:.0f}"; rx = r
    ax.plot([seen], [y], "o", color=COL[ph], ms=9, mec="white", mew=1.5)
    ax.annotate(f"seen {seen:.1f}", (seen, y), xytext=(0, 10), textcoords="offset points", ha="center", fontsize=9, color=TXT)
    ax.annotate(real_txt, (rx, y), xytext=(10, 0), textcoords="offset points", va="center", fontsize=9, color=TXT)
ax.set_yticks(list(rows.values()), [f"I{p[1]}" for p in rows])
ax.set_ylim(-0.6, 2.7); ax.set_xlim(0, 12)
ax.set_xlabel("Leak of V into I (×10⁻⁵)   ● seen in the recording   ○ estimated real leak")
ax.grid(axis="y", visible=False)
ax.set_title("Leak seen and estimated real leak, per phase", loc="left", color=TXT, fontsize=11)
fig.tight_layout(); fig.savefig(OUT + "leak_seen_vs_real.png"); plt.close(fig)

# --- figure 4: I3 over the cycle in the four tests with the second chip (all voltages on one mains phase)
TESTS = (
    ("v3i3_shorted_chip2.ctr", "A: against V3, firmware order", "#257de0"),
    ("v1i3_shorted_chip2.ctr", "B: against V1, CPU idle during I3", "#f47230"),
    ("v1i3_shorted_chip2_i3first.ctr", "C: as B, I3 converted before V3", "#00b894"),
    ("v1i3_shorted_chip2_l3open.ctr", "D: as B, L3 open (V3 flat)", "#f2a600"),
)
fig, ax = plt.subplots(figsize=(7.2, 4.4), dpi=150)
for f, label, col in TESTS:
    r = read_recording(RECORDINGS / f)
    cs = [a for a, b in whole_cycles(r, 10.0) if b - a == 32]
    k = np.array(cs)[:, None] + np.arange(32)[None, :]
    I = (r.i_raw[k] - r.i_raw.mean()).mean(0) * 1000
    ax.plot(t, I, color=col, lw=2, marker="o", ms=4, mec="white", mew=1, label=label)
    ax.annotate(label[0], (t[-1], I[-1]), xytext=(8, {"B": 7, "C": -5}.get(label[0], 0)), textcoords="offset points", va="center", fontsize=9, color=TXT)
    vi = (r.v_raw[k] - r.v_raw.mean()).mean(0)
    print(f, "leak", ((vi * (I / 1000 - (I / 1000).mean())).mean() / (vi**2).mean()))
ax.axhline(0, color=TXT2, lw=0.8)
ax.axvspan(t[15] + 0.3, t[31] - 0.3, color="#f7f7f7", zorder=0)
ax.text(t[7], 150, "voltage positive", ha="center", color=TXT2, fontsize=9)
ax.text(t[23], 150, "voltage negative", ha="center", color=TXT2, fontsize=9)
ax.set_ylim(-130, 165)
ax.set_xlabel("Time in the mains cycle (ms), from the recorded voltage crossing upwards")
ax.set_ylabel("Mean I3 sample minus its mean\n(thousandths of a step)")
ax.set_title("I3 with CT3 shorted, second chip: four tests", loc="left", color=TXT, fontsize=11)
ax.legend(frameon=False, loc="lower left", fontsize=8.5)
fig.tight_layout(); fig.savefig(OUT + "i3_four_tests.png"); plt.close(fig)
