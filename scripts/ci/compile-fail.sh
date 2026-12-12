#!/usr/bin/env bash
# Builds the router with settings that must be refused, and checks that the compiler refuses
# each one with the expected static_assert message: a check that lets a wrong setting
# through, or rejects a good one, shows up here instead of on someone's water heater.
#
# Each case in compile-fail/*.sh edits the shipped config*.h with 'replace' (calibration.h with
# 'replace_calibration', utils_rf.h with 'replace_rf_pins') and the helpers below, and sets
# 'expect' to a part of the static_assert message. An empty 'expect' means the settings are
# good and the build must succeed.
#
# 'expect' is looked for in the compiler's own error lines only (gcc: '<file>:<line>:<col>:
# error: static assertion failed: <message>', also '#error' and ordinary errors), never in
# the source lines gcc echoes under them, nor in notes: the echo of a failing static_assert
# carries the text of its message, and of the other asserts on nearby lines, so matching the
# whole log would let a case pass without its own check ever firing.
#
# Usage: compile-fail.sh [case.sh...]   (default: every case)
# PIO can point to PlatformIO.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
PIO=${PIO:-pio}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

src="$work/Mk2_3phase_RFdatalog_temp"
mkdir -p "$src"
(cd "$repo/Mk2_3phase_RFdatalog_temp" && tar --exclude=./.pio -cf - .) | (cd "$src" && tar -xf -)
mkdir -p "$work/shipped"
cp "$src"/config*.h "$src"/calibration.h "$src"/utils_rf.h "$work/shipped/"

# Replaces 'old' by 'new' in the files given; 'old' must appear exactly once among them, so a
# case can't go stale silently when the shipped settings change.
replace_in() {
  local old=$1 new=$2 f content rest found=0 target=
  shift 2
  for f in "$@"; do
    content=$(<"$f")
    rest=${content//"$old"/}
    found=$((found + (${#content} - ${#rest}) / ${#old}))
    if [ "$content" != "$rest" ]; then target=$f; fi
  done
  if [ "$found" -ne 1 ]; then
    echo "replace: '$old' found $found times in $*, expected once"
    stale=1
    return 0
  fi
  content=$(<"$target")
  printf '%s\n' "${content/"$old"/"$new"}" > "$target"
}

# ... in config*.h
replace() {
  replace_in "$1" "$2" "$src"/config*.h
}

# ... in calibration.h
replace_calibration() {
  replace_in "$1" "$2" "$src/calibration.h"
}

# ... in utils_rf.h (the RFM69 pins, fixed by the PCB)
replace_rf_pins() {
  replace_in "$1" "$2" "$src/utils_rf.h"
}

dual_tariff_on() {
  replace 'DUAL_TARIFF{ false }' 'DUAL_TARIFF{ true }'
  replace 'dualTariffPin{ unused_pin }' 'dualTariffPin{ 8 }'
}

relays_on() {
  replace 'RELAY_DIVERSION{ false }' 'RELAY_DIVERSION{ true }'
  replace '{ unused_pin, 100, 200, 1, 1 }' '{ 11, 100, 200, 1, 1 }'
  replace '{ unused_pin, 300, 400, 1, 1 }' '{ 12, 300, 400, 1, 1 }'
  replace '{ unused_pin, 500, 600, 1, 1 }' '{ 13, 500, 600, 1, 1 }'
}

temperature_on() {
  replace 'TEMP_SENSOR_PRESENT{ false }' 'TEMP_SENSOR_PRESENT{ true }'
  replace 'temperatureSensing{ unused_pin,' 'temperatureSensing{ 3,'
}

# An error diagnostic: starts with 'file:line:col: ', the way gcc writes it (an echoed source
# line is indented or numbered, and a note says 'note:').
error_line='^[^[:space:]][^[:space:]]*:[0-9]+:([0-9]+:)? (fatal )?error: '

cases=("$@")
[ ${#cases[@]} -eq 0 ] && cases=("$here"/compile-fail/*.sh)

failed=0
for case in "${cases[@]}"; do
  name=$(basename "$case" .sh)
  cp "$work/shipped"/config*.h "$work/shipped"/calibration.h "$work/shipped"/utils_rf.h "$src/"
  expect=
  stale=0
  echo "::group::$name"
  # shellcheck source=/dev/null
  source "$case"
  if [ $stale -ne 0 ]; then
    echo "::error::$name: the case no longer applies to the shipped config"
    failed=1
    echo "::endgroup::"
    continue
  fi
  if "$PIO" run -d "$src" -e basic > "$work/log" 2>&1; then
    built=1
  else
    built=0
  fi
  if [ -z "$expect" ]; then
    if [ $built -eq 1 ]; then
      result="ok: builds"
    else
      cat "$work/log"
      result="FAILED: should build"
    fi
  elif [ $built -eq 1 ]; then
    result="FAILED: built, should be refused with '$expect'"
  elif grep -E "$error_line" "$work/log" > "$work/errors"; grep -qF -- "$expect" "$work/errors"; then
    result="ok: refused"
  else
    cat "$work/errors" 2>/dev/null; [ -s "$work/errors" ] || cat "$work/log"
    result="FAILED: refused, but without '$expect'"
  fi
  echo "::endgroup::"
  echo "$name: $result"
  case $result in FAILED*)
    echo "::error::$name: ${result#FAILED: }"
    failed=1
    ;;
  esac
done
exit $failed
