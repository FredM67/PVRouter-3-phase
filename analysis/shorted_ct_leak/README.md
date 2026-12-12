# Power read with a shorted CT

With the CT input of phase 3 shorted, the router's datalog shows **P3 = −1 W** where 0 W is
expected. This note records how the CT recorder was used to find where that watt comes from.

Board: 3-phase router, mainboard rev. 6.0 (ATmega328P at 3.3 V, internal 1.1 V reference buffered
as VREF, ZMPT101K voltage transformers, MPC10-5 supply fed from L1), firmware `dev` at `e5b6e40d`,
f_powerCal 0.14794 on every phase (f_powerCalPerAmp 0.0029588 × f_ctRating 50 A).

All the tests ran on a desk: the three phase terminals were bridged to one mains phase, so V1, V2
and V3 are the same waveform. The serial link is an FTDI adapter on header J0 (GND, RX, TX, DTR; the
board powers itself).

## Summary

- The recorder reproduces the reading: V3/I3 with CT3 shorted gives **−0.80 W** in the datalog's
  sign convention, which the datalog rounds to −1 W. A second ATmega328P on the same board gives
  −0.94 W.
- I3's −1 W has several parts, all proportional to the voltage or tied to the code, none caused by the
  load:
  - **ADC carry-over from V3 (about 60 % of what V3 contributes).** I3 is converted right after V3,
    and part of V3's charge stays on the sampling capacitor. Converting I3 before V3 removes it.
  - **A leak from V3 through the board (about 40 %),** whatever the conversion order.
  - **CPU activity during I3's sampling.** The firmware processes V3 while I3 is being sampled; the
    supply noise of that work depends on the data (jumps at the zero crossings, a different level in
    the negative half).
  - A small part of opposite sign from the L1 side (supply, grounds).
- I1 and I2 show the same kind of leak, mostly hidden by the ADC: their bias sits mid-code, where only
  about 20 % of a signal below one step gets through. Their datalog reads 0 W.
- A second board ([Part 3](#part-3-a-second-board)) shows the same mechanisms with other sizes: I1
  and I2 near +2×10⁻⁴ (−2 W in the datalog), I3 of opposite sign (+1 W). Across both boards the leak
  lies between −0.5 and +3×10⁻⁴, and varies from run to run by more than its measurement error.
- About 1 to 2 W per phase is about 0.01 % of a 50 A CT's range, far below the router's working zone:
  nothing to correct in the firmware. Reordering the conversions would not remove the carry-over (see
  [What it means for the firmware](#what-it-means-for-the-firmware)).

## Setup

The CT recorder (`dev/CtRecorder/`) runs the router's ADC chain as the firmware does: six
conversions V1, I1, V2, I2, V3, I3, free-running, ADMUX written for the conversion after next. It
streams one voltage and one current of each set. The recorded pair, and the order of the
conversions, are set in `dev/CtRecorder/chain_layout.h`; the shipped 3-phase build records V1/I1 in
the firmware's order. For the other tests, the line was changed locally, and not committed:

```cpp
// THREE_PHASE branch of layoutOf(): { pins in conversion order }, V index, I index
return ChainLayout{ 6, { 0, 1, 2, 3, 4, 5 }, 0, 1, refBits };   // as shipped: V1/I1
return ChainLayout{ 6, { 0, 1, 2, 3, 4, 5 }, 4, 5, refBits };   // V3/I3 (2, 3 for V2/I2)
return ChainLayout{ 6, { 0, 1, 2, 3, 4, 5 }, 0, 5, refBits };   // V1 against I3
return ChainLayout{ 6, { 0, 1, 2, 3, 5, 4 }, 0, 4, refBits };   // V1 against I3, I3 converted before V3
```

The sketch processes the recorded voltage (polarity, DC offset, cycle start, load step) in the
interrupt of the voltage's conversion. With a free-running ADC, the next conversion has already
started then, and is sampled during the first 12 µs. So with V3/I3 recorded, the voltage processing
runs while I3 is sampled, as in the firmware; with V1 against I3, the interrupt during I3's sampling
only waits and writes ADMUX.

Each recording, the CT input shorted, the other loads off:

```bash
cd dev/CtRecorder
pio run -e three_phase_new -t upload
cd ../../analysis
python -m ct_recorder.capture COM4 --seconds 180 -o v3i3_shorted.ctr
python -m ct_recorder.leak v3i3_shorted.ctr --powercal 0.14794
```

`ct_recorder.leak` prints the power the firmware computes from the samples (f_powerCal × the mean
of V × I over whole mains cycles, both minus their mean), the leak ratio of V into I, and the I
codes seen, for all cycles and split by the state of the load the sketch drives. 180 s per
recording, about 8500 whole cycles, no overrun in any of them.

The figures come from [`figures.py`](figures.py): `python shorted_ct_leak/figures.py DIR`, run in
`analysis/`, with DIR holding the seven recordings it names (2.3 MB each). The recordings are not in
the repository.

## Part 1: the three phases, as the firmware samples them

First chip, each pair recorded in the firmware's order (each voltage processed while its current is
sampled).

| | I codes | Leak seen (I/V) | Power (ISR sign) | Datalog |
| --- | --- | --- | --- | --- |
| I1 | 510: 98.5 %, 511: 1.1 %, 509: 0.4 % | +1.84×10⁻⁵ | +0.188 ± 0.009 W | −0.19 W → 0 W |
| I2 | 509: 98.5 %, 508: 1.4 %, 510: 0.1 % | +1.85×10⁻⁵ | +0.189 ± 0.009 W | −0.19 W → 0 W |
| I3 | 511: 76.9 %, 510: 23.1 % | +7.86×10⁻⁵ | +0.803 ± 0.030 W | −0.80 W → **−1 W** |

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

![V and the mean current sample over one mains cycle, for the three phases](img/current_over_cycle.png)

Each point is the mean of about 8000 cycles at the same position after the cycle start (V crossing
upwards). One cycle is 32 sample sets, 624 µs apart.

- **I1 and I2** follow their voltage: slightly above zero in the positive half, slightly below in
  the negative half.
- **I3** jumps by about +0.12 step on the first two samples of each half cycle, and sits about
  0.05 step lower through the negative half. The jumps come at both crossings, where the voltage has
  opposite signs, so their contributions to V × I mostly cancel: 7 % of the power. Part 2 shows where
  this shape comes from.

### Why a leak below one step shows unequally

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

![Leak seen in the recording and estimated real leak, per phase](img/leak_seen_vs_real.png)

- **I1 and I2:** divided by those shares, both give about 9×10⁻⁵ of the phase voltage (within 3 %),
  about 1 W at 230 V. This includes everything Part 2 separates for I3: carry-over, board, CPU
  activity.
- **I3:** no estimate: its signal is not proportional to the voltage. Its 0.8 W is what the firmware
  computes from the codes it reads.

So what a phase shows with a shorted CT depends on the signal on its input and on where its bias
happens to sit inside a code. The bias follows the chip's 1.1 V reference (VREF is that reference,
buffered), so it differs from chip to chip and drifts with temperature: the same router may show
−1 W on another phase another day.

## Part 2: where I3's reading comes from

### The chip

The same board with a second ATmega328P, V3/I3 in the firmware's order:

| | I3 codes | Leak seen (I/V) | Datalog |
| --- | --- | --- | --- |
| First chip | 511: 76.9 %, 510: 23.1 % | +7.86×10⁻⁵ | −0.80 W → −1 W |
| Second chip | 510: 88.7 %, 511: 11.3 % | +9.29×10⁻⁵ | −0.94 W → −1 W |

The jumps at the crossings and the lower negative half are there with both chips. The bias lands on
other codes (the 1.1 V reference differs), which changes the share of the signal the ADC passes, so
the sizes differ a little. The shape is not specific to one chip.

### Four tests with the second chip

| Test | Conversion order | Sketch work during I3's sampling | L3 | I3 codes | Leak seen (I/V) |
| --- | --- | --- | --- | --- | --- |
| A: V3 against I3 | firmware | V3 processing | bridged | 510: 88.7 %, 511: 11.3 % | +0.93×10⁻⁴ |
| B: V1 against I3 | firmware | none | bridged | 510: 70.3 %, 511: 29.7 % | +3.02×10⁻⁴ |
| C: V1 against I3 | I3 before V3 | none | bridged | 510: 70.8 %, 511: 29.2 % | +0.92×10⁻⁴ |
| D: V1 against I3 | firmware | none | open (V3 flat) | 510: 68.9 %, 511: 31.1 % | −0.51×10⁻⁴ |

The standard error of each leak is about ±0.04×10⁻⁴. On the desk V1 and V3 are the same voltage,
so measuring I3 against V1 instead of V3 changes nothing on I3's input; V1 is sampled 416 to 520 µs
before I3, a phase shift of 7 to 9°, which barely changes the leak.

![I3 over one mains cycle in the four tests](img/i3_four_tests.png)

- **A against B: the jumps and the lower negative half come from the sketch's work.** Nothing changed
  on I3's input, only the code running while I3 is sampled: with that work moved away (B), I3 follows
  the voltage smoothly. The work also moves I3's mean by about 0.2 step (510.11 in A, 510.30 in B):
  I3 lands on other codes, so A's leak cannot be compared with the others.
- **B, C and D compare directly:** same work during I3's sampling, I3 on the same codes (29 to 31 % on
  511).
- **B against D: V3 contributes +3.53×10⁻⁴.** With L3 open, V3 reads flat and TR3 carries no current;
  what is left (−0.51×10⁻⁴, opposite sign, smooth) comes from elsewhere: the supply on L1 or the
  grounds.
- **B against C: +2.10×10⁻⁴ of it is carry-over in the ADC** (60 %). It goes away when I3 no longer
  follows V3: the sampling capacitor keeps part of V3's charge into I3's conversion. The bias node in
  front of the pin is stiff (1 kΩ from 100 nF and, with the CT shorted, 10 µF), so the residue would
  come from the chip's internal series resistance, which the datasheet gives as 1 to 100 kΩ.
- **C against D: +1.43×10⁻⁴ goes through the board** (40 %), whatever the order.

The breakdown assumes the parts add, and that the L1-side part is the same in B, C and D.

### The board

On the PCB (PVRouter-KiCad, `mainboard/`), the three current inputs have the same circuit: CT, 10 µF,
bias node (10 kΩ / 10 kΩ from VREF, 100 nF to GNDA), 1 kΩ, pin. What differs for I3:

- A5 (and A4, V3) reach the chip through the 3-pad solder jumpers JP2 (and JP1), shared with the OLED's
  I2C lines. On this board they are bridged on the ADC side only.
- I3's tracks are longer (93 mm, against 55 and 64 mm), and its bias node runs within 1 mm of V3's for
  about 35 mm. With the CT shorted, that node sees about 300 Ω at 50 Hz; a few pF between the tracks
  would pass about 3×10⁻⁷ of V3, in quadrature. That is a thousand times too little: this run does not
  explain the board part.

A path that would fit: TR3's secondary current (about 2 mA, in phase with V3) returns through its
150 Ω burden into GNDA; if it shares a track with I3's return, the voltage along it adds to I3. It
would take about 70 mΩ of shared track. Not checked.

### Cleaning the jumpers

To test surface leakage between A4 and A5, the solder jumpers were cleaned with isopropyl alcohol,
then test B was repeated (same build, same wiring):

| Recording | I3 codes | Leak seen (I/V) |
| --- | --- | --- |
| Test B, before cleaning | 510: 70.3 %, 511: 29.7 % | +3.02×10⁻⁴ |
| Right after the cleaning | 510: 69.7 %, 511: 30.3 % | +5.60×10⁻⁴ |
| After drying | 510: 69.8 %, 511: 30.2 % | +3.07×10⁻⁴ |

The damp alcohol leaked while it was there; once dry, the leak is back where it was. The flux around
the jumpers is not the board part, or not the part a brush reaches.

## Part 3: a second board

The same tests on another rev. 6.0 board, recorded by a second person, on a desk as well: N and the
three phase terminals bridged to one mains phase, the three CT inputs shorted, no load. The board
was then reconfigured as a single-phase router and recorded with the single-phase CT recorder of
PVRouter-1-phase (chain V, CT1, CT2), V against CT1 then V against CT2: N and L1, CT1 and CT2 shorted.
Each pair was recorded in the firmware's order; the powers below use this note's f_powerCal (0.14794),
to compare with the first board.

| Recording | Current codes | Leak seen (I/V) | Datalog (predicted) |
| --- | --- | --- | --- |
| 3-phase V1/I1 | 509: 68.5 %, 510: 31.5 % | +1.79×10⁻⁴ | −1.7 W → −2 W |
| 3-phase V2/I2 | 510: 53.7 %, 511: 46.3 % | +2.21×10⁻⁴ | −2.2 W → −2 W |
| 3-phase V3/I3 | 512: 86.8 %, 511: 13.2 % | −0.53×10⁻⁴ | +0.5 W → +1 W |
| Single-phase V/CT1 (A1, right after V) | 509: 66.8 %, 510: 33.2 % | +1.70×10⁻⁴ | −1.7 W → −2 W |
| Single-phase V/CT2 (A3, after CT1) | 511: 63.3 %, 510: 36.7 % | +1.05×10⁻⁴ | −1.0 W → −1 W |

- **The same mechanisms.** I1, I2 and CT1, converted right after their voltage while it is processed,
  show the jumps at the zero crossings and a proportional leak of about 2×10⁻⁴; their biases sit near a
  code boundary, so most of it shows. CT2, converted after CT1 with the CPU idle, follows the voltage
  smoothly, with less leak: like tests B and C on the first board.
- **I3 has the opposite sign** to the first board's: it keeps the jumps but has almost no proportional
  part. The carry-over from V3 can only add a positive part, so a negative part outweighs it here: the
  board path and the L1-side part differ from board to board. The four tests were not run on this board.
- **Neighbouring voltage.** In the 3-phase recording, V2 is on pin A2, next to I1 (A1); in the
  single-phase one, A2 is unused. Both give about the same leak on I1 (+1.79 and +1.70×10⁻⁴), so the
  neighbouring voltage adds little.
- **Run to run.** In a first session, the three recordings meant for V1/I1, V2/I2 and V3/I3 all turned
  out to be V1/I1 (same biases): +2.47, +2.22 and +2.23×10⁻⁴. That spread is eight
  times the measurement error, and the second session gave +1.79×10⁻⁴ with the same wiring. On the
  first board the same test a day apart gave 3.02 and 3.07×10⁻⁴. Something on this bench varies from
  run to run (other loads or noise on the mains, temperature); the recordings do not say what.
- **A datalog reading of up to 5 W** seen on this board before these recordings, with settings not
  noted, may come from the same leak: the watts scale with f_powerCal, so a larger CT rating, or a
  CT input left open, gives more watts. It was not reproduced with the settings above.

## What it means for the firmware

- **CPU activity.** The firmware's ADC interrupt (`processing.cpp`, `ISR(ADC_vect)`) processes each
  phase's voltage while that phase's current is sampled, as the recorder did in test A; its ADMUX is
  written last, for the conversion after next. The current readings therefore carry a small error that
  depends on the data being processed. The recorder's voltage processing is a copy of the firmware's,
  which is why it reproduces the −1 W. Avoiding it would need a quiet CPU during each sampling (the
  datasheet's ADC Noise Reduction sleep mode), which the 9.6 kHz chain with its 1664 cycles per
  conversion does not allow.
- **Carry-over.** Each current is converted right after its own voltage, so each phase carries part
  of its voltage into its current, in phase: it reads as real power. Converting each current before
  its voltage would not remove it: the current would then follow the previous phase's voltage, 120°
  away in a real installation, which halves the error and changes its sign. On a desk, with one
  voltage on all inputs, it would not change at all.
- **Size.** About 1 W per phase, at most a few watts, against a working zone and thresholds of hundreds
  of watts. Not worth the flash or the risk to the interrupt's timing.

## Impact

- With current flowing, the CT signal spreads the samples over many codes: every phase sees its real
  leak, about 1 to 3 W depending on the board and the phase, whatever the bias position.
- On a 50 A CT (about 11.5 kW full scale), 3 W is about 0.03 %.
- Nothing to correct in the firmware. A correction per phase would depend on the board, the chip and
  the bias position.

## Open questions

- **The board part of V3's leak (+1.43×10⁻⁴):** the shared ground return of TR3 is a candidate, not
  checked. A recording of I3 with TR3's secondary disconnected, or the layout of GNDA around TR3, R36
  and C33, would tell.
- **The L1-side part (−0.51×10⁻⁴):** the supply PS1 on L1, or the FTDI adapter's ground path to the PC.
  A capture from a laptop on battery would rule the PC out.
- **I1 and I2:** the same four tests on them would separate their parts; they were not run.
- **The run-to-run spread:** on the second board, the same recording varied from +1.79 to +2.47×10⁻⁴
  between sessions. Recordings repeated in a row, then on another day, with the bench's other loads
  noted, would tell whether it follows the mains, the temperature or the wiring.
- **The second board's I3:** its negative leak could be checked with the four tests of Part 2.

## Background: the DC offset

The firmware starts the DC offset of each voltage at `511U << 6` (`processing.cpp`,
`i_DCoffset_V_nom`) and tracks it with an integrator (time constant about 20 s), refreshed at each
negative half cycle. The current uses the offset of its phase voltage. Since each sample gets half a
step added (`rawSample | 32U`), a bias at exactly Vref/2 reads 512.0: 512 would be the exact
starting value, as the comment of `initializeProcessing()` (0x8000) says. The difference is one step
for the first seconds after start-up and plays no part in this measurement.
