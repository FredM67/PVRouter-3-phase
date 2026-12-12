/*
 * PVRouter configurator - the page: form, problems, files.
 * Every change updates the model and redraws the page from it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
(function () {
  'use strict';

  const M = window.PVRModel;
  const V = window.PVRValidate;
  const G = window.PVRGenerate;
  const I = window.PVRI18n;
  const Z = window.PVRZip;
  const D = window.PVRFolder;
  const TL = window.PVRTimeline;

  const STORE = 'pvrouter-configurator-dev';
  let m = M.defaults();
  let lang = (navigator.language || 'en').toLowerCase().startsWith('fr') ? 'fr' : 'en';
  let activeFile = 0;
  let folderStatus = null; // { level: 'ok' | 'error', text } after saving into a folder
  let selectedBoost = null; // the boost chosen on the timeline (page state, not saved)

  try {
    const saved = JSON.parse(localStorage.getItem(STORE) || 'null');
    if (saved) {
      m = M.normalize(saved.model); // a single-phase state throws: the defaults stay
      lang = saved.lang === 'fr' ? 'fr' : 'en';
    }
  } catch (e) {
    m = M.defaults();
  }

  const T = (key, params) => I.t(lang, key, params);
  const singlePhaseUrl = M.singlePhaseUrl(window.location);
  const devTag = window.PVR_DOC_VERSION === 'dev' ? ' (dev)' : ''; // set by the docs site's doc-version.js, if any

  // ---- DOM helpers ----

  const PROPS = ['value', 'checked', 'disabled', 'selected', 'hidden'];

  function h(tag, props, ...kids) {
    const el = document.createElement(tag);
    for (const [k, v] of Object.entries(props || {})) {
      if (v === undefined || v === null || v === false) continue;
      if (k === 'class') el.className = v;
      else if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
      else if (PROPS.includes(k)) el[k] = v;
      else el.setAttribute(k, v === true ? '' : v);
    }
    for (const c of kids.flat(Infinity)) if (c !== null && c !== undefined && c !== false) el.append(c.nodeType ? c : String(c));
    return el;
  }

  function changed() {
    folderStatus = null; // it described the files before this change
    try {
      localStorage.setItem(STORE, JSON.stringify({ model: m, lang }));
    } catch (e) {
      // private mode: no persistence
    }
    render();
  }

  const help = (key) => (key ? h('small', { class: 'help' }, T(key)) : null);
  const field = (labelKey, control, helpKey) => h('label', { class: 'field' }, h('span', null, T(labelKey)), control, help(helpKey));

  function num(get, set, attrs) {
    const a = attrs || {};
    return h('input', {
      type: 'number',
      value: get() === null || get() === undefined ? '' : String(get()),
      step: a.step || 1,
      min: a.min,
      max: a.max,
      onchange: (e) => {
        set(e.target.value === '' ? null : Number(e.target.value));
        changed();
      },
    });
  }

  function text(get, set, attrs) {
    return h('input', {
      type: 'text',
      value: get() || '',
      placeholder: (attrs && attrs.placeholder) || '',
      spellcheck: 'false',
      onchange: (e) => {
        set(e.target.value.trim());
        changed();
      },
    });
  }

  function check(get, set, labelKey, helpKey) {
    return h(
      'label',
      { class: 'check' },
      h('input', {
        type: 'checkbox',
        checked: !!get(),
        onchange: (e) => {
          set(e.target.checked);
          changed();
        },
      }),
      h('span', null, T(labelKey)),
      help(helpKey)
    );
  }

  // options: [[value, label]]; values may be numbers or null
  function select(get, set, options) {
    const current = JSON.stringify(get() === undefined ? null : get());
    return h(
      'select',
      {
        onchange: (e) => {
          set(JSON.parse(e.target.value));
          changed();
        },
      },
      options.map(([v, label]) => h('option', { value: JSON.stringify(v), selected: JSON.stringify(v) === current }, label))
    );
  }

  const pinLabel = (p) => (p >= 14 ? `A${p - 14}` : `D${p}`);
  const pinSelect = (get, set, opts) => {
    const o = opts || {};
    const pins = o.pins || M.offeredPins(m, get());
    const options = pins.map((p) => [p, pinLabel(p)]);
    if (o.none || get() === null || get() === undefined) options.unshift([null, o.none ? T('none') : '—']);
    return select(get, set, options);
  };

  const row = (...kids) => h('div', { class: 'row' }, kids);
  const button = (labelKey, onclick, cls) =>
    h(
      'button',
      {
        type: 'button',
        class: cls || '',
        onclick: () => {
          onclick();
          changed();
        },
      },
      T(labelKey)
    );

  const wifiCheck = (obj, pin) =>
    m.mk2wifi.enabled && pin in M.MK2WIFI_GPIO
      ? check(
          () => obj.wifi,
          (v) => (obj.wifi = v),
          'viaWifi'
        )
      : null;

  function section(id, titleKey, problems, ...kids) {
    const bad = problems.filter((p) => sectionOf(p.field) === id);
    const level = bad.some((p) => p.level === 'error') ? 'error' : bad.length ? 'warning' : '';
    return h('fieldset', { id: `sec-${id}`, class: level }, h('legend', null, T(titleKey)), kids);
  }

  function sectionOf(f) {
    const head = String(f || '').split('.')[0];
    const map = {
      loads: 'loads',
      priorities: 'loads',
      relays: 'relays',
      diversion: 'controls',
      routerOff: 'controls',
      rotation: 'controls',
      watchdog: 'controls',
      overrides: 'controls',
      dualTariff: 'dualTariff',
      temperature: 'temperature',
      rf: 'rf',
      units: 'units',
      mk2wifi: 'mk2wifi',
      calibration: 'calibration',
    };
    return map[head] || (head === 'pins' ? '' : 'general');
  }

  // ---- sections ----

  function general(p) {
    const cal = m.calibrationMode;
    return section(
      'general',
      'sec.general',
      p,
      field(
        'pcbVersion',
        select(
          () => m.pcbVersion,
          (v) => (m.pcbVersion = v),
          M.PCB_VERSIONS.map((x) => [x, T(`pcb.${x}`)])
        ),
        'pcbVersionHelp'
      ),
      check(
        () => m.calibrationMode,
        (v) => (m.calibrationMode = v),
        'calibrationMode',
        'calibrationModeHelp'
      ),
      // calibration: human-readable output forced, routing thresholds of no use
      cal
        ? null
        : field(
            'serialOutput',
            select(
              () => m.serialOutput,
              (v) => (m.serialOutput = v),
              M.SERIAL_OUTPUTS.map((s) => [s, T(`serial.${s}`)])
            )
          ),
      !cal
        ? check(
            () => m.enableDebug,
            (v) => (m.enableDebug = v),
            'enableDebug',
            'enableDebugHelp'
          )
        : null,
      row(
        field(
          'supplyFrequency',
          select(
            () => m.supplyFrequency,
            (v) => (m.supplyFrequency = v),
            [
              [50, '50'],
              [60, '60'],
            ]
          )
        ),
        field(
          'datalogPeriod',
          num(
            () => m.datalogPeriod,
            (v) => (m.datalogPeriod = v),
            { min: 1, max: 30 }
          )
        )
      ),
      cal
        ? null
        : row(
            field(
              'requiredExport',
              num(
                () => m.requiredExport,
                (v) => (m.requiredExport = v)
              ),
              'requiredExportHelp'
            ),
            field(
              'diversionStartThreshold',
              num(
                () => m.diversionStartThreshold,
                (v) => (m.diversionStartThreshold = v),
                { min: 0 }
              ),
              'diversionStartThresholdHelp'
            )
          )
    );
  }

  const loadName = (i) => {
    const l = m.loads[i];
    return `${T('load')} ${i + 1} (${l.type === 'local' ? pinLabel(l.pin || 0) : `${T('unit')} ${l.unit}`})`;
  };

  function loads(p) {
    const n = m.loads.length;
    const rows = m.loads.map((l, i) =>
      row(
        h('strong', null, `${T('load')} ${i + 1}`),
        select(
          () => l.type,
          (v) => {
            if (v === l.type) return;
            if (v === 'remote') Object.assign(l, { type: 'remote', unit: 1, led: null, pin: undefined });
            else Object.assign(l, { type: 'local', pin: null, unit: undefined, led: undefined });
          },
          [
            ['local', T('local')],
            ['remote', T('remote')],
          ]
        ),
        l.type === 'local'
          ? field(
              'pin',
              pinSelect(
                () => l.pin,
                (v) => (l.pin = v)
              )
            )
          : [
              field(
                'unit',
                select(
                  () => l.unit,
                  (v) => (l.unit = v),
                  [1, 2, 3].map((u) => [u, String(u)])
                )
              ),
              field(
                'led',
                pinSelect(
                  () => l.led,
                  (v) => (l.led = v),
                  { none: true }
                )
              ),
            ]
      )
    );
    const prios =
      n > 1
        ? h(
            'div',
            { class: 'priorities' },
            h('h3', null, T('priorities')),
            m.priorities.map((loadIdx, rank) =>
              row(
                h('span', null, `${T('priority')} ${rank + 1}`),
                select(
                  () => loadIdx,
                  (v) => {
                    // swap, so that each load stays once in the list
                    const other = m.priorities.indexOf(v);
                    m.priorities[other] = loadIdx;
                    m.priorities[rank] = v;
                  },
                  m.loads.map((_, i) => [i, loadName(i)])
                )
              )
            )
          )
        : null;
    return section(
      'loads',
      'sec.loads',
      p,
      help('loadsHelp'),
      field(
        'loadCount',
        num(
          () => n,
          (v) => M.resizeLoads(m, Math.max(1, Math.min(M.LIMITS.MAX_LOADS, v || 1))),
          { min: 1, max: M.LIMITS.MAX_LOADS }
        )
      ),
      rows,
      prios
    );
  }

  function relays(p) {
    const r = m.relays;
    return section(
      'relays',
      'sec.relays',
      p,
      check(
        () => r.enabled,
        (v) => {
          r.enabled = v;
          if (v && !r.list.length) M.resizeRelays(m, 1);
        },
        'relaysEnabled'
      ),
      r.enabled
        ? [
            field(
              'filterDelay',
              num(
                () => r.filterDelay,
                (v) => (r.filterDelay = v),
                { min: 1, max: 10 }
              ),
              'filterDelayHelp'
            ),
            field(
              'relayCount',
              num(
                () => r.list.length,
                (v) => M.resizeRelays(m, Math.max(1, Math.min(M.LIMITS.MAX_RELAYS, v || 1))),
                { min: 1, max: M.LIMITS.MAX_RELAYS }
              )
            ),
            r.list.map((x, i) =>
              row(
                h('strong', null, `${T('relay')} ${i + 1}`),
                field(
                  'pin',
                  pinSelect(
                    () => x.pin,
                    (v) => (x.pin = v)
                  )
                ),
                field(
                  'surplus',
                  num(
                    () => x.surplus,
                    (v) => (x.surplus = v),
                    { min: 1 }
                  )
                ),
                field(
                  'import',
                  num(
                    () => x.import,
                    (v) => (x.import = v)
                  )
                ),
                field(
                  'minOn',
                  num(
                    () => x.minOn,
                    (v) => (x.minOn = v),
                    { min: 0 }
                  )
                ),
                field(
                  'minOff',
                  num(
                    () => x.minOff,
                    (v) => (x.minOff = v),
                    { min: 0 }
                  )
                )
              )
            ),
            help('importHelp'),
          ]
        : null
    );
  }

  function inputPin(obj, enabledKey, labelKey, helpKey) {
    return h(
      'div',
      { class: 'block' },
      check(
        () => obj[enabledKey],
        (v) => (obj[enabledKey] = v),
        labelKey,
        helpKey
      ),
      obj[enabledKey]
        ? row(
            field(
              'pin',
              pinSelect(
                () => obj.pin,
                (v) => (obj.pin = v)
              )
            ),
            wifiCheck(obj, obj.pin)
          )
        : null
    );
  }

  function targetsEditor(o) {
    const custom = typeof o.targets !== 'string';
    const options = M.OVERRIDE_GROUPS.map((g) => [g, T(`targets.${g}`)]);
    options.push(['custom', T('targets.custom')]);
    const has = (t) => custom && o.targets.some((x) => JSON.stringify(x) === JSON.stringify(t));
    const toggle = (t, on) => {
      const rest = o.targets.filter((x) => JSON.stringify(x) !== JSON.stringify(t));
      o.targets = on ? [...rest, t] : rest;
    };
    const items = [...m.loads.map((_, i) => [{ load: i }, loadName(i)]), ...(m.relays.enabled ? m.relays.list.map((_, i) => [{ relay: i }, `${T('relay')} ${i + 1}`]) : [])];
    return [
      field(
        'targets',
        select(
          () => (custom ? 'custom' : o.targets),
          (v) => (o.targets = v === 'custom' ? [{ load: 0 }] : v),
          options
        )
      ),
      custom
        ? h(
            'div',
            { class: 'targets' },
            items.map(([t, label]) =>
              h(
                'label',
                { class: 'check' },
                h('input', {
                  type: 'checkbox',
                  checked: has(t),
                  onchange: (e) => {
                    toggle(t, e.target.checked);
                    changed();
                  },
                }),
                h('span', null, label)
              )
            )
          )
        : null,
    ];
  }

  // the rotation groups: a checkbox per load in each group (rotationGroups)
  function rotationGroupsEditor(rot) {
    if (!rot.groups) rot.groups = [];
    return h(
      'div',
      { class: 'sub' },
      h('strong', null, T('rotationGroups')),
      help('rotationGroupsHelp'),
      rot.groups.map((g, i) =>
        h(
          'div',
          { class: 'sub' },
          row(h('strong', null, `${T('rotationGroup')} ${i + 1}`), button('remove', () => rot.groups.splice(i, 1), 'small')),
          h(
            'div',
            { class: 'targets' },
            M.rotationChoices(m, g).map((l) =>
              h(
                'label',
                { class: 'check' },
                h('input', {
                  type: 'checkbox',
                  checked: g.includes(l),
                  onchange: (e) => {
                    rot.groups[i] = e.target.checked ? [...g.filter((x) => x !== l), l].sort((x, y) => x - y) : g.filter((x) => x !== l);
                    changed();
                  },
                }),
                h('span', null, l < m.loads.length ? loadName(l) : `${T('load')} ${l + 1}`)
              )
            )
          )
        )
      ),
      button('addRotationGroup', () => rot.groups.push([]))
    );
  }

  function controls(p) {
    const o = m.overrides;
    const rot = m.rotation;
    return section(
      'controls',
      'sec.controls',
      p,
      help('controlsHelp'),
      m.mk2wifi.enabled ? help('viaWifiHelp') : null,
      inputPin(m.diversion, 'enabled', 'diversion', 'diversionHelp'),
      inputPin(m.routerOff, 'enabled', 'routerOff', 'routerOffHelp'),
      h(
        'div',
        { class: 'block' },
        check(
          () => o.enabled,
          (v) => {
            o.enabled = v;
            if (v && !o.list.length) o.list.push({ pin: null, wifi: false, targets: 'ALL_LOADS' });
          },
          'overrides',
          'overridesHelp'
        ),
        o.enabled
          ? [
              o.list.map((x, i) =>
                h(
                  'div',
                  { class: 'sub' },
                  row(
                    h('strong', null, `${T('override')} ${i + 1}`),
                    field(
                      'pin',
                      pinSelect(
                        () => x.pin,
                        (v) => (x.pin = v)
                      )
                    ),
                    wifiCheck(x, x.pin),
                    o.list.length > 1 ? button('remove', () => o.list.splice(i, 1), 'small') : null
                  ),
                  targetsEditor(x)
                )
              ),
              button('add', () => o.list.push({ pin: null, wifi: false, targets: 'ALL_LOADS' })),
            ]
          : null
      ),
      h(
        'div',
        { class: 'block' },
        field(
          'rotation',
          select(
            () => rot.mode,
            (v) => (rot.mode = v),
            M.ROTATION_MODES.map((r) => [r, T(`rotation.${r}`)])
          )
        ),
        rot.mode === 'PIN'
          ? row(
              field(
                'pin',
                pinSelect(
                  () => rot.pin,
                  (v) => (rot.pin = v)
                )
              ),
              wifiCheck(rot, rot.pin)
            )
          : null,
        // with dual tariff, automatic rotation happens at off-peak start: no delay to set
        rot.mode === 'AUTO' && m.dualTariff.enabled ? help('rotationAtOffPeak') : null,
        M.rotationDelayShown(m)
          ? field(
              'rotationAfter',
              num(
                () => rot.afterSeconds / 3600,
                (v) => (rot.afterSeconds = Math.round((v || 0) * 3600)),
                { min: 0.5, max: 18, step: 0.5 }
              )
            )
          : null,
        rot.mode !== 'OFF' ? rotationGroupsEditor(rot) : null
      ),
      inputPin(m.watchdog, 'enabled', 'watchdog')
    );
  }

  // A number of minutes as two inputs, h and min (quarters of an hour)
  function hoursMinutes(labelKey, get, set, maxHours) {
    const total = () => get() || 0;
    return [
      field(
        labelKey,
        num(
          () => Math.floor(total() / 60),
          (v) => set((v || 0) * 60 + (total() % 60)),
          { min: 0, max: maxHours }
        )
      ),
      field(
        'minutes',
        num(
          () => total() % 60,
          (v) => set(Math.floor(total() / 60) * 60 + TL.quarter(v)),
          { min: 0, max: 60 - TL.SNAP, step: TL.SNAP }
        )
      ),
    ];
  }

  // ---- the boost timeline: one lane per boost, bars dragged with the mouse, touch or pen ----

  const offPeakTime = (min) => `+${Math.floor(min / 60)}h${String(min % 60).padStart(2, '0')}`;

  // Where the bar goes; a window that does not fit is still drawn, inside the track
  function placeBar(bar, b, period, label) {
    const w = M.boostWindow(b, period);
    let start = Math.min(Math.max(w.start, 0), period);
    let end = Math.min(Math.max(w.end, start), period);
    if (end - start < TL.SNAP) {
      start = Math.max(0, Math.min(start, period - TL.SNAP));
      end = start + TL.SNAP;
    }
    bar.style.left = `${TL.toPercent(start, period)}%`;
    bar.style.width = `${TL.toPercent(end - start, period)}%`;
    bar.title = T('tl.title', { targets: label, from: offPeakTime(w.start), to: w.open ? T('tl.end') : offPeakTime(w.end) });
    bar.classList.toggle('bad', !M.boostFits(b, period));
  }

  function selectBoost(i) {
    selectedBoost = i;
    render();
    const card = document.getElementById(`boost-${i}`);
    if (card) card.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
  }

  // Drag the body: move; drag the free edge (handle): resize. Only the bar follows the pointer
  // (a full redraw would drop the captured element); the page redraws on release.
  function timelineBar(b, i, period) {
    const label = TL.targetsLabel(m, b.targets, T);
    const open = b.for === null;
    const handle = open ? null : h('span', { class: `tl-handle ${b.from === 'start' ? 'right' : 'left'}` });
    const bar = h('div', { class: `tl-bar c${i % 4}${open ? ' open' : ''}${selectedBoost === i ? ' selected' : ''}` }, handle, h('span', { class: 'tl-text' }, label));
    placeBar(bar, b, period, label);
    bar.addEventListener('pointerdown', (e) => {
      if (e.button !== 0) return;
      e.preventDefault();
      const resizing = e.target === handle;
      const width = bar.parentElement.getBoundingClientRect().width;
      const x0 = e.clientX;
      const orig = { ...b };
      let moved = false;
      bar.setPointerCapture(e.pointerId);
      const onMove = (ev) => {
        const dx = ev.clientX - x0;
        if (!moved && Math.abs(dx) < 3) return; // a click, so far
        moved = true;
        const r = (resizing ? TL.resize : TL.move)(orig, Math.round((dx / width) * period), period);
        b.at = r.at;
        b.for = r.for;
        bar.classList.add('dragging');
        placeBar(bar, b, period, label);
      };
      const onUp = () => {
        bar.removeEventListener('pointermove', onMove);
        bar.removeEventListener('pointerup', onUp);
        bar.removeEventListener('pointercancel', onUp);
        if (moved) changed();
        else selectBoost(i);
      };
      bar.addEventListener('pointermove', onMove);
      bar.addEventListener('pointerup', onUp);
      bar.addEventListener('pointercancel', onUp);
    });
    return bar;
  }

  function boostTimeline(d) {
    const period = d.offPeakHours * 60;
    if (!d.boosts.length || !(period > 0)) return null;
    const lane = (name, track) => h('div', { class: 'tl-lane' }, h('span', { class: 'tl-name' }, name), track);
    return h(
      'div',
      { class: 'timeline' },
      lane(
        '',
        h(
          'div',
          { class: 'tl-axis' },
          TL.axisLabels(d.offPeakHours, T).map((l) => h('span', null, l))
        )
      ),
      d.boosts.map((b, i) => lane(T('tl.lane', { n: i + 1 }), h('div', { class: 'tl-track' }, M.boostWindow(b, period) ? timelineBar(b, i, period) : null))),
      help('tl.help')
    );
  }

  function boostEditor(d, b, i) {
    const remove = () => {
      d.boosts.splice(i, 1);
      selectedBoost = null; // the numbers shift
    };
    return h(
      'div',
      { class: `sub${selectedBoost === i ? ' selected' : ''}`, id: `boost-${i}` },
      row(h('strong', null, `${T('boost')} ${i + 1}`), button('remove', remove, 'small')),
      row(
        hoursMinutes(
          'boostAt',
          () => b.at,
          (v) => Object.assign(b, M.withStart(b, v, d.offPeakHours * 60)),
          d.offPeakHours || 12
        ),
        select(
          () => b.from,
          (v) => Object.assign(b, M.reanchor(b, v, d.offPeakHours * 60)),
          ['start', 'end'].map((f) => [f, T(`boostFrom.${f}`)])
        )
      ),
      row(
        check(
          () => b.for === null,
          (v) => Object.assign(b, M.withDuration(b, v ? null : 120, d.offPeakHours * 60)),
          'untilEnd'
        ),
        b.for !== null
          ? hoursMinutes(
              'boostFor',
              () => b.for,
              (v) => Object.assign(b, M.withDuration(b, v, d.offPeakHours * 60)),
              d.offPeakHours || 12 // the whole window lies within the off-peak period
            )
          : null
      ),
      targetsEditor(b)
    );
  }

  function dualTariff(p) {
    const d = m.dualTariff;
    return section(
      'dualTariff',
      'sec.dualTariff',
      p,
      inputPin(d, 'enabled', 'dualTariffEnabled', 'dualTariffHelp'),
      d.enabled
        ? [
            row(
              field(
                'offPeakHours',
                num(
                  () => d.offPeakHours,
                  (v) => {
                    d.offPeakHours = v;
                    // a shorter period: the boosts are brought inside it
                    if (Number.isInteger(v) && v >= 1 && v <= 12) d.boosts.forEach((b) => Object.assign(b, M.fitBoost(b, v * 60)));
                  },
                  { min: 1, max: 12 }
                )
              ),
              // the threshold needs the router to read the probes; with several, the one it is checked on
              M.tempSensorPresent(m)
                ? field(
                    'tempThreshold',
                    num(
                      () => d.tempThreshold,
                      (v) => (d.tempThreshold = v),
                      { min: 1, max: 100 }
                    ),
                    'tempThresholdHelp'
                  )
                : null,
              M.tempSensorPresent(m) && m.temperature.sensors.length > 1
                ? field(
                    'tempSensor',
                    select(
                      () => d.tempSensor,
                      (v) => (d.tempSensor = v),
                      m.temperature.sensors.map((s, i) => [i, `${T('sensor')} ${i + 1}${s.name ? ` (${s.name})` : ''}`])
                    )
                  )
                : null
            ),
            M.tempSensorPresent(m) ? null : help('tempThresholdNone'),
            h(
              'div',
              { class: 'block' },
              h('strong', null, T('boosts')),
              help('boostsHelp'),
              boostTimeline(d),
              d.boosts.map((b, i) => boostEditor(d, b, i)),
              button('add', () => d.boosts.push({ from: 'start', at: 0, for: 120, targets: 'ALL_LOADS' }))
            ),
          ]
        : null
    );
  }

  function temperature(p) {
    const t = m.temperature;
    return section(
      'temperature',
      'sec.temperature',
      p,
      field(
        'tempMode',
        select(
          () => t.mode,
          (v) => (t.mode = v),
          M.TEMP_MODES.map((x) => [x, T(`temp.${x}`)])
        )
      ),
      // new board: the bus is wired on D3; old board: the user wires it, on a pin of their choice
      t.mode === 'router'
        ? m.pcbVersion === 'OLD'
          ? field(
              'pin',
              pinSelect(
                () => t.pin,
                (v) => (t.pin = v)
              ),
              'tempPinOld'
            )
          : h('p', { class: 'help' }, T('tempPinFixed', { pin: pinLabel(M.TEMP_PIN) }))
        : null,
      // the module finds the probes itself: the addresses are optional there
      t.mode === 'esp' ? help('tempEspProbes') : null,
      t.mode !== 'off'
        ? [
            t.sensors.map((s, i) =>
              row(
                h('strong', null, `${T('sensor')} ${i + 1}`),
                field(
                  t.mode === 'esp' ? 'addressOptional' : 'address',
                  text(
                    () => s.address,
                    (v) => (s.address = v),
                    { placeholder: '28BE416B090000A4' }
                  )
                ),
                field(
                  'sensorName',
                  text(
                    () => s.name,
                    (v) => (s.name = v)
                  )
                ),
                button('remove', () => M.removeSensor(m, i), 'small')
              )
            ),
            button('add', () => t.sensors.push({ address: '', name: '' })),
          ]
        : null
    );
  }

  function rf(p) {
    const r = m.rf;
    const units = M.remoteUnitsUsed(m);
    return section(
      'rf',
      'sec.rf',
      p,
      help('rfHelp'),
      check(
        () => r.logging,
        (v) => (r.logging = v),
        'rfLogging'
      ),
      M.rfChipPresent(m)
        ? [
            row(
              field(
                'frequency',
                select(
                  () => r.frequency,
                  (v) => (r.frequency = v),
                  M.RF_FREQUENCIES.map((f) => [f, f.replace('RF69_', '').replace('MHZ', ' MHz')])
                )
              ),
              field(
                'networkId',
                num(
                  () => r.networkId,
                  (v) => (r.networkId = v),
                  { min: 1, max: 250 }
                )
              ),
              field(
                'routerId',
                num(
                  () => r.routerId,
                  (v) => (r.routerId = v),
                  { min: 1, max: 30 }
                )
              )
            ),
            row(
              r.logging
                ? field(
                    'gatewayId',
                    num(
                      () => r.gatewayId,
                      (v) => (r.gatewayId = v),
                      { min: 1, max: 30 }
                    )
                  )
                : null,
              Array.from({ length: units }, (_, i) =>
                field(
                  'remoteId',
                  num(
                    () => r.remoteIds[i],
                    (v) => (r.remoteIds[i] = v),
                    { min: 1, max: 30 }
                  )
                )
              ).map((el, i) => {
                el.firstChild.textContent += ` ${i + 1}`;
                return el;
              })
            ),
            row(
              check(
                () => r.isHW,
                (v) => (r.isHW = v),
                'isHW'
              ),
              field(
                'powerLevel',
                num(
                  () => r.powerLevel,
                  (v) => (r.powerLevel = v),
                  { min: 0, max: 31 }
                )
              )
            ),
          ]
        : null
    );
  }

  function units(p) {
    const count = M.remoteUnitsUsed(m);
    if (!count) return null;
    const pins = [3, 4, 5, 6, 7, 8, 9];
    return section(
      'units',
      'sec.units',
      p,
      help('unitsHelp'),
      Array.from({ length: count }, (_, k) => {
        const u = m.units[k];
        const n = M.loadsOfUnit(m, k + 1);
        // fill the new loads with free pins; once none is left, the select shows '—' and validate.js says why
        for (let x; u.loadPins.length < n && (x = pins.find((p) => !u.loadPins.includes(p) && p !== u.greenLed && p !== u.redLed)) !== undefined; ) u.loadPins.push(x);
        return h(
          'div',
          { class: 'sub' },
          h('h3', null, `${T('unit')} ${k + 1}`),
          row(
            Array.from({ length: n }, (_, i) =>
              field(
                'loadPin',
                pinSelect(
                  () => u.loadPins[i],
                  (v) => (u.loadPins[i] = v),
                  { pins }
                )
              )
            )
          ),
          row(
            check(
              () => u.statusLeds,
              (v) => (u.statusLeds = v),
              'statusLeds'
            ),
            u.statusLeds
              ? [
                  field(
                    'greenLed',
                    pinSelect(
                      () => u.greenLed,
                      (v) => (u.greenLed = v),
                      { pins }
                    )
                  ),
                  field(
                    'redLed',
                    pinSelect(
                      () => u.redLed,
                      (v) => (u.redLed = v),
                      { pins }
                    )
                  ),
                ]
              : null
          )
        );
      })
    );
  }

  function mk2wifi(p) {
    const w = m.mk2wifi;
    const jumpers = M.wifiInputs(m)
      .map((c) => `D${c.pin}`)
      .sort();
    return section(
      'mk2wifi',
      'sec.mk2wifi',
      p,
      check(
        () => w.enabled,
        (v) => {
          w.enabled = v;
          if (v) m.serialOutput = 'IoT';
        },
        'mk2wifiEnabled'
      ),
      w.enabled
        ? [
            row(
              field(
                'deviceName',
                text(
                  () => w.name,
                  (v) => (w.name = v)
                )
              ),
              field(
                'friendlyName',
                text(
                  () => w.friendlyName,
                  (v) => (w.friendlyName = v)
                )
              ),
              field(
                'haLanguage',
                select(
                  () => w.language,
                  (v) => (w.language = v),
                  [
                    ['fr', 'Français'],
                    ['en', 'English'],
                  ]
                )
              )
            ),
            h(
              'dl',
              { class: 'info' },
              h('dt', null, T('jumpers')),
              h('dd', null, jumpers.length ? jumpers.join(', ') : T('none')),
              h('dt', null, T('tempJumper')),
              h('dd', null, T(m.temperature.mode === 'esp' ? 'tempJumperEsp' : 'tempJumperRouter'))
            ),
            h('p', { class: 'note' }, T('vselNote')),
          ]
        : null
    );
  }

  // ---- calibration helper (calibration mode) ----

  async function loadCalibration(e) {
    const file = e.target.files[0];
    e.target.value = '';
    if (!file) return;
    const text = await file.text();
    const values = M.parseCalibration(text);
    if (!values) return alert(T('cal.badFile', { name: file.name }));
    Object.assign(m.calibration, { file: text, fileName: file.name, ...values });
    changed();
  }

  // The router now runs with the new values: they become the current ones, for another round
  function calibrationNextRound() {
    const c = m.calibration;
    const r = M.calibrationResult(m);
    c.file = G.calibrationH(m) || c.file;
    const cal = M.calValuesOf(m);
    c[cal.power.key] = r.power;
    c[cal.voltage.key] = r.voltage;
    for (const x of [...c.power, ...c.voltage]) x.router = x.meter = null;
    changed();
  }

  function calibration(p) {
    const c = m.calibration;
    const r = M.calibrationResult(m);
    const shown = (v, decimals) => (v > 0 ? v.toFixed(decimals) : '—');
    const block = (kind, titleKey, currentKey, readings, current, result, decimals, unit) => [
      h('h3', null, T(titleKey, { name: M.calValuesOf(m)[kind].name })),
      ...readings.map((x, i) =>
        row(
          h('strong', null, `${T('cal.phase')} ${i + 1}`),
          field(
            currentKey,
            num(
              () => current[i],
              (v) => (current[i] = v),
              { step: 'any', min: 0 }
            )
          ),
          field(
            `cal.router.${kind}`,
            num(
              () => x.router,
              (v) => (x.router = v),
              { step: 'any' }
            )
          ),
          field(
            `cal.meter.${kind}`,
            num(
              () => x.meter,
              (v) => (x.meter = v),
              { step: 'any' }
            )
          ),
          field('cal.new', h('output', { class: result[i] !== current[i] ? 'changed' : '' }, shown(result[i], decimals)))
        )
      ),
      h('small', { class: 'help' }, T(`cal.${kind}Help`, { unit })),
    ];
    const lines = G.calibrationLines(m);
    const cal = M.calValuesOf(m);
    const changedValues = r.power.some((v, i) => v !== c[cal.power.key][i]) || r.voltage.some((v, i) => v !== c[cal.voltage.key][i]);
    return section(
      'calibration',
      'sec.calibration',
      p,
      h('p', { class: 'help' }, T('cal.intro')),
      h('p', { class: 'help' }, T('cal.ctRating')),
      row(
        h('label', { class: 'button' }, h('span', null, T('cal.loadFile')), h('input', { type: 'file', accept: '.h,text/plain', hidden: true, onchange: loadCalibration })),
        h('small', { class: 'help' }, c.fileName ? T('cal.fileLoaded', { name: c.fileName }) : T('cal.noFile'))
      ),
      ...ctRatings(),
      ...block('power', 'cal.power', 'cal.current.power', c.power, c[cal.power.key], r.power, cal.power.decimals, 'W'),
      ...block('voltage', 'cal.voltage', 'cal.current.voltage', c.voltage, c[cal.voltage.key], r.voltage, cal.voltage.decimals, 'V'),
      ...calibrationChecks(p),
      h('h3', null, T('cal.lines')),
      lines ? h('pre', { class: 'lines' }, h('code', null, lines.join('\n'))) : h('small', { class: 'help' }, T('cal.linesMissing')),
      changedValues ? row(button('cal.next', calibrationNextRound), h('small', { class: 'help' }, T('cal.nextHelp'))) : null,
      ...calibrationFiles(p),
      h('p', { class: 'help' }, T('cal.hidden'))
    );
  }

  // The rated current of the CTs, new board: f_powerCal = f_powerCalPerAmp x f_ctRating
  function ctRatings() {
    if (!M.ctRatingUsed(m)) return [];
    const c = m.calibration;
    return [
      h('h3', null, T('cal.ctRatingTitle')),
      row(
        ...c.ctRating.map((_, i) =>
          h(
            'label',
            { class: 'field' },
            h('span', null, `${T('cal.phase')} ${i + 1} (A)`),
            num(
              () => c.ctRating[i],
              (v) => (c.ctRating[i] = v),
              { step: 'any', min: 0 }
            )
          )
        )
      ),
      h('small', { class: 'help' }, T('cal.ctRatingHelp')),
    ];
  }

  // In calibration mode the side panel is hidden: the checks come under the readings...
  function calibrationChecks(problems) {
    const shown = problems.filter((x) => x.key !== 'warn.calibration');
    return shown.length ? [h('ul', { class: 'problems' }, shown.map((x) => h('li', { class: x.level }, T(x.key, x.params))))] : [];
  }

  // ...and the files at the end: config.h, which turns the mode on, and the new calibration.h
  function calibrationFiles(problems) {
    const files = G.files(m);
    const has = (name) => files.some((f) => f.path.endsWith(`/${name}`));
    return [
      h('h3', null, T('cal.files')),
      h(
        'ul',
        { class: 'cal-files' },
        h('li', null, h('code', null, 'config.h'), T('cal.colon'), T('cal.file.config')),
        h('li', null, h('code', null, 'calibration.h'), T('cal.colon'), T(has('calibration.h') ? 'cal.file.calibration' : m.calibration.file ? 'cal.file.unchanged' : 'cal.file.none'))
      ),
      V.hasErrors(problems)
        ? h('p', { class: 'blocked' }, T('outputBlocked'))
        : h(
            'div',
            { class: 'actions' },
            D.supported() ? h('button', { type: 'button', class: 'primary', title: T('saveToFolderHelp'), onclick: () => saveToFolder(files) }, T('saveToFolder')) : null,
            h('button', { type: 'button', class: D.supported() ? '' : 'primary', onclick: () => download('pvrouter-config.zip', Z.zip(files), 'application/zip') }, T('downloadAll'))
          ),
      ...statusLine(),
    ];
  }

  // ---- problems and files ----

  function renderProblems(problems) {
    const ul = document.getElementById('problems');
    const item = (p) =>
      h(
        'li',
        {
          class: p.level,
          onclick: () => {
            const s = document.getElementById(`sec-${sectionOf(p.field)}`);
            if (s) s.scrollIntoView({ behavior: 'smooth', block: 'start' });
          },
        },
        T(p.key, p.params)
      );
    // errors first: they block the files, warnings do not
    const group = (level) => {
      const list = problems.filter((p) => p.level === level);
      return list.length ? [h('li', { class: 'group' }, T(`group.${level}`, { n: list.length })), ...list.map(item)] : [];
    };
    ul.replaceChildren(...(problems.length ? [...group('error'), ...group('warning')] : [h('li', { class: 'ok' }, T('noProblem'))]));
  }

  function download(name, data, type) {
    const url = URL.createObjectURL(new Blob([data], { type }));
    const a = h('a', { href: url, download: name });
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }

  // Into the firmware folder picked by the user (Chrome, Edge); calibration.h is never written.
  // What a save replaces goes into configurator-backup/<stamp>/ first, so it can be undone.
  async function pickFolder() {
    try {
      return await window.showDirectoryPicker({ id: 'pvrouter-firmware', mode: 'readwrite' });
    } catch (e) {
      return null; // cancelled
    }
  }

  function showStatus(level, key, params) {
    folderStatus = { level, text: T(key, params) };
    if (m.calibrationMode) render(); // shown in the calibration section, the side panel is hidden
    else renderOutput(V.validate(m));
  }

  const stamp = (d) => {
    const two = (n) => String(n).padStart(2, '0');
    return `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}_${two(d.getHours())}-${two(d.getMinutes())}-${two(d.getSeconds())}`;
  };
  const lines = (paths) => paths.map((p) => `  ${p}`).join('\n');

  async function saveToFolder(files) {
    const root = await pickFolder();
    if (!root) return;
    try {
      const p = await D.prepare(root, files, { cleanup: !m.calibrationMode });
      if (p.error) return showStatus('error', p.error, { name: root.name });
      const at = stamp(new Date());
      let text = T('folder.confirm', { name: root.name, files: lines(p.write.map((f) => f.path)) });
      if (p.stale.length) text += '\n\n' + T('folder.confirmStale', { folders: lines(p.stale) });
      text += '\n\n' + T('folder.confirmBackup', { backup: `configurator-backup/${at}` });
      if (!window.confirm(text)) return;
      const backup = await D.save(p, at);
      const done = { name: root.name, n: p.write.length, backup };
      if (p.skip.length) showStatus('ok', 'folder.partial', { ...done, files: p.skip.map((f) => f.path).join(', ') });
      else showStatus('ok', 'folder.done', done);
    } catch (e) {
      showStatus('error', 'folder.error', { error: e.message });
    }
  }

  // 2026-10-05_14-30-00 -> 2026-10-05 14:30:00
  const pretty = (s) => s.replace('_', ' ').replace(/-(\d\d)-(\d\d)$/, ':$1:$2');

  async function restoreFromFolder() {
    const root = await pickFolder();
    if (!root) return;
    try {
      const b = await D.lastBackup(root);
      if (b.error) return showStatus('error', b.error, { name: root.name });
      const { created, removed } = b.manifest;
      let text = T('folder.restoreConfirm', { name: root.name, date: pretty(b.name) });
      if (created.length) text += '\n\n' + T('folder.restoreCreated', { paths: lines(created) });
      if (removed.length) text += '\n\n' + T('folder.restoreRemoved', { paths: lines(removed) });
      if (!window.confirm(text)) return;
      await D.restore(b);
      showStatus('ok', 'folder.restored', { name: root.name, date: pretty(b.name) });
    } catch (e) {
      showStatus('error', 'folder.error', { error: e.message });
    }
  }

  // replaceChildren() would show a null as the text "null": an empty list instead
  const statusLine = () => (folderStatus ? [h('p', { class: `folder-status ${folderStatus.level}` }, folderStatus.text)] : []);

  function renderOutput(problems) {
    const box = document.getElementById('output');
    if (V.hasErrors(problems)) {
      box.replaceChildren(h('p', { class: 'blocked' }, T('outputBlocked')), ...statusLine());
      return;
    }
    const files = G.files(m);
    if (activeFile >= files.length) activeFile = 0;
    const f = files[activeFile];
    const base = (path) => path.split('/').pop();
    const copyBtn = h(
      'button',
      {
        type: 'button',
        onclick: async () => {
          await navigator.clipboard.writeText(f.text);
          copyBtn.textContent = T('copied');
          setTimeout(() => (copyBtn.textContent = T('copy')), 1500);
        },
      },
      T('copy')
    );
    box.replaceChildren(
      h(
        'div',
        { class: 'tabs' },
        files.map((x, i) =>
          h(
            'button',
            {
              type: 'button',
              class: i === activeFile ? 'active' : '',
              title: x.path,
              onclick: () => {
                activeFile = i;
                renderOutput(problems);
              },
            },
            x.path.includes('/') ? `${x.path.split('/')[0].replace('Mk2_3phase_RFdatalog_temp', 'router')}/${base(x.path)}` : x.path
          )
        )
      ),
      h(
        'div',
        { class: 'actions' },
        copyBtn,
        h('button', { type: 'button', onclick: () => download(base(f.path), f.text, 'text/plain') }, T('download')),
        D.supported() ? h('button', { type: 'button', class: 'primary', title: T('saveToFolderHelp'), onclick: () => saveToFolder(files) }, T('saveToFolder')) : null,
        h('button', { type: 'button', class: D.supported() ? '' : 'primary', onclick: () => download('pvrouter-config.zip', Z.zip(files), 'application/zip') }, T('downloadAll'))
      ),
      ...statusLine(),
      h('pre', null, h('code', null, f.text)),
      h(
        'div',
        { class: 'where' },
        h('h3', null, T('where')),
        h(
          'ul',
          null,
          h('li', null, h('code', null, 'Mk2_3phase_RFdatalog_temp/'), ' ', T('where.router')),
          files.some((x) => x.path.endsWith('/calibration.h')) ? h('li', null, h('code', null, 'calibration.h'), ' ', T('where.calibration')) : null,
          M.remoteUnitsUsed(m) ? h('li', null, h('code', null, 'RemoteLoadReceiver-unitN/'), ' ', T('where.unit')) : null,
          m.mk2wifi.enabled ? h('li', null, h('code', null, '*.yaml'), ' ', T('where.yaml')) : null
        )
      )
    );
  }

  function render() {
    document.documentElement.lang = lang;
    for (const el of document.querySelectorAll('[data-t]')) el.textContent = T(el.dataset.t);
    for (const el of document.querySelectorAll('[data-title]')) el.title = T(el.dataset.title);
    document.title = T('title') + devTag;
    for (const el of document.querySelectorAll('[data-t="title"]')) el.textContent = T('title') + devTag;
    const sw = document.getElementById('switch');
    sw.replaceChildren(T('router.label'), ' ', h('a', { href: singlePhaseUrl }, T('router.one')), ' / ', h('strong', null, T('router.three')));
    document.getElementById('lang').textContent = T('language');
    const problems = V.validate(m);
    const scroll = window.scrollY;
    // In calibration mode, only what calibration needs, plus the sections with an error to fix
    const all = [general, loads, relays, controls, temperature, dualTariff, mk2wifi, rf, units];
    const withError = (s) => problems.some((x) => x.level === 'error' && sectionOf(x.field) === s.name);
    const shown = m.calibrationMode ? [general, calibration, ...all.slice(1).filter(withError)] : all;
    document.getElementById('form').replaceChildren(...shown.map((s) => s(problems)).filter(Boolean));
    document.querySelector('main').classList.toggle('calibrating', m.calibrationMode);
    window.scrollTo(0, scroll);
    renderProblems(problems);
    renderOutput(problems);
  }

  // ---- header buttons ----

  document.getElementById('lang').addEventListener('click', () => {
    lang = lang === 'fr' ? 'en' : 'fr';
    changed();
    renderRefused(); // in the new language
  });
  document.getElementById('save').addEventListener('click', () => download('pvrouter-config.json', JSON.stringify(m, null, 2) + '\n', 'application/json'));
  document.getElementById('load').addEventListener('change', async (e) => {
    const file = e.target.files[0];
    e.target.value = '';
    if (!file) return;
    try {
      const data = JSON.parse(await file.text());
      if (typeof data !== 'object' || data === null || !('formatVersion' in data)) throw new Error('not a save');
      m = M.normalize(data);
      activeFile = 0;
      showRefused(false); // a good save: the message of a refused one goes
      changed();
    } catch (err) {
      if (err.message === 'router') showRefused(true);
      else alert(T('loadError'));
    }
  });
  // a save of the other router: a message with the link, in place of the problems
  let refusedShown = false;
  function showRefused(shown) {
    refusedShown = shown;
    renderRefused();
  }
  function renderRefused() {
    const box = document.getElementById('refused');
    if (!refusedShown) return box.replaceChildren();
    const [pre, post] = T('router.refused', { link: '' }).split('');
    box.replaceChildren(pre, h('a', { href: singlePhaseUrl }, T('router.one')), post, ' ', h('button', { type: 'button', onclick: () => showRefused(false) }, T('router.dismiss')));
  }
  const restoreBtn = document.getElementById('restore');
  if (D.supported()) restoreBtn.addEventListener('click', restoreFromFolder);
  else restoreBtn.remove();
  document.getElementById('reset').addEventListener('click', () => {
    if (!confirm(T('resetConfirm'))) return;
    m = M.defaults();
    activeFile = 0;
    showRefused(false);
    changed();
  });

  render();
})();
