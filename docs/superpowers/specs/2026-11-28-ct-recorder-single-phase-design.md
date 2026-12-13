# CT recorder in PVRouter-1-phase: design

## Intent

The CT recorder (`dev/CtRecorder`, `analysis/ct_recorder`) measures whether a CT needs the
firmware's CT filter, and finds `alpha`/`gain` when it does. It lives in PVRouter-3-phase only,
although it already knows the single-phase chain. Single-phase users should find it in their own
repository, and be able to record CT2 as well as CT1 without editing `platformio.ini`.

## Goals

- The same tool in both repositories: sketch, its native tests, the Python tool and its tests are
  identical files. Only `platformio.ini` (builds, firmware folder) and the READMEs differ.
- PVRouter-1-phase builds six sketches: the three boards (`OLD_SEG`, `OLD_OLED`, `NEW`) x the two
  CTs (`GRID` = CT1, `DIVERTED` = CT2). PVRouter-3-phase keeps `three_phase_old` and `three_phase_new`.
- The analysis prints the settings of the recorded firmware, from the recording's header:
  - 3-phase: `lpf_gain` / `alpha`, as today;
  - single-phase CT1: `lpf_gainOldBoard` / `alphaOldBoard` on `OLD_SEG` and `OLD_OLED`,
    `lpf_gainNewBoard` / `alphaNewBoard` on `NEW`;
  - single-phase CT2: the measurement (CT time constant, errors, verdict), and a line saying the
    firmware has no CT2 filter, instead of `calibration.h` lines.
- CI of PVRouter-1-phase builds every sketch, runs the native tests and the Python tests, as the
  `ct-recorder` job of PVRouter-3-phase does.

## Non-goals

- No CT2 filter in the firmware (decided: not worth it). No firmware change at all.
- No automatic check across the two repositories that the copies match.

## Constraints

- The sketch includes the firmware's `ct_filter.h`; in each repository it takes its own firmware's
  (`Mk2_1phase_RFdatalog_temp` or `Mk2_3phase_RFdatalog_temp`). The two `ct_filter.h` differ in
  comments only today.
- `sample_path.h` mirrors the firmware's voltage path. Checked on 2026-11-28: in both firmwares'
  `dev`, `processVoltageRawSample()` and `confirmPolarity()` are identical and
  `PERSISTENCE_FOR_POLARITY_CHANGE` is 1, so the shared file fits both. If a later firmware change
  makes them differ, `sample_path.h` follows the firmware in both repositories.
- Repository rules: warning-free build, clang-format 18, conventional commits, PRs to `dev`,
  French and English READMEs (no-break spaces in French).

## Approaches

- **A. The same files in both repositories (chosen).** Only the build file and the READMEs differ;
  the header tells the analysis what it recorded. Cost: two copies kept identical by hand.
- B. Two trimmed copies, each with its own router only: simpler each, but they drift, and a fix in
  one has to be rewritten for the other.
- C. The tool stays in PVRouter-3-phase, PVRouter-1-phase links to it: least work, but a
  single-phase user has to clone the other repository.

## Decided

- Approach A, chosen by the user. Recorder only, no firmware change (user).
- The files that are identical: `main.cpp`, `burst_pattern.h`, `chain_layout.h`, `frame.h`,
  `ring_buffer.h`, `sample_path.h`, `test/**`, and `analysis/ct_recorder/**`. Anything
  repository-specific in them goes: the Python tests find the firmware folder themselves
  (`Mk2_*phase_RFdatalog_temp` at the repository root), comments name "the router firmware"
  rather than one folder.
- The analysis keys on the header lines `router`, `board` and `pair` the sketch already writes.
  The synthetic recordings of the tests write the same values the sketch writes.
- Both READMEs say the files are kept identical with the other repository, and which files.
- PVRouter-3-phase changes too: the shared files as above, the CT2 builds are not added there
  (its single-phase builds go: they belong to PVRouter-1-phase now), the README points
  single-phase users to PVRouter-1-phase.
- Order: the PVRouter-3-phase PR first (the shared files change there), then the
  PVRouter-1-phase PR copies them.

## Settled after the builder check (my calls, for the user to check)

- **Include path.** Each `platformio.ini` (sketch builds and `native` env) has `-I` to its own
  firmware folder: that is the accepted difference. The Python tests (`conftest.py`) find the
  firmware folder by the pattern `Mk2_*phase_RFdatalog_temp` at the repository root, so they
  stay identical.
- **PVRouter-3-phase keeps the single-phase code.** `chain_layout.h` keeps both routers, and its
  native tests keep the single-phase cases, so 3-phase CI still tests that code; only the
  `single_phase_*` builds leave 3-phase `platformio.ini` and the `ct-recorder` job of `build.yml`.
- **Header values.** The analysis reads the strings `main.cpp` writes (`CTR_STR` of the enums:
  `THREE_PHASE`/`SINGLE_PHASE`, `OLD`/`OLD_SEG`/`OLD_OLED`/`NEW`, `GRID`/`DIVERTED`).
  `synthetic.py` takes the board and the pair as parameters and writes the same strings. A
  recording without `board` or `pair` (an older recording) gets the 3-phase names, as today.
- **CT2 verdict.** The verdict and the filter found are still printed, labelled for information:
  "the firmware has no CT2 filter". The CT time constant and the errors as for CT1. This tells a
  user how much a CT2 filter would bring, should the question come back.
- **1-phase scaffolding.** `analysis/ct_recorder` and `dev/CtRecorder` are new folders in
  PVRouter-1-phase. Its root `.gitignore` gains the Python lines of 3-phase's
  (`__pycache__/` and its neighbours) and `.pytest_cache/`. The new text passes 1-phase's spell-check (dictionary entries added where needed) and
  the C++ its clang-format.
- **READMEs.** The single-phase README is adapted from the 3-phase one, French with no-break
  spaces, and English. The tool is a development sketch, not a user setting: no page in the
  documentation repository.

## Left to the builder

- How the analysis names the settings (a small table keyed on router/board/pair).
- Whether CT2's larger lead (V converted two conversions before CT2, ~208 us) needs the analysis's
  shift limit changed: today a 5 ms CT on CT2 sits just past `SHIFT_MAX_S` and is clamped with a
  warning (test `single_phase_CT2`). Change it only with a test showing why.
- The single-phase README: the 3-phase one adapted (envs, CT1/CT2, the setting names, CT2 has no
  filter in the firmware), in French and English.
