# Power read with a shorted CT

With the CT input of phase 3 shorted, the router's datalog shows **P3 = −1 W** where 0 W is
expected. This note records how the CT recorder was used to find where that watt comes from, what
the three phases show, and what is still open.

Board: 3-phase router, new board (internal 1.1 V reference), firmware `dev` at `e5b6e40d`,
f_powerCal 0.14794 on every phase (f_powerCalPerAmp 0.0029588 × f_ctRating 50 A).

## Summary

- The recorder reproduces the reading: V3/I3 with CT3 shorted gives **−0.80 W** in the datalog's
  sign convention, which the datalog rounds to −1 W.
- Every current input picks up a small part of its own phase voltage. With the CT shorted, I1 and
  I2 follow V1 and V2 as a plain proportional leak; seen through the ADC, it is 1.8×10⁻⁵ of the
  voltage (−0.19 W, shown as 0 W).
- How much of a leak smaller than one ADC step shows depends on where the input's bias sits inside
  an ADC code. I1 and I2 sit mid-code, where only about 20 % of such a signal gets through: their
  real leak is about **9×10⁻⁵** of the voltage, about 1 W.
- I3 is different. It does not follow V3 proportionally: it jumps at each zero crossing of V3, and
  it drops by about 0.05 step during the negative half of V3. The drop gives 93 % of the 0.8 W. Its
  cause is not known yet.
- About 1 W per phase is about 0.01 % of a 50 A CT's range, far below the router's working zone:
  nothing to correct in the firmware.

## Setup

The CT recorder (`dev/CtRecorder/`) runs the router's ADC chain as the firmware does: six
conversions V1, I1, V2, I2, V3, I3, free-running, ADMUX written for the conversion after next. It
streams one voltage and one current of each set. The recorded pair is set in
`dev/CtRecorder/chain_layout.h`; the shipped 3-phase build records V1/I1. For V2/I2 or V3/I3, the
indices were changed locally, and not committed:

```cpp
// THREE_PHASE branch of layoutOf(): the recorded pair is the last two numbers (V index, I index)
return ChainLayout{ 6, { 0, 1, 2, 3, 4, 5 }, 4, 5, refBits };   // V3/I3; 2, 3 for V2/I2; 0, 1 as shipped
```

The order and timing of the six conversions do not change, so I3 still follows V3 as in the
firmware.

For each phase, its CT input shorted, the other loads off:

```bash
cd dev/CtRecorder
pio run -e three_phase_new -t upload
cd ../../analysis
python -m ct_recorder.capture COM3 --seconds 180 -o v3i3_shorted.ctr
python -m ct_recorder.leak v3i3_shorted.ctr --powercal 0.14794
```

`ct_recorder.leak` prints the power the firmware computes from the samples (f_powerCal × the mean
of V × I over whole mains cycles, both minus their mean), the leak ratio of V into I, and the I
codes seen, for all cycles and split by the state of the load the sketch drives.

The figures below come from [`figures.py`](figures.py): `python shorted_ct_leak/figures.py DIR`, run
in `analysis/`, with DIR holding the three recordings (`v1i1_shorted.ctr`, `v2i2_shorted.ctr`,
`v3i3_shorted.ctr`, 2.3 MB each). The recordings are not in the repository.

## Results

180 s per phase, about 8500 whole cycles, no overrun.

| | I codes | Leak seen (I/V) | Power (ISR sign) | Datalog |
| --- | --- | --- | --- | --- |
| I1 | 510: 98.5 %, 511: 1.1 %, 509: 0.4 % | +1.84×10⁻⁵ | +0.188 ± 0.009 W | −0.19 W → 0 W |
| I2 | 509: 98.5 %, 508: 1.4 %, 510: 0.1 % | +1.85×10⁻⁵ | +0.189 ± 0.009 W | −0.19 W → 0 W |
| I3 | 511: 76.9 %, 510: 23.1 % | +7.86×10⁻⁵ | +0.802 ± 0.030 W | −0.80 W → **−1 W** |

- **Sign.** The datalog shows import as positive: it takes the opposite of the ISR's sum
  (`main.cpp`, `updatePowerAndVoltageData()`). The script keeps the ISR's sign. The datalog rounds
  half away from zero.
- **The load does not matter.** With the load on and off, the leak is the same within its
  uncertainty on every phase (I3: +8.2×10⁻⁵ ± 0.7 on, +7.8×10⁻⁵ ± 0.3 off).
- **No outliers.** I stays on two or three neighbouring codes: no sample from another channel, no
  glitch.
- **DC offset.** The voltage offset settles near 511 steps (`dc_offset` 32678 to 32714, ×64). The
  firmware subtracts it from the current too. A constant current error times a voltage of zero mean
  gives no power, so the offset plays no part here (see [Background](#background-the-dc-offset)).

## The current over a mains cycle

![V and the mean current sample over one mains cycle, for the three phases](img/current_over_cycle.png)

Each point is the mean of about 8000 cycles at the same position after the cycle start (V crossing
upwards). One cycle is 32 sample sets, 624 µs apart.

- **I1 and I2** follow their voltage: slightly above zero in the positive half, slightly below in
  the negative half. That is a proportional leak.
- **I3** shows two things the others do not:
  - a jump of about +0.12 step on the first two samples of each half cycle, the same after both
    zero crossings;
  - a drop of about 0.05 step through the negative half of V3, with two dips about 35° on each
    side of the negative peak.
- What gives the power: the jumps come at both crossings, where V3 has opposite signs, so their
  contributions to V × I mostly cancel. They give 0.36 of the 5.26 steps² (7 %). The drop in the
  negative half gives the rest.

## Why a leak below one step shows unequally

The leak is a few hundredths of an ADC step. With a constant input, the ADC would return the same
code every time and hide it. Noise spreads the samples over two or three codes, and a small shift
then changes how often each code comes up: averaged over many samples, it shows. How much of the
shift gets through depends on how much noise sits on a code boundary, so on where the bias sits
inside its code:

![Share of a small signal the ADC passes, against the bias position inside a code](img/adc_small_signal_gain.png)

The curve is for Gaussian noise. For each input, the noise and the bias position come from the
share of samples on the neighbouring codes:

- **I1:** 1.1 % above, 0.4 % below: noise 0.20 step, bias 0.53 step above the lower boundary (mid-code).
  About 20 % of a small signal gets through.
- **I2:** 1.4 % below, 0.1 % above: noise 0.19 step, bias 0.42 step. About 21 %.
- **I3:** 23 % below, nothing above: two codes do not give the noise. With 0.2 step, the bias is 0.15
  step above a boundary, where 150 % gets through; with 0.35 step, about 100 %.

Divided by those shares, I1 and I2 give the same real leak:

![Leak seen in the recording and estimated real leak, per phase](img/leak_seen_vs_real.png)

- **I1 and I2:** a real leak of about 9×10⁻⁵ of the phase voltage, about 1 W at 230 V. The two
  estimates agree within 3 %.
- **I3:** no estimate. The share is for a small signal proportional to V3, and I3's is not. Its 0.8 W
  is what the firmware computes from the codes it reads: the reading itself, not a corrected value.

So two different things decide what a phase shows with a shorted CT: the real signal on its input,
and where its bias happens to sit inside a code. The bias drifts with temperature and differs from
board to board: the same router may show −1 W on another phase on another day.

## Impact

- With current flowing, the CT signal spreads the samples over many codes: every phase sees the real
  leak, about 1 W, at most a few watts.
- On a 50 A CT (about 11.5 kW full scale), 1 W is about 0.01 %. The router's working zone and
  thresholds are hundreds of watts.
- Nothing to correct in the firmware. A correction per phase would depend on the board and on the
  bias position, and would not be worth its flash.

## Open questions

- **Where does I3's drop in the negative half of V3 come from?** Something on phase 3 seems to act
  on one half of the cycle only. Candidates to check on the schematic of the new board: what is fed
  from L3 (the board supply?), and the layout around A5 (I3) and A4 (V3).
- **Where do I3's jumps at the zero crossings come from?** They do not depend on the load, and I1
  does not show them at V1's crossings.
- **Tests that would tell:**
  - Power the board from another phase, if it is fed from L3, and record V3/I3 again.
  - Record V3/I3 with the CT input open instead of shorted, and with the CT plugged in and no current.
  - Record I3 against V1 or V2 (another pair of indices in `chain_layout.h`): if I3's drop follows V3
    and not the recorded voltage, the cause is on phase 3.

## Background: the DC offset

The firmware starts the DC offset of each voltage at `511U << 6` (`processing.cpp`,
`i_DCoffset_V_nom`) and tracks it with an integrator (time constant about 20 s), refreshed at each
negative half cycle. The current uses the offset of its phase voltage. Since each sample gets half a
step added (`rawSample | 32U`), a bias at exactly Vref/2 reads 512.0: 512 would be the exact
starting value, as the comment of `initializeProcessing()` (0x8000) says. The difference is one step
for the first seconds after start-up and plays no part in this measurement.
