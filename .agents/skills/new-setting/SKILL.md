---
name: new-setting
description: Use when adding, renaming or changing the meaning of a user setting of the router firmware (anything in config.h, config_rf.h or calibration.h that users edit), or a new allowed value of an existing one, or adding, removing or changing a check or a limit in validation.h, before writing the change.
---

# Adding a user setting

A user setting is not done when the firmware builds: users reach it through `config.h`, the
browser configurator and the documentation, and a wrong value must be refused at compile time.
Every step below has broken at least once when left out. Make one todo per line of the checklist.

## Checklist

1. **`config.h` (or `config_rf.h`, `calibration.h`)**: the setting with a working default and a
   comment saying what it does, its unit and its allowed range. Keep the narrow types
   (`uint8_t`, ...); a loop over a count that can be 0 is written with `!=`.
2. **`validation.h`**: a `static_assert` for every wrong value (range, wrong combination with
   other settings, pin conflicts). The message names the setting and says what is allowed:
   it is what the user sees.
3. **`scripts/ci/compile-fail/NN-name.sh`**: one case per new check, numbered in the group of
   its neighbours, plus a case that builds at the limit when the limit is easy to get wrong:
   ```bash
   # More than 65534 seconds.
   replace 'ROTATION_AFTER_SECONDS{ 8UL * 3600UL }' 'ROTATION_AFTER_SECONDS{ 65535UL }'
   expect='ROTATION_AFTER_SECONDS cannot exceed 65534 seconds'
   ```
   `replace` needs the old text exactly once among the shipped `config*.h`
   (`replace_calibration` for `calibration.h`); an empty `expect` means the build must succeed.
   Run `bash scripts/ci/compile-fail.sh` (all cases, WSL on Windows).
4. **Native tests** (`Mk2_3phase_RFdatalog_temp/test/native/`): the logic the setting drives,
   in a new `test_<feature>` folder or an existing one; `test_config_h` when the setting changes
   what `config.h` parses to. `pio test -e native` (WSL on Windows).
5. **Firmware build**: `pio run -e basic` stays warning-free, and the flash/RAM change is
   noted in the PR. If the setting touches what the ADC interrupt runs, stop and follow the
   `isr-change` skill.
6. **Configurator** (`configurator/`), the same setting with the same name and limits. It must
   always match exactly what the firmware accepts, no stricter and no looser; this step also
   applies when only a check or a limit of `validation.h` changes, with no new setting:
   - `model.js`: the field and its default (the same as `config.h`);
   - `generate.js`: written into `config.h` exactly as a user would write it;
   - `validate.js`: the same checks as `validation.h`, same limits, so the page refuses what
     the compiler refuses;
   - `i18n.js`: labels and help in every language; `app.js`: the input, with the same
     `min`/`max` as the check (limits live in `LIMITS` of `model.js`, not as numbers in `app.js`);
   - tests in `configurator/test/*.test.js` (`node --test configurator/test/*.test.js`), and a
     preset in `test/presets/` if no existing one exercises the setting
     (`bash configurator/test/compile-presets.sh` builds them all).
7. **Docs in this repository**: an entry in `CHANGELOG.md`; `Readme.md` and `Readme.en.md`
   only if the setting changes a feature they describe (they do not list settings).
8. **User documentation** (FredM67/Mk2PVRouter, French): a page or a section for the
   setting, in a PR there or an issue that this PR links to. A setting nobody can find is a
   support question waiting to happen.
9. **Single-phase parity**: `Mk2_1phase_RFdatalog_temp` of PVRouter-1-phase uses the same
   setting names, meaning and syntax. Port the change there, or say in the PR why it is not
   ported (or not portable).
10. **Commit**: `feat:`, or `feat!:` when existing `config.h` files stop building or change
    meaning (a renamed setting, a new required field in a struct initialiser); then the
    CHANGELOG entry says what users must change.

## Common mistakes

| Mistake | What it costs |
|---|---|
| A check in `validation.h` but none in `validate.js` | The configurator writes a `config.h` that does not build |
| A limit changed in `validation.h` only | The configurator keeps the old rule: it refuses what builds, or offers what does not (the 9-load limit was IoT-only in `validate.js`, and the load field went to 12) |
| A check with no compile-fail case | It can stop firing unnoticed; a case also catches a check that refuses good values |
| A default in `model.js` that differs from `config.h` | A configurator user gets different behaviour from a manual user |
| A renamed setting committed as `feat:` | Users' old `config.h` breaks with no warning in the changelog |
| A new member in the middle of a struct initialiser | Every existing aggregate initialiser shifts silently; add at the end or add a `static_assert` |
| Docs left for later | The setting ships undocumented in the French user docs |
