# Changelog

All notable changes to the router firmware (`Mk2_3phase_RFdatalog_temp`), the remote load
firmware (`RemoteLoadReceiver`) and their tooling. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

Changes on `dev`, not yet on `main`.

### Upgrading from `main`

If you keep your own `config.h`, check these points:

- **`config.h` holds the settings only (breaking):** its `#include` lines, the values derived
  from the load map and `remoteLoads` move to `config_derived.h`, which the code includes
  instead. The settings lines themselves do not change. A `config.h` of the former layout stops
  the build with *This config.h has the former layout*. Create it again with the configurator,
  or edit it by hand:
  - replace `#ifndef CONFIG_H`, `#define CONFIG_H`, `#include "config_system.h"` and
    `#include "types.h"` with `#pragma once` and `#include "config_types.h"`;
  - delete the other `#include` lines (`debug.h`, `remote_loads_core.h`, `utils_dualtariff.h`,
    `utils_relay.h`, `utils_temp.h`, `utils_override_helpers.h`, `remote_loads.h`) and the
    final `#endif`;
  - delete `NO_OF_REMOTE_LOADS`, `NO_OF_REMOTE_UNITS`, `REMOTE_LOADS_PRESENT` and `remoteLoads`.

  `LOAD()`, `RELAY()` and `ALL_LOADS()` are written as before; a group and single targets can
  now share a list: `{ ALL_LOCAL_LOADS(), RELAY(0) }` ([#238]).
- **9 dump loads, 9 relays and 9 temperature sensors at most (breaking):** the build refuses
  more, whatever the output type, and so does the configurator. The IoT output numbers them with
  one digit (`D1`..`D9`, `R1`..`R9`, `T1`..`T9`); a 10th was sent under a wrong tag ([#288]).
- **RFM69 pins (breaking):** `RF_CS_PIN` and `RF_IRQ_PIN` leave `config_rf.h`. The router PCB
  wires the module to D10 and D2, so they are no longer settings: they are in `utils_rf.h`, and
  the build refuses any other value. Delete both lines from your `config_rf.h`; while they are
  there, the build stops on *redefinition of 'constexpr const uint8_t RFConfig::RF_CS_PIN'* ([#290]).
  The same goes for `RemoteLoadReceiver/config_rf.h`: its PCB wires the module to the same pins,
  now in `receiver.cpp`, which also refuses a load or status LED outside D3 to D9 (D0 to D2 and D10
  to D13 are taken, A0 to A5 are the analog inputs of the PCB), and two outputs on one pin. So
  does the configurator, which offered A0 to A5 for remote units: the receiver could not drive them.
  A configurator file saved with a remote load or status LED on A0 to A5 now shows an error: move
  it to a free pin among D3 to D9. That leaves 7 loads per remote unit at most, 5 with the status
  LEDs.
- **Motherboard:** add `inline constexpr PcbVersion PCB_VERSION{ PcbVersion::OLD };` after
  `#include "config_types.h"`, or `NEW` for the universal 3phaseDiverter board, then recalibrate
  if you choose `NEW`.
- **Shipped `config.h`:** it now targets the new board with the mk2Wifi module
  (`PcbVersion::NEW`, `SerialOutputType::IoT`), as does the configurator by default. With the
  old board, set `PcbVersion::OLD`; for the serial monitor, `SerialOutputType::HumanReadable`.
- **`ENABLE_DEBUG`** is now a setting like the others: replace `#define ENABLE_DEBUG` with
  `inline constexpr bool ENABLE_DEBUG{ true };` (or `false`). It only controls the debug
  messages now; the startup configuration is always printed in human-readable mode ([#180]).
- **mk2Wifi / ESPHome:** `EMONESP_CONTROL` and the `emonesp` PlatformIO environment are gone.
  For the mk2Wifi module, set `SERIAL_OUTPUT_TYPE = SerialOutputType::IoT` and choose its pins
  freely in `config.h` ([#180]).
- **mk2Wifi YAML:** the `mk2pvrouter` component is now built into ESPHome (2026.10.0 and
  later): remove the `external_components` block, write `tag:` instead of `tag_name:` in the
  sensors, and remove `update_interval` under `mk2pvrouter:`. The configurator writes it so.
- **Diversion pin:** with the pin LOW, forced loads *and* forced relays and remote loads now stay
  ON (before, only forced local TRIACs did). For an absence where nothing must heat, not even with
  off-peak forcing, use the new router OFF pin ([#179]).
- **RF:** RF datalogging and remote loads use an RFM69 module with the LowPowerLab RFM69 library.
  The RFM12B / JeeLib stack is no longer supported. The RF settings are in `config_rf.h` ([#155]).
- **Calibration:** the `cal_CTx_v_meter` sketch is gone. Calibrate with the router firmware
  itself, with `CALIBRATION_MODE` set (see the README) ([#178]).
- **Arduino IDE:** the ArduinoJson library is no longer needed ([#172]).
- **Calibration:** `calibration.h` has a set of values per board, chosen by `PCB_VERSION`.
  Old board: copy your former `f_powerCal` and `f_voltageCal` values into `f_powerCalOldBoard`
  and `f_voltageCalOldBoard`.
  The values derived from them (`NEW_BOARD_CALIBRATION`, `f_powerCal`, `f_voltageCal`) are in
  `config_derived.h`: a `calibration.h` taken from `dev` before that still ends with them, below
  *Nothing to change below this line*; delete that part.
- **Dual tariff, scheduled boosts (breaking):** `rg_ForceLoad` (with `pairForceLoad` and
  `rg_OffsetForce`) is replaced by `scheduledBoosts`; there is no compatibility layer. Rewrite each
  load's pair as a boost, with explicit units (`HOURS()`, `MINUTES()`) and its target:

  | Before | After |
  |--------|-------|
  | `{ -3, 2 }` | `{ BEFORE_END(HOURS(3)), FOR(HOURS(2)), { LOAD(n) } }` |
  | `{ 2 }` or `{ 2, UINT16_MAX }` | `{ FROM_START(HOURS(2)), { LOAD(n) } }` (no `FOR`: until the end) |
  | `{ -3, UINT16_MAX }` | `{ LAST(HOURS(3)), { LOAD(n) } }` |
  | `{ -150, 90 }` | `{ BEFORE_END(MINUTES(150)), FOR(MINUTES(90)), { LOAD(n) } }` |
  | `{ 0, 0 }` (never boosted) | leave the load out of `scheduledBoosts` |

  A load left out of `rg_ForceLoad` used to be boosted all night; what is not listed in
  `scheduledBoosts` is never boosted. To keep the whole-night boost, list it with
  `{ FROM_START(MINUTES(0)), { LOAD(n) } }`. The shipped `config.h` now boosts only load #1.
  `ul_OFF_PEAK_DURATION` must match the meter's off-peak period: it places `LAST` and
  `BEFORE_END`. The configurator writes the new form (see "Changed"). Also add
  `inline constexpr uint8_t BOOST_TEMP_SENSOR{ 0 };` after `iTemperatureThreshold`: the sensor
  checked against the threshold (0, the first, as before).
- **`rotationGroups` (breaking):** every `config.h` needs this line after
  `loadPrioritiesAtStartup`, or the build stops with *'rotationGroups' was not declared*. Without
  rotation (`PRIORITY_ROTATION` is `OFF`), write `inline constexpr RotationGroups rotationGroups{};`.
  With rotation, list the loads that take turns:
  `inline constexpr RotationGroups rotationGroups{ { ALL_LOCAL_LOADS() } };` for one water heater
  on every local load (what rotation did before, when every load is local). An empty list with
  rotation on stops the build with *Priority rotation is on but rotationGroups is empty* ([#241]).
- **Temperature sensors and the datalog period:** a round of reads (the conversion, 750 ms, then
  3 mains cycles per sensor) must end within the datalog period. With a 1 s period, at most 3
  sensors at 50 Hz, 4 at 60 Hz; more stops the build with *Too many temperature sensors for
  DATALOG_PERIOD_IN_SECONDS*. Lengthen `DATALOG_PERIOD_IN_SECONDS`, or use fewer sensors.
- **Datalog period:** at most 30 s, instead of 40 s. From 37 s on, the sample-set counter wrapped;
  and the power of a long period could wrap its 32-bit sum. The power is now summed scaled down
  by 16 when the period needs it (from 10 s on), as the voltage already was, and scaled back up
  for the average. A period over 30 s stops the build with *Data log duration is too
  long*; the configurator refuses it too ([#259]).
- **Relay filter:** at most 255 datalog periods, 21 minutes at the default 5 s. A longer one
  built, but with a much shorter filter (its count wrapped in 8 bits); it now stops the build with
  *RELAY_FILTER_DELAY too long for DATALOG_PERIOD_IN_SECONDS*, and the configurator refuses it too.

No change needed for: `f_phaseCal`, which keeps its meaning ([#127], [#163]),
and load pin lists such as `{ 5, 6, 7 }`, which are still
valid load maps ([#160]).

### Added

- **Configurator:** a web page that writes the router's `config.h`, `config_system.h` and
  `config_rf.h`, the remote units' files and the ESPHome YAML of the mk2Wifi module, and checks
  the choices as the compiler would (plus the mk2Wifi wiring). English and French, works offline.
  Its mk2Wifi controls are fail-safe: a broken wire or a rebooting module leaves the router
  routing, without boost. With Chrome or Edge it saves straight into the firmware folder, with a
  backup and an undo. In calibration mode, it computes the power and voltage values of the chosen
  board from the router's and a reference meter's readings, and writes them into your `calibration.h`.
  <https://fredm67.github.io/Mk2PVRouter/configurateur/>
  A switch at the top leads to the single-phase configurator, and a save made there is refused
  here, with a link to it. Pin errors name their users in the page's language, and the pin lists
  leave out D2 and D10 to D13 when the RFM69 is present.
- **New motherboard:** `PCB_VERSION` in `config.h` selects the board. `NEW` (universal
  3phaseDiverter board, rev. 6.0 and later) switches the ADC to the internal 1.1 V reference the
  board is designed for; `OLD` keeps AVCC. The startup summary shows the choice.
- **Power calibration per amp of CT rating, new board:** `f_powerCal` = `f_powerCalPerAmp` ×
  `f_ctRating`, so changing a CT only means entering its rating. The default values suit the new board with
  333 mV voltage-output CTs; they come from its design (`docs/calibration.md`).
- **Remote loads over RF:** up to 8 loads on up to 3 remote units, each an Arduino with an RFM69
  running the new `RemoteLoadReceiver` firmware ([#155], [#160]). Local and remote loads are
  declared in one load map (`Load::local(pin)`, `Load::remote(unit)`), in any order, and share
  the same priorities and rotation. A unit that misses a frame catches up within 5 mains cycles.
- **Override pins** can force local loads, remote loads and relays: `LOAD(n)`, `RELAY(n)`,
  `ALL_LOADS()`, `ALL_RELAYS()`, `ALL_LOADS_AND_RELAYS()` ([#155], [#160]).
- **Router OFF pin** (`ROUTER_OFF_PIN_PRESENT` / `routerOffPin`, active LOW): every load and relay
  is OFF, forcing included, while the router keeps measuring and logging ([#179]).
- **Calibration mode** (`CALIBRATION_MODE` in `config.h`): the router measures and logs as usual
  but never switches anything, so it can be calibrated with its loads connected. The README
  describes the procedure ([#178]).
- **mk2Wifi documentation:** the ESP32-C6 module for Home Assistant / ESPHome replaces the old
  ESP32 extension board in the READMEs ([#164]).

### Changed

- **Temperature sensing keeps the ADC deadline** with remote loads and relays: the DS18B20 are
  read in short 1-Wire transactions, one per mains cycle at most, started right after the cycle's
  heavy ADC interrupt call (`temp_schedule.h`). A 1-Wire reset or `0` keeps interrupts off for
  65 to 70 µs; read in one burst, they could delay that call past its deadline and misfile ADC
  samples (the simulator measured 5 to 35 samples in a run with four loads, RF datalog, relays and
  sensors). The values and the datalog format do not change: one reading per sensor per datalog
  period, converted at its start and sent at its end. Two side effects: in every build (not only
  temperature builds), `Shared::b_newMainsCycle` is set at the end of `processStartNewCycle()`,
  1248 µs after L1's crossing (and once more at the end of the start-up period), so the loop's
  per-cycle work, the per-second tasks included, runs that much later; in temperature builds
  only, the datalog output is handled on the pass that sees the new cycle, 1248 µs after its
  event.
- **Priority rotation** rotates the loads of `rotationGroups` only, any number of groups, each
  among the priority places its loads hold at startup: two 3-phase water heaters each take turns
  on their own, and loads in no group keep their place. A group holds at least 2 loads, local
  loads only or the loads of one remote unit, and a load is in one group at most; the compiler
  and the configurator check it. The configurator has a checkbox per load in each group, and the
  startup summary prints the groups ([#241]).
- **`config.h`** only holds settings: it includes `config_types.h` and nothing else, and no line
  depends on a header included before it. `config_derived.h` builds the rest from it: the derived
  values, `remoteLoads`, the relay engine, the override and boost bitmasks, the temperature
  sensors. `LOAD()`, `RELAY()` and `ALL_...()` give codes that it turns into pins once the load map
  and the relays are known, so a list may mix a group and single targets. The firmware is the same,
  instruction for instruction ([#238]).
- **Scheduled boosts** replace the per-load forcing of the dual tariff: a list of `{ window,
  { targets } }` entries, written with `FIRST()`, `LAST()`, `FROM_START()`, `BEFORE_END()`, `FOR()`
  and `HOURS()` / `MINUTES()`, and the same targets as the override pins. Remote loads and relays
  can now be boosted, a target may be in several boosts, and a boost that never runs, or that
  starts or ends outside the off-peak period (`ul_OFF_PEAK_DURATION`), is rejected at compile
  time. Every boost stops when the meter switches back to peak. The configurator has a
  "Scheduled boosts" list in place of the per-load forcing fields, and the startup summary prints
  one line per boost.
- **Temperature threshold of the boosts:** `BOOST_TEMP_SENSOR` chooses which sensor is checked
  against `iTemperatureThreshold` (it was always the first). In the configurator, the threshold
  is hidden without temperature sensing on the router, and a sensor can be chosen when there
  are several.
- **Configurator, temperature probes:** read by the router on the new board, they are on `D3`,
  wired with its pull-up on the board, so the pin is no longer a choice there. On the old board,
  the pin is still chosen, with a reminder to wire the pull-up and the probes' power.
- **Configurator, probes read by the mk2Wifi module:** the addresses are optional, ESPHome finds
  the probes on the bus. With all of them, the YAML keeps each name on its probe (`address`);
  otherwise it tells several probes apart by `index`.
- **`RELAY(n)`** with relay diversion off, or beyond the configured relays, now fails to compile,
  in the override pins and in the boosts, and so does `LOAD(n)` beyond the configured loads, with
  the message of `validation.h` instead of an array-bounds error. `REMOTE_LOAD(n)` from 8 on fails
  too: the target masks hold 8 remote loads, and it used to force nothing. `MINUTES()` is one macro shared
  by the relays and the boosts; `HOURS()` is built on it, so too many hours fail to compile
  instead of wrapping around.
- **One meaning for "diversion OFF":** the diversion pin stops the surplus diversion on TRIACs,
  relays and remote loads alike; forcing (override pins, dual tariff) still works ([#179]).
- **Control inputs at power-up:** the diversion and router OFF pins are read once in `setup()`,
  so a pin held at power-up is honoured from the first load decision ([#179]).
- **Relay forcing** goes through the relay engine and its minimum ON/OFF times: forcing several
  relays at once takes one settle time per relay ([#179]).
- **Text output:** informational messages (startup configuration, status changes) are printed
  whenever the output is human-readable; debug messages also need `ENABLE_DEBUG`. In IoT and
  JSON modes, nothing but the data is sent ([#180]).
- **Non-blocking datalog:** the serial output is written a piece at a time when the UART has
  room, so the main loop no longer waits ~130 ms for each line. A datalog is skipped if the
  previous one is still being sent ([#172]).
- **JSON output** is written without ArduinoJson; temperatures no longer show float noise
  (`-9.97` instead of `-9.969999`) ([#172]).

### Fixed

- **Relay filter longer than 255 datalog periods:** the build refuses it. The relay filter counts
  `RELAY_FILTER_DELAY * 60 / DATALOG_PERIOD_IN_SECONDS` datalog periods in 8 bits: 22 minutes or
  more at 5 s built silently with a much shorter filter (25 minutes gave 44 periods, under
  4 minutes). Both bounds (5 and 255 periods) now apply to the delay that `relays` carries, also
  when it differs from `RELAY_FILTER_DELAY` or is the default 10 minutes; the configurator
  refuses a filter over 255 periods too (5 minutes or more with a 1 s datalog period).

- **Total power above 32.7 kW:** the datalog's total power wrapped to a negative value when the
  three phases added up to more than 32767 W; it now stays at ±32767 W, as each phase does
  ([#288]).
- **`togglePin()`** changes its pin in one instruction (a write to `PINx`): toggling from the main
  loop could undo a load pin switched by the ADC interrupt in between, on the router and on the
  remote unit ([#288]).

- **Start-up banner:** the calibration of each phase is printed as `calibration.h` has it, under
  its names there: `f_ctRating`, `f_powerCalPerAmp` and `f_voltageCalNewBoard` on the new board,
  `f_powerCalOldBoard` and `f_voltageCalOldBoard` on the old one, the voltage with 6 decimals
  instead of 5. The banner printed `f_powerCal`, which the router computes (on the new board, from
  the CT rating), and which could not be compared with `calibration.h`.

- **IoT output:** the voltage of each phase (`V1` to `V3`) and the count of seconds without
  diverted energy (`N`) go out unsigned. `V` was read as a signed number, negative above 327.67 V;
  `N` turned negative after 9.1 hours without diverted energy.
- **Rotation pin with dual tariff:** the pin was not read when `DUAL_TARIFF` is on, so
  `RotationModes::PIN` never rotated. It now works as without dual tariff; automatic rotation
  still happens at the start of each off-peak period ([#242]). With dual tariff and automatic
  rotation, the configurator no longer warns: it hides the delay without diversion, which does
  not apply, and says when the priorities rotate ([#241]).
- **Relays in battery mode:** on a small surplus, they went out first relay first; they now go
  out in decreasing order, as on an import. A minimum ON or OFF time beyond 1092 minutes wrapped
  silently (1093 minutes gave 44 seconds); it is now refused at compile time ([#237]).
- **Temperature:** -55.00 and +125.00 °C were reported out of range, and after one CRC error a
  steady 85.00 °C was dropped every second as the sensor's power-on value. It is now compared
  with the sensor's last valid reading ([#234]).
- **Remote load receiver with the Arduino IDE:** it did not build (`utils_pins.h: No such
  file or directory`), since it took `utils_pins.h` and `utils_bits.h` from the router's folder,
  which only PlatformIO could see. The receiver now has its own copies, checked against the
  router's by CI, which also builds the receiver with the Arduino CLI. Its README explains the
  Arduino IDE setup and the one-copy-per-unit layout ([#185]).
- **Stuck relay:** a relay forced by an override pin could stay ON for good after the override
  was released ([#179]).
- **Dual tariff:** automatic forcing never triggered, and the temperature threshold was ignored
  ([#166]).
- **Dual tariff with remote loads:** out-of-bounds read; remote loads always datalogged 0 ([#160]).
- **Relay pins** on the loads' port (D2-D7) could briefly write back an old load state ([#175]).
- **Temperature sensing** read nothing: the firmware always used a mock sensor bus, and without
  the README's `#define TEMP_ENABLED` the readings were written past the end of their array.
  `TEMP_SENSOR_PRESENT{ true }` is now all it takes.
- **Dual tariff boost of exactly 255 minutes** never ran (its window was 0.25 s); "until the end"
  boosts now print as such in the startup summary.
- **IoT output:**
  - relay states were all sent as `R`, the tag of the relays' average power: now `R1`..`Rn`;
  - a temperature of 100 °C or more, or -10 °C or less, overflowed the frame buffer;
  - the sample count `S` wrapped to a negative value above 32767 (datalog periods of about 21 s
    or more), overflowing the buffer too.
- **`dualTariffPin`** was not checked against the other pins at compile time.
- **`rf` build** failed on a missing library ([#154]).
- **`RemoteLoadReceiver`:** a hang could leave a load stuck ON (now a 1 s hardware watchdog), the
  status LED kept blinking on a hung board, and malformed frames were not rejected ([#177]).
- **RF module that stops answering:** a send no longer waits for ever. The library waits with no
  limit for the module's "mode ready" and "packet sent" flags: an RFM69 failing during the run
  (loose wire, brown-out) froze the main loop, and with it the override pins, the relays, the dual
  tariff and the datalog. Each wait now has a limit (20 ms for a free channel instead of 1 s, 10 ms
  and 50 ms for the flags); after a timeout nothing is sent until the module has been initialized
  again, tried once per datalog period ([#289]).

### Performance

- **ADC ISR:** left-aligned conversions and a circular channel list instead of a `switch`
  (suggested by @florentbr in [#121]) ([#127]).
- **Integer energy bucket:** no float and no division left in the ADC ISR; the contribution at
  each zero crossing drops from ~1000 to ~125 cycles. Hand-written 16x16 and 24x16 multiplies
  ([#163]).
- **No float code left:** the datalog (power and voltage per phase) and the load ON times of the
  IoT output use integer arithmetic too, with an assembly integer square root; the float library
  is no longer linked: about 365 bytes of flash and 24 bytes of RAM less. The voltage takes ~570
  cycles per phase instead of ~830, the power ~155 instead of ~290 ([#120]).
- **IoT output, 154 bytes of RAM less:** the telemetry frame is written a line at a time, as the
  text and JSON outputs are, instead of being built in a buffer first (the biggest RAM item of
  the firmware, 156 to 224 bytes depending on the settings). The frame on the wire does not change
  but for the two fixes above, and about 30 bytes of flash are saved too.
- **CT filter in fixed point:** the low-pass of the current added back with a gain (`lpf_gain`,
  `alpha` in `calibration.h`, off by default) no longer uses float in the ADC ISR; it is the
  fixed-point filter of the single-phase firmware (`ct_filter.h`), Robin's filter at his x256
  resolution (the float one worked at x64: its dead zone was four times wider). The settings keep
  their names and meaning; they are converted at compile time and
  checked in `validation.h` (alpha from 0.00005 to below 0.0625, gain below 64). With the filter
  on (gain 9, alpha 0.002, old board, grid simulator) the ISR averages 421 cycles instead of
  782, against 317 with the filter off; the firmware is 504 bytes smaller. With `lpf_gain` 0
  the firmware is unchanged.
- **Flash:**
  - the RFM69 driver is only linked when RF is used (+2.9 kB avoided without RF) ([#155]);
  - the relay code is 396 bytes smaller ([#175]);
  - the text output no longer uses float printing: 758 bytes less ([#180]);
  - in IoT mode, the firmware is about 2.5 kB smaller than in human-readable mode ([#180]).

### Removed

- The `cal_CTx_v_meter` calibration sketch ([#178]).
- `EMONESP_CONTROL`, the `emonesp` environment and its SoftwareSerial debug port ([#180]).
- The RFM12B / JeeLib RF stack, and the `remote_loads` and `rf_all` environments, which built the
  same firmware as `rf` ([#155]).
- The `rf` environment, which built the same firmware as `basic`: RF telemetry and remote loads
  are chosen in `config.h` ([#226]).
- The ArduinoJson dependency of the firmware ([#172]).

### Development

- **AI agents:** the guides are `AGENTS.md` (read by Codex, Copilot, Cursor...), which `CLAUDE.md` and
  `GEMINI.md` import ([#292]). The skills live in `.agents/skills/`; `.claude/skills/` and
  `.github/skills/` are plain copies refreshed by `scripts/sync-agent-skills.sh` (pre-commit hook,
  `agent-skills` CI job), not symlinks, which a ZIP download or a Windows clone would lose.
- **Code graph:** `graphify-out/graph.json`, a [graphify](https://docs.graphify.com/cookbooks/shared-team-graph)
  graph of the code (functions, files, calls, includes), built locally without an LLM. The pre-commit
  hook rebuilds it on commits that change code, and skips when graphify is not installed; a merge
  driver merges it instead of a conflict. Setup in `scripts/README.md`.
- **GitHub Pages** ([fredm67.github.io/PVRouter-3-phase](https://fredm67.github.io/PVRouter-3-phase/)):
  a landing page to the code documentation (now in `doc/`) and the **firmware size history**,
  the flash and RAM of every build configuration on two charts, recorded on each push to `dev`.
- **Performance report** on every pull request, as a comment updated at each push: the target
  branch is measured in the same run and compared with the PR, 🚨 beyond 2% worse.
- **Compile-fail checks:** the expected message must be in the compiler's own error line, not in the
  source line gcc echoes under it, so a case proves that its own `static_assert` fired.
- **Configurator CI:** its default choices must regenerate the shipped config files byte for
  byte; presets are built with PlatformIO, and their YAML checked with `esphome config`.
- **Grid simulator** (`sim/`, simavr): the production firmware runs on a simulated 3-phase grid,
  with scenarios checked in CI. It covers regulation, ISR timing and switching instants ([#169],
  [#170]), the RFM69 radio and the receiver firmware with frame loss ([#171], [#173]), relay
  diversion ([#176]), and runs the scenarios in parallel ([#174]), over several CI jobs.
- **Grid simulator, relays at 60 Hz:** `make check-relays60` runs `scenarios/relays` on a 60 Hz build,
  in the relay CI job; `rotation_pin_off_peak` no longer checks D6 at one instant, since D6 modulates
  there (the check failed at 60 Hz and passed at 50 Hz by luck).
- **Grid simulator, DS18B20 sensors:** `ds18b20.c` models two sensors on the firmware's 1-Wire pin
  (reset and presence, Skip ROM, Match ROM, Convert T, Read Scratchpad with its CRC, the real bit
  timing), with the `ds18b20` scenario command and the `ds18b20_early_reads` and `temperature`
  expectations. `make check-temp` and `make check-new-temp` build and run the scenarios with
  temperature sensing and measure the 1-Wire interrupt-off windows against the ADC interrupt's deadline.
- **Grid simulator, temperature sensing at 60 Hz:** `make check-temp60` and `make check-new-temp60`
  run the scenarios at 60 Hz (`configs/supply_60hz.patch`) with the two sensors, in CI.
- **Grid simulator, temperature with remote loads, RF datalog and relays:** `make check-combo`,
  `check-new-combo`, `check-combo60` and `check-new-combo60` run `scenarios/combo` (surplus
  climbing through two local and two remote loads and two relays, RF datalog frames, two DS18B20) on
  the heaviest build (`configs/temp_rf_relays.patch`), old and new board, 50 and 60 Hz, in a CI job
  of their own: no misfiled sample, no overrun, latest ADMUX write 1545 cycles of 1664 (5 to 35
  misfiled samples before the 1-Wire transactions were scheduled). The new expectation
  `admux_delay_max` sets a ceiling on that write.
- **Tests:** the IoT frame no longer needs Arduino and has native tests: checksums, every tag,
  line lengths, optional features on and off, and the frame byte for byte against the former
  buffered one.
- **Tests:** the ADC channel order and the "ADMUX applies to the conversion after next" rule are
  described once in `adc_chain.h`, with native tests; `processing.cpp` builds its channel table
  from it. The firmware is the same, instruction for instruction.
- **Embedded tests in simavr** instead of Wokwi, with no token needed ([#168]); CI without
  duplicate runs, with automatic test discovery ([#167]).
- **CI builds** every environment ([#154]) and the IoT serial output, and reports flash and RAM
  in the job summary ([#166], [#180]).
- **Tests:** native suites for the energy bucket, the datalog arithmetic, the remote loads, the
  overrides, the RMS pipeline and the DC filter, and simavr tests for the relays, the serial output and the
  multiplies ([#120], [#127], [#160], [#163], [#172], [#180]).
- **Workflow:** `main` (stable) and `dev` (development) branches ([#134], [#135]), pre-commit
  hooks for formatting and file headers ([#153], [#159]).
- **CT recorder** (`dev/CtRecorder/`, `analysis/ct_recorder/`): a sketch that records the router's
  own ADC chain (voltage and one current, no calibration) while a load is driven in bursts, and a
  Python tool that finds the CT filter (`lpf_gain` and `alpha` of `calibration.h`) for a board, or
  concludes that none is needed. Native, golden and synthetic tests run in CI (job `ct-recorder`).
  Not yet tested on a real board.

[Unreleased]: https://github.com/FredM67/PVRouter-3-phase/compare/main...dev
[#120]: https://github.com/FredM67/PVRouter-3-phase/issues/120
[#121]: https://github.com/FredM67/PVRouter-3-phase/issues/121
[#127]: https://github.com/FredM67/PVRouter-3-phase/pull/127
[#134]: https://github.com/FredM67/PVRouter-3-phase/pull/134
[#135]: https://github.com/FredM67/PVRouter-3-phase/pull/135
[#153]: https://github.com/FredM67/PVRouter-3-phase/pull/153
[#154]: https://github.com/FredM67/PVRouter-3-phase/pull/154
[#155]: https://github.com/FredM67/PVRouter-3-phase/pull/155
[#159]: https://github.com/FredM67/PVRouter-3-phase/pull/159
[#160]: https://github.com/FredM67/PVRouter-3-phase/pull/160
[#163]: https://github.com/FredM67/PVRouter-3-phase/pull/163
[#164]: https://github.com/FredM67/PVRouter-3-phase/pull/164
[#166]: https://github.com/FredM67/PVRouter-3-phase/pull/166
[#167]: https://github.com/FredM67/PVRouter-3-phase/pull/167
[#168]: https://github.com/FredM67/PVRouter-3-phase/pull/168
[#169]: https://github.com/FredM67/PVRouter-3-phase/pull/169
[#170]: https://github.com/FredM67/PVRouter-3-phase/pull/170
[#171]: https://github.com/FredM67/PVRouter-3-phase/pull/171
[#172]: https://github.com/FredM67/PVRouter-3-phase/pull/172
[#173]: https://github.com/FredM67/PVRouter-3-phase/pull/173
[#174]: https://github.com/FredM67/PVRouter-3-phase/pull/174
[#175]: https://github.com/FredM67/PVRouter-3-phase/pull/175
[#176]: https://github.com/FredM67/PVRouter-3-phase/pull/176
[#177]: https://github.com/FredM67/PVRouter-3-phase/pull/177
[#178]: https://github.com/FredM67/PVRouter-3-phase/pull/178
[#179]: https://github.com/FredM67/PVRouter-3-phase/pull/179
[#180]: https://github.com/FredM67/PVRouter-3-phase/pull/180
[#185]: https://github.com/FredM67/PVRouter-3-phase/pull/185
[#226]: https://github.com/FredM67/PVRouter-3-phase/pull/226
[#234]: https://github.com/FredM67/PVRouter-3-phase/pull/234
[#237]: https://github.com/FredM67/PVRouter-3-phase/pull/237
[#238]: https://github.com/FredM67/PVRouter-3-phase/pull/238
[#241]: https://github.com/FredM67/PVRouter-3-phase/pull/241
[#242]: https://github.com/FredM67/PVRouter-3-phase/pull/242
[#259]: https://github.com/FredM67/PVRouter-3-phase/pull/259
[#288]: https://github.com/FredM67/PVRouter-3-phase/pull/288
[#289]: https://github.com/FredM67/PVRouter-3-phase/pull/289
[#290]: https://github.com/FredM67/PVRouter-3-phase/pull/290
[#292]: https://github.com/FredM67/PVRouter-3-phase/pull/292
