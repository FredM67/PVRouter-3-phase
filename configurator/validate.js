/*
 * PVRouter configurator - checks of a configuration.
 *
 * Mirrors the static_asserts of Mk2_3phase_RFdatalog_temp/validation.h, so that what the page
 * accepts also compiles, and adds what the compiler cannot see: the mk2Wifi wiring, the
 * remote units' own pins, settings that compile but make no sense.
 *
 * Each problem: { level: 'error' | 'warning', key, params, field }. 'key' is an i18n key
 * (i18n.js), 'field' the setting to highlight.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
(function (root, factory) {
  if (typeof module === 'object' && module.exports) module.exports = factory(require('./model.js'));
  else root.PVRValidate = factory(root.PVRModel);
})(typeof self !== 'undefined' ? self : this, function (M) {
  'use strict';

  const isInt = (v) => Number.isInteger(v);
  const inRange = (v, lo, hi) => isInt(v) && v >= lo && v <= hi;
  const isRouterPin = (p) => inRange(p, 2, 13);

  function validate(m) {
    const out = [];
    const error = (key, field, params) => out.push({ level: 'error', key, field, params: params || {} });
    const warning = (key, field, params) => out.push({ level: 'warning', key, field, params: params || {} });

    // ---- general (config_system.h) ----
    if (m.supplyFrequency !== 50 && m.supplyFrequency !== 60) error('err.frequency', 'supplyFrequency');
    if (!inRange(m.datalogPeriod, 1, 30)) error('err.datalogPeriod', 'datalogPeriod');
    if (!inRange(m.requiredExport, -32768, 32767)) error('err.requiredExport', 'requiredExport');
    if (!inRange(m.diversionStartThreshold, 0, 32767)) error('err.diversionStart', 'diversionStartThreshold');
    if (!M.SERIAL_OUTPUTS.includes(m.serialOutput)) error('err.serialOutput', 'serialOutput');
    if (!M.PCB_VERSIONS.includes(m.pcbVersion)) error('err.pcbVersion', 'pcbVersion');
    if (m.calibrationMode) warning('warn.calibration', 'calibrationMode');

    // ---- calibration helper: readings that would give a wrong correction ----
    if (m.calibrationMode) {
      const c = m.calibration;
      for (const [kind, readings, current] of [
        ['power', c.power, c[M.calValuesOf(m).power.key]],
        ['voltage', c.voltage, c[M.calValuesOf(m).voltage.key]],
      ]) {
        readings.forEach(({ router, meter }, i) => {
          const params = { phase: i + 1 };
          if (router === null || meter === null) return;
          if (kind === 'power' && router <= 0) return warning('warn.calProbe', 'calibration', params);
          if (router <= 0 || meter <= 0) return warning('warn.calReading', 'calibration', params);
          if (!(current[i] > 0)) return warning('warn.calCurrent', 'calibration', params);
          if (kind === 'power' && router < 300) warning('warn.calLowPower', 'calibration', params);
          const ratio = meter / router;
          if (ratio < 0.5 || ratio > 2) warning('warn.calRatio', 'calibration', { ...params, ratio: ratio.toFixed(2) });
        });
      }
    }

    if (m.calibrationMode && M.ctRatingUsed(m) && m.calibration.file)
      m.calibration.ctRating.forEach((a, i) => {
        if (!(a > 0)) warning('warn.calCtRating', 'calibration', { phase: i + 1 });
      });

    // ---- load map ----
    const n = m.loads.length;
    if (n < 1) error('err.noLoad', 'loads');
    m.loads.forEach((l, i) => {
      const field = `loads.${i}`;
      if (l.type === 'local') {
        if (!isRouterPin(l.pin)) error('err.loadPin', field, { load: i + 1 });
      } else if (l.type === 'remote') {
        if (!inRange(l.unit, 1, M.LIMITS.MAX_REMOTE_UNITS)) error('err.loadUnit', field, { load: i + 1, max: M.LIMITS.MAX_REMOTE_UNITS });
        if (l.led !== null && l.led !== undefined && !isRouterPin(l.led)) error('err.loadLed', field, { load: i + 1 });
      } else error('err.loadType', field, { load: i + 1 });
    });
    const remote = M.remoteLoadCount(m);
    if (remote > M.LIMITS.MAX_REMOTE_LOADS) error('err.tooManyRemote', 'loads', { max: M.LIMITS.MAX_REMOTE_LOADS });
    const units = Math.min(M.remoteUnitsUsed(m), M.LIMITS.MAX_REMOTE_UNITS); // more: reported above
    for (let u = 1; u < units; ++u) if (!M.loadsOfUnit(m, u)) warning('warn.unitGap', 'loads', { unit: u });

    // priorities: a permutation of 0..n-1
    const prio = m.priorities || [];
    if (prio.length !== n || new Set(prio).size !== n || prio.some((p) => !inRange(p, 0, n - 1))) error('err.priorities', 'priorities');

    // ---- control pins ----
    const needPin = (enabled, p, key, field) => {
      if (enabled && !isRouterPin(p)) error(key, field);
    };
    needPin(m.diversion.enabled, m.diversion.pin, 'err.diversionPin', 'diversion');
    needPin(m.routerOff.enabled, m.routerOff.pin, 'err.routerOffPin', 'routerOff');
    needPin(m.rotation.mode === 'PIN', m.rotation.pin, 'err.rotationPin', 'rotation');
    needPin(M.tempSensorPresent(m) && m.pcbVersion === 'OLD', m.temperature.pin, 'err.tempPin', 'temperature');
    needPin(m.watchdog.enabled, m.watchdog.pin, 'err.watchdogPin', 'watchdog');
    needPin(m.dualTariff.enabled, m.dualTariff.pin, 'err.dualTariffPin', 'dualTariff');
    if (!M.ROTATION_MODES.includes(m.rotation.mode)) error('err.rotationMode', 'rotation');
    if (M.rotationDelayShown(m) && !M.rotationDelayValid(m.rotation.afterSeconds)) error('err.rotationAfter', 'rotation');
    // rotation groups (validation.h): with rotation OFF, rotationGroups is written empty
    if (m.rotation.mode !== 'OFF') {
      const groups = m.rotation.groups || [];
      const seen = new Set();
      let twice = false;
      if (!groups.length) error('err.rotationNoGroup', 'rotation');
      groups.forEach((g, i) => {
        const group = i + 1;
        const missing = g.find((l) => !inRange(l, 0, n - 1));
        if (missing !== undefined) return error('err.rotationNotALoad', 'rotation', { group, load: missing + 1 });
        if (new Set(g).size < 2) error('err.rotationGroupSmall', 'rotation', { group });
        for (const l of g) {
          if (seen.has(l)) twice = true;
          seen.add(l);
        }
        if (new Set(g.map((l) => m.loads[l].type === 'local' ? 0 : m.loads[l].unit)).size > 1) error('err.rotationGroupMixed', 'rotation', { group });
      });
      if (twice) error('err.rotationLoadTwice', 'rotation');
    }

    // ---- relays ----
    const relays = m.relays.enabled ? m.relays.list : [];
    if (m.relays.enabled) {
      if (!relays.length) error('err.noRelay', 'relays');
      if (60 % m.datalogPeriod !== 0) error('err.datalogDivides60', 'datalogPeriod');
      if (!inRange(m.relays.filterDelay, 1, 10)) error('err.filterDelay', 'relays');
      // the EWMA must span 5 to 255 datalogs (validation.h): its count is 8 bits
      else if (Math.floor((m.relays.filterDelay * 60) / m.datalogPeriod) < 5) error('err.filterTooShort', 'relays');
      else if (Math.floor((m.relays.filterDelay * 60) / m.datalogPeriod) > 255) error('err.filterTooLong', 'relays');
      relays.forEach((r, i) => {
        const field = `relays.${i}`;
        if (!isRouterPin(r.pin)) error('err.relayPin', field, { relay: i + 1 });
        if (!inRange(r.surplus, 1, 32767)) error('err.relaySurplus', field, { relay: i + 1 });
        if (!inRange(r.import, -32767, 32767)) error('err.relayImport', field, { relay: i + 1 });
        if (!inRange(r.minOn, 0, 1092) || !inRange(r.minOff, 0, 1092)) error('err.relayMinTime', field, { relay: i + 1 });
      });
    }

    // ---- what an override pin or a boost forces (validation.h: targetsAreOutputs) ----
    const checkTargets = (t, field, index, keys) => {
      if (typeof t === 'string') {
        if (!M.OVERRIDE_GROUPS.includes(t)) error(keys.targets, field, { index });
        if (t === 'ALL_RELAYS' && !m.relays.enabled) error(keys.noRelay, field, { index });
        if (keys.nothing && t === 'ALL_REMOTE_LOADS' && !remote) warning(keys.nothing, field, { index });
        if (keys.nothing && t === 'ALL_LOCAL_LOADS' && remote === n) warning(keys.nothing, field, { index });
      } else if (!Array.isArray(t) || !t.length) error(keys.targets, field, { index });
      else
        for (const x of t) {
          if ('relay' in x) {
            if (!m.relays.enabled) error(keys.noRelay, field, { index });
            else if (!inRange(x.relay, 0, relays.length - 1)) error(keys.relay, field, { index, relay: x.relay + 1 });
          } else if (!inRange(x.load, 0, n - 1)) error(keys.load, field, { index, load: x.load + 1 });
        }
    };

    // ---- overrides ----
    if (M.overridePresent(m)) {
      const keys = { targets: 'err.overrideTargets', noRelay: 'err.overrideNoRelay', relay: 'err.overrideRelay', load: 'err.overrideLoad', nothing: 'warn.overrideNothing' };
      m.overrides.list.forEach((o, i) => {
        const field = `overrides.${i}`;
        if (!isRouterPin(o.pin)) error('err.overridePin', field, { index: i + 1 });
        checkTargets(o.targets, field, i + 1, keys);
      });
    }

    // ---- temperature ----
    if (!M.TEMP_MODES.includes(m.temperature.mode)) error('err.tempMode', 'temperature');
    if (m.temperature.mode !== 'off') {
      const sensors = m.temperature.sensors;
      if (!sensors.length) error('err.noSensor', 'temperature');
      // the router needs each probe's address; on the module, ESPHome finds them itself: optional,
      // checked when given
      sensors.forEach((s, i) => {
        const a = M.parseAddress(s.address);
        if (!a) {
          if (M.tempSensorPresent(m) || (s.address || '').trim()) error('err.sensorAddress', `temperature.${i}`, { sensor: i + 1 });
        } else if (M.crc8(a.slice(0, 7)) !== a[7]) warning('warn.sensorCrc', `temperature.${i}`, { sensor: i + 1 });
      });
      if (m.temperature.mode === 'esp' && !m.mk2wifi.enabled) error('err.tempEspNoWifi', 'temperature');
      // on the module, the YAML uses the addresses only when every probe has one (yaml.js)
      const withAddress = sensors.filter((s) => M.parseAddress(s.address)).length;
      if (m.temperature.mode === 'esp' && withAddress && withAddress < sensors.length) warning('warn.sensorSomeAddresses', 'temperature');
      // BOOST_TEMP_SENSOR: one of the probes (validation.h), whether dual tariff is on or not
      if (M.tempSensorPresent(m) && sensors.length && !inRange(m.dualTariff.tempSensor, 0, sensors.length - 1))
        error('err.tempSensor', m.dualTariff.enabled ? 'dualTariff' : 'temperature');
      // one 1-Wire transaction per mains cycle (temp_schedule.h fitsInPeriod(), validation.h): the
      // conversion, then 3 per probe, must end within a datalog period
      if (M.tempSensorPresent(m) && sensors.length && (m.supplyFrequency === 50 || m.supplyFrequency === 60) && inRange(m.datalogPeriod, 1, 30)) {
        const f = m.supplyFrequency;
        const cycles = Math.floor((750 * f + 999) / 1000) + 1 + 3 * sensors.length;
        if (cycles + Math.floor(cycles / f) + 2 > m.datalogPeriod * f) error('err.tempRoundTooLong', 'temperature');
      }
    }

    // ---- dual tariff ----
    if (m.dualTariff.enabled) {
      if (!inRange(m.dualTariff.offPeakHours, 1, 12)) error('err.offPeakHours', 'dualTariff');
      // shown (and used) only when the router reads the probes; otherwise written as 100 (generate.js)
      if (M.tempSensorPresent(m) && !inRange(m.dualTariff.tempThreshold, 1, 100)) error('err.tempThreshold', 'dualTariff');
    }
    // The boosts are written into config.h with dual tariff off too: their values must be numbers.
    // Their windows and targets only matter with dual tariff, as in validation.h (LOAD(), RELAY()
    // and REMOTE_LOAD() give pin 0 out of range, checked with DUAL_TARIFF only): the whole window
    // lies within the period, and lasts (M.boostFits()), and the targets exist.
    const period = m.dualTariff.offPeakHours * 60;
    const boostKeys = {
      targets: 'err.boostTargets',
      noRelay: 'err.boostNoRelay',
      relay: 'err.boostRelay',
      load: 'err.boostLoad',
      nothing: m.dualTariff.enabled ? 'warn.boostNothing' : null, // a boost that never runs forces nothing anyway
    };
    m.dualTariff.boosts.forEach((b, i) => {
      const field = `dualTariff.boosts.${i}`;
      if (!['start', 'end'].includes(b.from) || !inRange(b.at, 0, 720) || (b.for !== null && !inRange(b.for, 0, 720))) error('err.boost', field, { index: i + 1 });
      else if (m.dualTariff.enabled && !M.boostFits(b, period)) error('err.boostWindow', field, { index: i + 1 });
      if (m.dualTariff.enabled) checkTargets(b.targets, field, i + 1, boostKeys);
    });

    // ---- one pin, one use ----
    const uses = [];
    const use = (p, what) => {
      if (isRouterPin(p)) uses.push([p, what]);
    };
    // what: a text key, translated by the page ({ key: 'use.load', n: 1 })
    if (M.tempSensorPresent(m)) use(M.tempPin(m), { key: 'use.temperature' });
    if (m.diversion.enabled) use(m.diversion.pin, { key: 'use.diversion' });
    if (m.routerOff.enabled) use(m.routerOff.pin, { key: 'use.routerOff' });
    if (m.rotation.mode === 'PIN') use(m.rotation.pin, { key: 'use.rotation' });
    if (m.dualTariff.enabled) use(m.dualTariff.pin, { key: 'use.dualTariff' });
    if (M.overridePresent(m)) m.overrides.list.forEach((o, i) => use(o.pin, { key: 'use.override', n: i + 1 }));
    if (m.watchdog.enabled) use(m.watchdog.pin, { key: 'use.watchdog' });
    m.loads.forEach((l, i) => use(l.type === 'local' ? l.pin : l.led, { key: 'use.load', n: i + 1 }));
    relays.forEach((r, i) => use(r.pin, { key: 'use.relay', n: i + 1 }));
    const byPin = new Map();
    for (const [p, what] of uses) byPin.set(p, [...(byPin.get(p) || []), what]);
    for (const [p, whats] of byPin) if (whats.length > 1) error('err.duplicatePin', 'pins', { pin: p, uses: whats });
    if (M.rfChipPresent(m)) for (const [p, whats] of byPin) if (M.RF_PINS.includes(p)) error('err.rfPin', 'pins', { pin: p, uses: whats });

    // ---- RF ----
    if (M.rfChipPresent(m)) {
      const r = m.rf;
      if (!M.RF_FREQUENCIES.includes(r.frequency)) error('err.rfFrequency', 'rf');
      if (!inRange(r.networkId, 1, 250)) error('err.networkId', 'rf');
      if (!inRange(r.routerId, 1, 30)) error('err.routerId', 'rf');
      if (!inRange(r.powerLevel, 0, 31)) error('err.powerLevel', 'rf');
      const ids = r.remoteIds.slice(0, units);
      ids.forEach((id, i) => {
        if (!inRange(id, 1, 30) || id === r.routerId || ids.indexOf(id) !== i) error('err.remoteId', 'rf', { unit: i + 1 });
      });
      if (r.logging && (!inRange(r.gatewayId, 1, 30) || r.gatewayId === r.routerId || ids.includes(r.gatewayId))) error('err.gatewayId', 'rf');
    }

    // ---- remote units (receiver.cpp has the same checks) ----
    for (let u = 1; u <= units; ++u) {
      const unit = m.units[u - 1];
      const count = M.loadsOfUnit(m, u);
      const field = `units.${u - 1}`;
      if (!count) continue;
      // D0/D1 serial, D2 and D10-D13 the RFM69, A0-A5 the analog inputs of the PCB
      const ok = (p) => inRange(p, 3, 9);
      // 7 pins (D3 to D9), 2 of them for the status LEDs when present
      const max = 7 - (unit.statusLeds ? 2 : 0);
      if (count > max) {
        error('err.unitTooManyLoads', field, { unit: u, count, max });
        continue;
      }
      if (unit.loadPins.length < count) error('err.unitPins', field, { unit: u, count });
      const pins = unit.loadPins.slice(0, count);
      const all = [...pins, ...(unit.statusLeds ? [unit.greenLed, unit.redLed] : [])];
      all.forEach((p) => {
        if (!ok(p)) error('err.unitPin', field, { unit: u, pin: p });
      });
      if (new Set(all).size !== all.length) error('err.unitDuplicate', field, { unit: u });
    }

    // ---- at most 9 of each, whatever the output (validation.h) ----
    if (n > M.LIMITS.MAX_LOADS) error('err.maxLoads', 'loads', { max: M.LIMITS.MAX_LOADS });
    if (relays.length > M.LIMITS.MAX_RELAYS) error('err.maxRelays', 'relays', { max: M.LIMITS.MAX_RELAYS });
    if (M.tempSensorPresent(m) && m.temperature.sensors.length > M.LIMITS.MAX_SENSORS) error('err.maxSensors', 'temperature', { max: M.LIMITS.MAX_SENSORS });

    // ---- mk2Wifi ----
    if (m.mk2wifi.enabled) {
      if (!/^[a-z0-9-]{1,31}$/.test(m.mk2wifi.name || '')) error('err.deviceName', 'mk2wifi');
      if (M.serialOutputOf(m) !== 'IoT' && !m.calibrationMode) warning('warn.wifiNotIoT', 'serialOutput');
      for (const c of M.wifiInputs(m)) if (!(c.pin in M.MK2WIFI_GPIO)) error('err.wifiPin', 'mk2wifi', { pin: c.pin });
      // router outputs on D5-D9: the matching jumper must stay open
      const outputs = [...byPin.entries()].filter(([p]) => p in M.MK2WIFI_GPIO && !M.wifiInputs(m).some((c) => c.pin === p)).map(([p]) => `D${p}`);
      if (outputs.length) warning('warn.wifiKeepOpen', 'mk2wifi', { pins: outputs.join(', ') });
    }

    return out;
  }

  const hasErrors = (problems) => problems.some((p) => p.level === 'error');

  return { validate, hasErrors };
});
