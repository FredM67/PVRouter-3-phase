# CT recorder in PVRouter-1-phase Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The same CT recorder (sketch and Python tool) in PVRouter-3-phase and PVRouter-1-phase, the
analysis naming the settings of the recorded firmware and CT, 1-phase with builds for CT1 and CT2.

**Architecture:** Two branches. First, in PVRouter-3-phase (worktree `D:/Git/IoT/pvr-wt/ctr-1p`,
branch `feat/ct-recorder-single-phase`): the analysis reads `router`/`board`/`pair` from the header,
the shared files lose what ties them to one repository, the single-phase builds leave 3-phase. Then,
in PVRouter-1-phase (new worktree `D:/Git/IoT/pvr-wt/ctr-1p-1p`, branch `feat/ct-recorder` from
1-phase `origin/dev`): the shared files copied byte for byte, its own `platformio.ini`, READMEs and
CI job.

**Tech Stack:** C++17 / Arduino (PlatformIO, ATmega328P), Unity native tests, Python 3 + numpy +
pytest, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-11-28-ct-recorder-single-phase-design.md`

## Global Constraints

- Shared files, identical in both repositories: `dev/CtRecorder/{main.cpp,burst_pattern.h,chain_layout.h,frame.h,ring_buffer.h,sample_path.h}`, `dev/CtRecorder/test/**`, `analysis/ct_recorder/**`. Only `dev/CtRecorder/platformio.ini` and `dev/CtRecorder/README*.md` differ.
- No firmware change (`Mk2_*phase_RFdatalog_temp/` untouched in both repositories).
- Header strings, as `main.cpp` writes them: router `THREE_PHASE` / `SINGLE_PHASE`; board `OLD` / `OLD_SEG` / `OLD_OLED` / `NEW`; pair `GRID` / `DIVERTED`.
- Setting names printed: 3-phase `lpf_gain` / `alpha`; single-phase CT1 `lpf_gainOldBoard` / `alphaOldBoard` (`OLD_SEG`, `OLD_OLED`) and `lpf_gainNewBoard` / `alphaNewBoard` (`NEW`); single-phase CT2: no `calibration.h` lines, the filter found printed for information with the words "the firmware has no CT2 filter". A header without `board` or `pair`: the 3-phase names.
- 1-phase builds: `single_phase_old_seg`, `single_phase_old_oled`, `single_phase_new` (CT1) and `single_phase_old_seg_ct2`, `single_phase_old_oled_ct2`, `single_phase_new_ct2` (`-D CTR_PAIR=DIVERTED`). 3-phase keeps `three_phase_old`, `three_phase_new`.
- Warning-free builds; clang-format 18.1.8 on C++; conventional commits ending with `Co-Authored-By: Claude <noreply@anthropic.com>`; PRs to `dev`; never commit `version.h` or `.vscode/extensions.json`.
- French READMEs: no-break space U+00A0 before `:` `;` `?` `!`; edit them with Python scripts in files (`encoding="utf-8", newline=""`, `chr(0xA0)`), then check for control characters before committing.
- gcc, pio and pytest run in WSL (`MSYS_NO_PATHCONV=1 wsl bash /mnt/d/Git/IoT/pvr-wt/scratch/<script>.sh`, PATH with `$HOME/.platformio/penv/bin:$HOME/.local/bin`); git only from Git Bash.

## Review Focus

1. A recording made before this change (no `board`/`pair` lines, or `router 3-phase` from old synthetic files): the analysis still runs and prints the 3-phase names. Test in Task 1.
2. `--compare` of two CT2 recordings: the verdict must take the same CT2 path as `analyse` (no `calibration.h` lines). Test in Task 1.
3. A CT2 recording where no filter helps (gain 0): "no filter needed", no CT2 note needed but harmless. Test in Task 1.
4. The Python tests run from either repository: the firmware folder found by pattern, and a clear failure when none or two match. Test in Task 2.
5. The 1-phase copy drifting from the 3-phase one on the day it lands: Task 5 compares the files byte for byte against the 3-phase branch.

---

### Task 1: Setting names from the header (3-phase branch)

**Files:**
- Modify: `analysis/ct_recorder/analyse.py` (`calibration_lines`, `verdict`, `analyse`, `compare`)
- Modify: `analysis/ct_recorder/synthetic.py` (`make_recording`: `router`, `board`, `pair` parameters)
- Test: `analysis/ct_recorder/tests/test_analyse.py`

**Interfaces:**
- Produces: `filter_settings(header: dict) -> tuple[str, str] | None` in `analyse.py`: `(gain_name, alpha_name)`, or `None` for single-phase CT2.
- Produces: `calibration_lines(alpha, gain, coefficients=None, names=("lpf_gain", "alpha"))`; `verdict(..., names=("lpf_gain", "alpha"))` where `names=None` means CT2.
- Produces: `make_recording(..., router=None, board="OLD", pair="GRID")`; `router=None` means `THREE_PHASE` at 624 µs, `SINGLE_PHASE` otherwise.

- [ ] **Step 1: Write the failing tests**

```python
@pytest.mark.parametrize("header, expected", [
    ({"router": "THREE_PHASE", "board": "OLD", "pair": "GRID"}, ("lpf_gain", "alpha")),
    ({"router": "THREE_PHASE", "board": "NEW", "pair": "GRID"}, ("lpf_gain", "alpha")),
    ({"router": "SINGLE_PHASE", "board": "OLD_SEG", "pair": "GRID"}, ("lpf_gainOldBoard", "alphaOldBoard")),
    ({"router": "SINGLE_PHASE", "board": "OLD_OLED", "pair": "GRID"}, ("lpf_gainOldBoard", "alphaOldBoard")),
    ({"router": "SINGLE_PHASE", "board": "NEW", "pair": "GRID"}, ("lpf_gainNewBoard", "alphaNewBoard")),
    ({"router": "SINGLE_PHASE", "board": "NEW", "pair": "DIVERTED"}, None),
    ({"router": "3-phase"}, ("lpf_gain", "alpha")),  # an older recording
    ({}, ("lpf_gain", "alpha")),
])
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
```

Add end-to-end tests: `make_recording(..., spacing_us=312, i_delay_us=208, board="NEW", pair="DIVERTED")`, then `analyse.analyse(path)` and `analyse.compare(off, on)` (capture stdout with `capsys`): neither prints `inline constexpr`; a `board="OLD_SEG", pair="GRID"` recording at 312 µs that needs a filter prints `lpf_gainOldBoard`.

- [ ] **Step 2: Run them to verify they fail**

Run (WSL, from `analysis/`): `python -m pytest ct_recorder/tests/test_analyse.py -k "settings or names or ct2" -v`
Expected: FAIL, `AttributeError: module ... has no attribute 'filter_settings'`.

- [ ] **Step 3: Implement**

`filter_settings` is a lookup on `(router, board, pair)` with the 3-phase names as the default.
`verdict(names=None)` keeps today's figures and threshold; when a filter is needed it returns
`"filter would help (<figures>), for information: alpha <a>, gain <g>; the firmware has no CT2 filter"`
(alpha with `_shortest`-style text as `calibration_lines` gives). `analyse()` and `compare()` pass
`filter_settings(rec.header)` (for `compare`, the filter-on recording's header).
`make_recording` writes `router`, `board`, `pair` with the sketch's strings; update the docstring
of `calibration_lines` (no firmware folder named).

- [ ] **Step 4: Run the whole Python suite**

Run: `python -m pytest ct_recorder/tests -q`
Expected: all pass (the existing tests unchanged, apart from header strings if any test reads them).

- [ ] **Step 5: Commit**

`feat: the CT recorder's analysis names the settings of the recorded firmware and CT`

### Task 2: Shared files without repository ties (3-phase branch)

**Files:**
- Modify: `analysis/ct_recorder/tests/conftest.py` (`-I` to the firmware folder found by pattern)
- Modify: comments naming `Mk2_3phase_RFdatalog_temp` in `dev/CtRecorder/main.cpp:30`, `dev/CtRecorder/sample_path.h:6`, `dev/CtRecorder/test/host/golden_main.cpp:13`, `analysis/ct_recorder/*.py` (say "the router firmware" / "the firmware folder")
- Test: `analysis/ct_recorder/tests/test_firmware_path.py` (or a new `test_conftest.py`)

**Interfaces:**
- Produces: `firmware_dir(repo: Path) -> Path` in `conftest.py`: the single directory matching `Mk2_*phase_RFdatalog_temp` under `repo`; raises with a message naming the pattern when none or several match.

- [ ] **Step 1: Write the failing test**

```python
def test_firmware_dir_found_by_pattern(tmp_path):
    (tmp_path / "Mk2_1phase_RFdatalog_temp").mkdir()
    assert firmware_dir(tmp_path).name == "Mk2_1phase_RFdatalog_temp"

def test_firmware_dir_refuses_none_or_two(tmp_path):
    with pytest.raises(RuntimeError, match="Mk2_\\*phase_RFdatalog_temp"):
        firmware_dir(tmp_path)
    (tmp_path / "Mk2_1phase_RFdatalog_temp").mkdir()
    (tmp_path / "Mk2_3phase_RFdatalog_temp").mkdir()
    with pytest.raises(RuntimeError):
        firmware_dir(tmp_path)
```

- [ ] **Step 2: Run, verify it fails** (`ImportError`/`NameError` on `firmware_dir`).
- [ ] **Step 3: Implement `firmware_dir`, use it for the golden program's `-I`, edit the comments.** Code unchanged otherwise.
- [ ] **Step 4: Verify**: `python -m pytest ct_recorder/tests -q` all pass (the golden tests run, not skipped, in WSL); `pio test --project-dir dev/CtRecorder -e native` passes; `grep -rn "Mk2_3phase" dev/CtRecorder analysis/ct_recorder --include=*.py --include=*.cpp --include=*.h` prints nothing.
- [ ] **Step 5: Commit**: `refactor: the CT recorder's shared files name no repository`

### Task 3: 3-phase builds, CI and READMEs (3-phase branch)

**Files:**
- Modify: `dev/CtRecorder/platformio.ini` (remove the three `single_phase_*` envs; the comment on `CTR_ROUTER`/`CTR_BOARD`/`CTR_PAIR` stays)
- Modify: `.github/workflows/build.yml:208` (build `-e three_phase_old -e three_phase_new` only)
- Modify: `dev/CtRecorder/README.md`, `README.en.md`: the env table keeps the two 3-phase rows; a line says the single-phase router's recorder (CT1 and CT2) is in PVRouter-1-phase (full URL `https://github.com/FredM67/PVRouter-1-phase/tree/dev/dev/CtRecorder`); a short "Shared files" section lists the identical files (Global Constraints) and says a change goes to both repositories; the analysis section says which setting names it prints.
- Modify: `CLAUDE.md` (root) only if its CT recorder row names the single-phase builds (check; otherwise leave).

- [ ] **Step 1: Edit, then build**: `pio run --project-dir dev/CtRecorder -e three_phase_old -e three_phase_new` succeeds, no warning from the sketch's files; `pio test --project-dir dev/CtRecorder -e native` passes (the single-phase layout tests still run).
- [ ] **Step 2: Check** `grep -rn "single_phase_" dev/CtRecorder .github` prints nothing; the French README has no control characters.
- [ ] **Step 3: Commit**: `chore: the CT recorder's single-phase builds move to PVRouter-1-phase`
- [ ] **Step 4: Push and open the 3-phase PR to `dev`** (body in a file, ends with the 🤖 line; says the 1-phase PR follows and copies the shared files). Check with `gh pr list --head feat/ct-recorder-single-phase` first that none exists.

### Task 4: The recorder in PVRouter-1-phase (1-phase branch)

**Files:**
- Create: the shared files, copied from the 3-phase branch head (`git -C <3p worktree> show HEAD:<path>` into the 1-phase worktree, byte for byte)
- Create: `dev/CtRecorder/platformio.ini`: the 3-phase one with `-I ../../Mk2_1phase_RFdatalog_temp` (in `[hw]` and `[env:native]`), `default_envs = single_phase_new`, the six envs of Global Constraints, no 3-phase env
- Create: `dev/CtRecorder/README.md`, `README.en.md`: adapted from the 3-phase ones (the six envs, CT1 and CT2, the 312 µs spacing, the setting names, CT2 has no firmware filter, the shared-files section pointing to PVRouter-3-phase by full URL, upload example `pio run -e single_phase_new -t upload`)
- Modify: `.gitignore` (root): the "Python artifacts" block of the 3-phase root `.gitignore`, plus `.pytest_cache/` if 3-phase lacks it
- Modify: `.github/workflows/build.yml`: a `ct-recorder` job as 3-phase's (`build.yml:200-219`): build the six envs, `pio test -e native`, pip install the requirements, `python -m pytest ct_recorder/tests` from `analysis/`
- Modify: the spell-check word list of 1-phase if `spell-check.yml` flags words of the new text
- Modify: root `CLAUDE.md` and `README`s of 1-phase: a row for `dev/CtRecorder/`, `analysis/ct_recorder/` as 3-phase's root `CLAUDE.md` has; NOTICE unchanged (the tool is Frédéric's)
- Modify: `CHANGELOG.md` of 1-phase, "Added": the CT recorder

- [ ] **Step 1: Copy, then compare**: for every shared file, `cmp` against the 3-phase branch head prints nothing.
- [ ] **Step 2: Build and test (WSL)**: `pio run --project-dir dev/CtRecorder` for each of the six envs succeeds without warning from the sketch's files; `pio test --project-dir dev/CtRecorder -e native` passes; `python -m pytest ct_recorder/tests -q` from `analysis/` passes, golden tests included (they build against `Mk2_1phase_RFdatalog_temp`).
- [ ] **Step 3: Check** the CT2 envs' header: `grep -c "CTR_PAIR=DIVERTED" dev/CtRecorder/platformio.ini` is 3; clang-format 18 on the copied C++ changes nothing; the French README has no control characters.
- [ ] **Step 4: Commit** (`feat: the CT recorder, from PVRouter-3-phase, with CT2 builds`), then push and open the PR to 1-phase `dev`, linking the 3-phase PR and saying the shared files are those of its head commit.

### Task 5: Byte-for-byte check before merging

- [ ] **Step 1:** After both PRs are green, compare every shared file of the 1-phase branch head with the 3-phase branch head (`cmp`); any difference is fixed in the branch that is behind, and the check rerun.
- [ ] **Step 2:** Report both PR URLs and CI states (from `gh pr checks`, not from memory).
