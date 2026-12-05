// The particle editor's page (kb: particle-editor, web-tools): the models near the player, their emitters, the lines
// (base, flat, min, max, curves) of an emitter and of its role, the roles, the curves with their keys, and what applies
// now.
//
// Rendering: a section (left, middle, right, result) is built when its data changes - never while you type or pick in
// it (it's marked and rebuilt when you leave the field). The live numbers (now, factors, distances, the graph's marker)
// are updated in place several times a second by small functions each build registers, so inputs and buttons stay the
// same elements under the cursor.
'use strict';

const TABLES = ['ParticleOverrides', 'ParticleRoles', 'ParticleEmitterRoles', 'Curves', 'CurveKeys'];
const KIND = { base: 0, flat: 1, min: 2, max: 3, curve: 4 };
const KIND_LABEL = { 0: '= base', 1: '× flat', 2: '≥ min', 3: '≤ max', 4: '× curve' };
const EASES = [[0, 'linear'], [1, 'ease'], [2, 'step']];

const T = {};               // table name -> {fields, idx, rows: [objects], generation, changes, undo, redo}
let schema = { fields: [], inputs: [] };
let models = [];            // the readout's models near the player
let inWorld = false;
let selModel = '';          // model id (the client's), '' for none
let selEmitter = -1;
let emitters = null;        // the readout of the selected model
let selCurve = 0;
let openRole = 0;           // the role opened in the Roles box
const adding = { emitter: { field: 7, kind: '0' }, role: { field: 7, kind: '0' } };
let lastTable = 'ParticleOverrides';
let message = '';
const creating = new Map();  // result cells whose new row is on its way

const $ = (id) => document.getElementById(id);

// --- small helpers --------------------------------------------------------------------------------------------------------

function el(tag, props, ...children) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props || {})) {
    if (k === 'key') e.dataset.key = v;
    else if (k === 'style') e.style.cssText = v;
    else if (k.includes('-')) e.setAttribute(k, v);
    else e[k] = v;
  }
  e.append(...children.filter((c) => c !== null && c !== undefined && c !== false));
  return e;
}

function svg(tag, attrs) {
  const e = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  return e;
}

function fmt(v) { return v === undefined || v === null || !isFinite(v) ? '-' : (Math.round(v * 100) / 100).toFixed(2); }
function hours(t) { const h = Math.floor(t) % 24; const m = Math.round((t - Math.floor(t)) * 60) % 60; return String(h).padStart(2, '0') + ':' + String(m).padStart(2, '0'); }
function modelKey(path) { let k = (path || '').toLowerCase().replace(/\//g, '\\'); if (k.endsWith('.mdx')) k = k.slice(0, -4) + '.m2'; return k; }
function fieldInfo(id) { return schema.fields.find((f) => f.id === id); }
function inputInfo(id) { return schema.inputs.find((i) => i.id === id); }
function rows(name) { return T[name] ? T[name].rows : []; }

// --- sections and live values ----------------------------------------------------------------------------------------------

const live = { left: [], middle: [], right: [], result: [] };
const dirty = new Set();
const builders = {};

function busy(id) {
  const a = document.activeElement;
  return !!a && (a.tagName === 'INPUT' || a.tagName === 'SELECT' || a.tagName === 'TEXTAREA') && $(id).contains(a);
}

function render(id) {
  if (busy(id)) { dirty.add(id); return; }
  dirty.delete(id);
  live[id] = [];
  $(id).replaceChildren(...builders[id]());
  updateLive(id);
}

function renderAll() { for (const id of Object.keys(builders)) render(id); renderSaveBar(); }

// A node whose text follows `fn` (run now and on every live update of its section).
function liveText(section, node, fn) {
  live[section].push(() => { const t = fn(); if (node.textContent !== t) node.textContent = t; });
  return node;
}

function onLive(section, fn) { live[section].push(fn); }

function updateLive(only) {
  for (const id of only ? [only] : Object.keys(live)) for (const f of live[id]) f();
}

// Leaving a field: the sections that changed meanwhile are built now. A picked dropdown lets go of the focus at once.
document.addEventListener('focusout', () => setTimeout(() => { for (const id of [...dirty]) render(id); }, 0));
document.addEventListener('change', (e) => { if (e.target.tagName === 'SELECT') e.target.blur(); }, true);

// --- the tables ----------------------------------------------------------------------------------------------------------

async function loadTable(name) {
  const d = await sxc.get('/api/table', { name });
  const idx = {};
  d.fields.forEach((f, i) => { idx[f.name] = i; });
  d.rows = d.rows.map((r) => { const o = {}; d.fields.forEach((f, i) => { o[f.name] = r[i]; }); o.id = r[0]; return o; });
  T[name] = { ...(T[name] || {}), ...d, idx };
}

function setLocal(name, id, field, value, element) {
  const row = rows(name).find((r) => r.id === id);
  if (!row) return;
  const v = typeof row[field] === 'string' ? value : Number(value);
  if (Array.isArray(row[field])) row[field][element || 0] = v; else row[field] = v;
}

function set(name, id, field, value, element) {
  lastTable = name;
  setLocal(name, id, field, value, element);
  return sxc.post('/api/table/set', { name, id, field, element: element || 0, value }).catch(fail);
}

const throttles = new Map();
function setThrottled(name, id, field, value, element) {
  const key = name + '/' + id + '/' + field + '/' + (element || 0);
  if (!throttles.has(key)) throttles.set(key, sxc.throttle((v) => set(name, id, field, v, element), 33));
  setLocal(name, id, field, value, element);
  throttles.get(key)(value);
}

async function addRow(name, values) {
  lastTable = name;
  const r = await sxc.post('/api/table/add', { name });
  for (const [field, v] of Object.entries(values)) {
    if (Array.isArray(v)) { for (let e = 0; e < v.length; e++) await sxc.post('/api/table/set', { name, id: r.id, field, element: e, value: v[e] }); }
    else await sxc.post('/api/table/set', { name, id: r.id, field, element: 0, value: v });
  }
  return r.id;
}

function removeRow(name, id) {
  lastTable = name;
  return sxc.post('/api/table/remove', { name, id }).catch(fail);
}

function fail(e) { message = e.message; renderSaveBar(); }

// --- what belongs to what ----------------------------------------------------------------------------------------------

function enabled(r) { return !(r.Flags & 1); }
function selModelInfo() { return models.find((m) => m.id === selModel); }
function selKey() { return emitters && !emitters.error ? emitters.key : (selModelInfo() || {}).key || ''; }
function selEmitterData() { return emitters && !emitters.error ? emitters.emitters[selEmitter] || null : null; }

function ownLines(key, emitter) {
  return rows('ParticleOverrides').filter((r) => !r.Role && r.Emitter === emitter && modelKey(r.Model) === key);
}
function roleLines(role) { return role ? rows('ParticleOverrides').filter((r) => r.Role === role) : []; }
function assignment(key, emitter) { return rows('ParticleEmitterRoles').find((r) => r.Emitter === emitter && modelKey(r.Model) === key); }
function roleOf(key, emitter) { const a = assignment(key, emitter); return a ? a.Role : 0; }
function roleName(id) { const r = rows('ParticleRoles').find((x) => x.id === id); return r ? (r.Name || '#' + id) : ''; }
function curveName(id) { const c = rows('Curves').find((x) => x.id === id); return c ? (c.Name || '#' + id) : '(missing curve)'; }
function curveUses(id) { return rows('ParticleOverrides').filter((r) => r.Kind === KIND.curve && r.Curve === id).length; }
function roleUsers(id) { return rows('ParticleEmitterRoles').filter((r) => r.Role === id).length; }

// --- curves ----------------------------------------------------------------------------------------------------------------

function keysOf(curveId) {
  return rows('CurveKeys').filter((k) => k.Curve === curveId && isFinite(k.At) && isFinite(k.Factor)).sort((a, b) => a.At - b.At);
}

function segment(a, bAt, bFactor, x) {
  const span = bAt - a.At;
  let t = span > 0 ? (x - a.At) / span : 1;
  t = Math.min(1, Math.max(0, t));
  if (a.Ease === 2) t = t < 1 ? 0 : 1; else if (a.Ease === 1) t = t * t * (3 - 2 * t);
  return a.Factor + (bFactor - a.Factor) * t;
}

function evalCurve(curveId, x) {
  const c = rows('Curves').find((r) => r.id === curveId);
  if (!c) return 1;
  const k = keysOf(curveId);
  if (!k.length) return 1;
  if (k.length === 1) return k[0].Factor;
  const info = inputInfo(c.Input);
  if (info && info.wraps) {
    const period = info.max - info.min;
    for (let i = 0; i + 1 < k.length; i++) if (x >= k[i].At && x <= k[i + 1].At) return segment(k[i], k[i + 1].At, k[i + 1].Factor, x);
    return segment(k[k.length - 1], k[0].At + period, k[0].Factor, x < k[0].At ? x + period : x);
  }
  if (x <= k[0].At) return k[0].Factor;
  if (x >= k[k.length - 1].At) return k[k.length - 1].Factor;
  for (let i = 0; i + 1 < k.length; i++) if (x <= k[i + 1].At) return segment(k[i], k[i + 1].At, k[i + 1].Factor, x);
  return 1;
}

// The selected emitter's readout (else the model's first emitter's): its inputs and its place.
function emitterNow() {
  if (!emitters || emitters.error) return null;
  return emitters.emitters[selEmitter] || emitters.emitters.find((x) => x) || null;
}

function inputsNow() {
  const e = emitterNow();
  return e ? e.inputs : null;
}

// What curve `c` reads now at the selected emitter: liquid inputs come unfiltered, the curve's filter is applied here by
// the emitter's liquid category.
function curveInputNow(c) {
  const e = emitterNow();
  if (!c || !e) return undefined;
  const v = e.inputs[c.Input];
  const info = inputInfo(c.Input);
  if (v === undefined || !info || !info.liquid) return v;
  const filter = (schema.liquids || []).find((l) => l.id === (c.Liquid || 0));
  return filter && e.place && filter.categories.includes(e.place.category) ? v : 0;
}

function valueText(info, v) {
  if (!info) return fmt(v);
  if (info.unit === 'h') return hours(v);
  return fmt(v) + (info.unit ? ' ' + info.unit : '');
}

function inputText(inputId, v) {
  const info = inputInfo(inputId);
  if (v === undefined) return '-';
  return (info ? info.name.toLowerCase() : '?') + ' ' + valueText(info, v);
}

function factorNow(curveId) {
  const c = rows('Curves').find((r) => r.id === curveId);
  const x = curveInputNow(c);
  if (x === undefined) return null;
  return { factor: evalCurve(curveId, x), text: inputText(c.Input, x) };
}

// The emitter's place, for the curve editor's caption.
function placeText(e) {
  if (!e || !e.place) return '';
  const p = e.place;
  const where = p.interior ? 'interior' : 'exterior';
  const liquid = p.underwaterMap ? 'underwater map' : p.liquid ? ['fresh water', 'salt water', 'magma', 'slime'][p.category] || 'liquid' : 'no liquid';
  return where + ', ' + liquid + (p.object ? '' : ' (no world object: asked at its spot)');
}

// --- edits -----------------------------------------------------------------------------------------------------------------

function startValue(field, kind) {
  const e = selEmitterData();
  const own = e ? e.own[field] : 1;
  if (kind === KIND.flat) return [1];
  if (kind === KIND.min) return [0];
  if (kind === KIND.max) return [own * 2 || 1];
  if (field === 1) return [1];                       // Off: off
  if (field === 3) return [0, 0, -Math.abs(own)];    // gravity vector: straight down at the model's strength
  if (field === 12 || field === 13) return [1, 0];   // air wind / current: as it blows or flows, the emitter's own drag
  if (field === 4) return [1];
  if (e && e.ownAll && e.ownAll[field]) return e.ownAll[field].slice();   // the newer fields: every value as the model has it
  return [own];
}

// A new line - `target` {role} or {key, emitter} - from the add controls' pick; a single value that exists already in
// that place gets the new value instead.
async function addLine(target, pick) {
  const isCurve = pick.kind.startsWith('c:');
  const kind = isCurve ? KIND.curve : parseInt(pick.kind, 10);
  const place = target.role ? roleLines(target.role) : ownLines(target.key, target.emitter);
  const value = startValue(pick.field, kind);
  if (!isCurve) {
    const existing = place.find((r) => r.Field === pick.field && r.Kind === kind);
    if (existing) {
      if (!enabled(existing)) set('ParticleOverrides', existing.id, 'Flags', existing.Flags & ~1);
      return;
    }
  }
  const values = { Field: pick.field, Kind: kind, Value: value };
  if (isCurve) values.Curve = parseInt(pick.kind.slice(2), 10);
  if (target.role) values.Role = target.role; else { values.Model = target.key; values.Emitter = target.emitter; }
  await addRow('ParticleOverrides', values).catch(fail);
}

async function setRole(key, emitter, role) {
  const a = assignment(key, emitter);
  if (a && role) set('ParticleEmitterRoles', a.id, 'Role', role);
  else if (a) removeRow('ParticleEmitterRoles', a.id);
  else if (role) await addRow('ParticleEmitterRoles', { Model: key, Emitter: emitter, Role: role }).catch(fail);
}

function copyLine(r, values) {
  return { Field: r.Field, Kind: r.Kind, Curve: r.Curve, Value: r.Value.slice(), Flags: r.Flags, ...values };
}

// The role's lines into the emitter's own (its own single values stay), the role dropped.
async function detach() {
  const key = selKey();
  const role = roleOf(key, selEmitter);
  if (!role) return;
  const own = ownLines(key, selEmitter);
  for (const r of roleLines(role)) {
    if (r.Kind !== KIND.curve && own.some((o) => o.Field === r.Field && o.Kind === r.Kind)) continue;
    await addRow('ParticleOverrides', copyLine(r, { Model: key, Emitter: selEmitter }));
  }
  await setRole(key, selEmitter, 0);
}

// A new role from the role's lines and the emitter's own (own single values replace the role's); the emitter takes it.
async function makeRole() {
  const key = selKey();
  const old = roleOf(key, selEmitter);
  const own = ownLines(key, selEmitter);
  const id = await addRow('ParticleRoles', { Name: 'role ' + (rows('ParticleRoles').length + 1) });
  for (const r of roleLines(old)) {
    if (r.Kind !== KIND.curve && own.some((o) => o.Field === r.Field && o.Kind === r.Kind)) continue;
    await addRow('ParticleOverrides', copyLine(r, { Role: id }));
  }
  for (const r of own) {
    await addRow('ParticleOverrides', copyLine(r, { Role: id }));
    await removeRow('ParticleOverrides', r.id);
  }
  await setRole(key, selEmitter, id);
  openRole = id;
}

async function newRole() {
  openRole = await addRow('ParticleRoles', { Name: 'role ' + (rows('ParticleRoles').length + 1) });
}

async function newCurve() {
  const id = await addRow('Curves', { Name: 'curve ' + (rows('Curves').length + 1), Input: 6 });
  await addRow('CurveKeys', { Curve: id, At: 0, Factor: 1, Ease: 0 });
  await addRow('CurveKeys', { Curve: id, At: 1, Factor: 1, Ease: 0 });
  selCurve = id;
}

async function deleteCurve(id) {
  if (curveUses(id)) return;
  for (const k of rows('CurveKeys').filter((k) => k.Curve === id)) await removeRow('CurveKeys', k.id);
  await removeRow('Curves', id);
  selCurve = 0;
}

async function deleteRole(id) {
  if (roleUsers(id)) return;
  const lines = roleLines(id);
  if (lines.length && !confirm('Delete the role and its ' + lines.length + ' line(s)?')) return;
  for (const r of lines) await removeRow('ParticleOverrides', r.id);
  await removeRow('ParticleRoles', id);
  if (openRole === id) openRole = 0;
}

let selectedAt = 0;
function select(model, emitter) {
  selectedAt = Date.now();
  selModel = model;
  selEmitter = emitter;
  sxc.post('/api/command', { name: 'particles.select', arg: model ? model + ':' + emitter : '' }).catch(() => {});
}

// --- shared pieces -------------------------------------------------------------------------------------------------------

// A line: switch, property, its value (or its curve), what it does now, remove.
function lineRow(section, r, fromRole, overridden) {
  const info = fieldInfo(r.Field) || { name: 'field ' + r.Field, values: 1 };
  const on = el('input', { type: 'checkbox', checked: enabled(r), title: 'Applied; off: kept but not applied (work in progress)' });
  on.onchange = () => set('ParticleOverrides', r.id, 'Flags', on.checked ? (r.Flags & ~1) : (r.Flags | 1));
  let middle;
  const now = el('span', { className: 'now' });
  if (r.Kind === KIND.curve) {
    const sel = el('select', { key: section + '-curve-' + r.id });
    sel.append(...rows('Curves').map((c) => el('option', { value: c.id, textContent: c.Name || '#' + c.id })));
    sel.value = r.Curve;
    sel.onchange = () => set('ParticleOverrides', r.id, 'Curve', parseInt(sel.value, 10));
    middle = el('span', { className: 'value' }, el('span', { className: 'sym', textContent: '× curve' }), sel);
  } else {
    const count = r.Kind === KIND.base ? Math.max(1, info.values) : 1;
    const inputs = [];
    for (let e = 0; e < count; e++) {
      const i = el('input', { type: 'number', step: 'any', key: section + '-v-' + r.id + '-' + e, value: r.Value[e], style: 'width:' + (count > 1 ? 62 : 84) + 'px' });
      i.oninput = () => { if (i.value !== '' && isFinite(i.value)) setThrottled('ParticleOverrides', r.id, 'Value', i.value, e); };
      inputs.push(i);
    }
    middle = el('span', { className: 'value' }, el('span', { className: 'sym', textContent: KIND_LABEL[r.Kind] }), ...inputs);
  }
  liveText(section, now, () => {
    if (!enabled(r)) return 'switched off';
    if (overridden) return 'replaced by the emitter\'s';
    if (r.Kind !== KIND.curve) return '';
    const f = factorNow(r.Curve);
    return f ? '×' + fmt(f.factor) + ' (' + f.text + ')' : '';
  });
  const del = el('button', { className: 'ghost x', textContent: '×', title: fromRole ? 'Remove from the role (every emitter with it)' : 'Remove (the model\'s own again)' });
  del.onclick = () => removeRow('ParticleOverrides', r.id);
  return el('div', { className: 'line ' + (fromRole ? 'role' : 'own') + (!enabled(r) || overridden ? ' dim' : '') },
    on, el('span', { textContent: info.name, title: info.tooltip || '' }), middle, now, del);
}

// Property + kind dropdowns and the buttons; `pick` keeps the choice between builds.
function addControls(section, pick, buttons) {
  const fieldSel = el('select', { key: section + '-addField' });
  fieldSel.append(...schema.fields.map((f) => el('option', { value: f.id, textContent: f.name, title: f.tooltip })));
  fieldSel.value = pick.field;
  fieldSel.onchange = () => { pick.field = parseInt(fieldSel.value, 10); };
  const kindSel = el('select', { key: section + '-addKind' });
  kindSel.append(...[0, 1, 2, 3].map((k) => el('option', { value: String(k), textContent: KIND_LABEL[k] })),
    ...rows('Curves').map((c) => el('option', { value: 'c:' + c.id, textContent: '× ' + (c.Name || '#' + c.id) })));
  kindSel.value = pick.kind;
  if (kindSel.value !== pick.kind) { pick.kind = '0'; kindSel.value = '0'; }
  kindSel.onchange = () => { pick.kind = kindSel.value; };
  return el('div', { className: 'row' }, fieldSel, kindSel, ...buttons);
}

// --- the sections ----------------------------------------------------------------------------------------------------------

function renderSaveBar() {
  const changed = TABLES.filter((n) => T[n] && T[n].changes);
  const save = el('button', { textContent: 'Save' + (changed.length ? ' (' + changed.length + ')' : ''), disabled: !changed.length, title: changed.join(', ') || 'nothing unsaved' });
  save.onclick = async () => {
    try { for (const n of changed) await sxc.post('/api/table/save', { name: n }); message = 'saved'; } catch (e) { message = e.message; }
    renderSaveBar();
  };
  const t = T[lastTable] || {};
  const undo = el('button', { className: 'ghost', textContent: 'Undo', disabled: !t.undo, title: 'In ' + lastTable });
  undo.onclick = () => sxc.post('/api/table/undo', { name: lastTable }).catch(fail);
  const redo = el('button', { className: 'ghost', textContent: 'Redo', disabled: !t.redo, title: 'In ' + lastTable });
  redo.onclick = () => sxc.post('/api/table/redo', { name: lastTable }).catch(fail);
  $('saveBar').replaceChildren(save, undo, redo, el('span', { className: 'muted', textContent: message }));
}

builders.left = () => {
  const parts = [];
  const list = el('div', { className: 'list models' });
  for (const m of models) {
    const distance = el('span', { className: 'muted' });
    liveText('left', distance, () => { const now = models.find((x) => x.id === m.id); return now ? fmt(now.distance) + ' yd' : 'gone'; });
    const lines = el('span', { style: 'color:var(--own)' });
    liveText('left', lines, () => { const now = models.find((x) => x.id === m.id); return now && now.lines ? String(now.lines) : ''; });
    const b = el('button', { className: m.id === selModel ? 'current' : '', title: m.key },
      el('span', { textContent: m.name }), distance, el('span', { className: 'muted', textContent: m.emitters }), lines);
    b.onclick = () => { select(m.id, -1); emitters = null; pollEmitters(true); renderAll(); };
    list.append(b);
  }
  parts.push(el('section', { className: 'box' }, el('h2', { textContent: 'Near you' }),
    inWorld ? (models.length ? list : el('p', { className: 'hint', textContent: 'No model with particles within 40 yd in view.' }))
      : el('p', { className: 'hint', textContent: 'Not in the world.' })));

  if (selModel) {
    const info = selModelInfo();
    const key = selKey();
    const grid = el('div', { className: 'emitters' }, ...['#', 'texture', 'role', 'own', 'wind'].map((h) => el('span', { className: 'head', textContent: h })));
    if (emitters && !emitters.error) {
      for (const e of emitters.emitters) {
        if (!e) continue;
        const cls = e.index === selEmitter ? ' sel' : '';
        const pick = () => { select(selModel, e.index); renderAll(); };
        const roleSel = el('select', { key: 'role-' + e.index, 'aria-label': 'Role of emitter ' + e.index });
        roleSel.append(el('option', { value: 0, textContent: '(none)' }), ...rows('ParticleRoles').map((r) => el('option', { value: r.id, textContent: r.Name || '#' + r.id })));
        roleSel.value = roleOf(key, e.index);
        roleSel.onchange = () => setRole(key, e.index, parseInt(roleSel.value, 10));
        const own = ownLines(key, e.index).length;
        const wind = el('span', { className: 'muted' + cls });
        liveText('left', wind, () => { const now = emitters && !emitters.error && emitters.emitters[e.index]; return now ? now.wind : ''; });
        grid.append(
          el('button', { className: 'pick' + cls, textContent: e.index, onclick: pick }),
          el('button', { className: 'pick' + cls, textContent: e.texture || '(by id)', onclick: pick, title: 'bone ' + e.bone }),
          el('span', { className: cls.trim() }, roleSel),
          el('span', { className: cls.trim(), style: 'color:var(--own)', textContent: own || '' }),
          wind);
      }
    }
    parts.push(el('section', { className: 'box' },
      el('h2', { textContent: (info ? info.name : emitters && emitters.name ? emitters.name : 'model') + ': emitters' }),
      emitters && emitters.error ? el('p', { className: 'gone', textContent: emitters.error }) : grid,
      el('p', { className: 'hint', textContent: 'The selected emitter is circled in game, with the overlay closed too.' })));
  }

  const roles = el('section', { className: 'box' }, el('h2', { textContent: 'Roles' }));
  for (const r of rows('ParticleRoles')) {
    const name = el('input', { key: 'rolename-' + r.id, value: r.Name, style: 'width:150px' });
    name.oninput = () => setThrottled('ParticleRoles', r.id, 'Name', name.value);
    const users = roleUsers(r.id);
    const lines = roleLines(r.id);
    const open = el('button', { className: 'ghost', textContent: (openRole === r.id ? '▾ ' : '▸ ') + lines.length + (lines.length === 1 ? ' line' : ' lines') });
    open.onclick = () => { openRole = openRole === r.id ? 0 : r.id; render('left'); };
    const del = el('button', { className: 'ghost x', textContent: '×', disabled: users > 0, title: users ? 'Used by ' + users + ' emitter(s): take it off them first' : 'Delete the role and its lines' });
    del.onclick = () => deleteRole(r.id).catch(fail);
    roles.append(el('div', { className: 'row' }, name, el('span', { className: 'muted', textContent: users + (users === 1 ? ' emitter' : ' emitters') }), open, del));
    if (openRole === r.id) {
      lines.forEach((l) => roles.append(lineRow('left', l, true, false)));
      if (!lines.length) roles.append(el('span', { className: 'hint', textContent: 'No lines yet.' }));
      roles.append(addControls('left', adding.role, [el('button', { textContent: '+ add to the role', onclick: () => addLine({ role: r.id }, adding.role) })]));
    }
  }
  if (!rows('ParticleRoles').length) roles.append(el('p', { className: 'hint', textContent: 'None yet: "Make a role from these lines" on an emitter, or a new one here.' }));
  roles.append(el('div', { className: 'row' }, el('button', { className: 'ghost', textContent: '+ new role', onclick: () => newRole().catch(fail) })));
  parts.push(roles);
  return parts;
};

builders.middle = () => {
  const box = el('section', { className: 'box' });
  const e = selEmitterData();
  if (!e) {
    box.append(el('h2', { textContent: 'Emitter' }), el('p', { className: 'hint', textContent: selModel ? 'Pick an emitter.' : 'Pick a model near you, then an emitter.' }));
    return [box];
  }
  const key = selKey();
  const role = roleOf(key, selEmitter);
  const own = ownLines(key, selEmitter);
  const ownSingle = (r) => own.some((o) => enabled(o) && o.Field === r.Field && o.Kind === r.Kind);
  box.append(el('h2', { textContent: 'Emitter #' + selEmitter + ': ' + (e.texture || '(by id)') }));

  if (role) {
    const detachB = el('button', { className: 'ghost', textContent: 'Detach', title: 'Copy the role\'s lines into this emitter\'s own and drop the role' });
    detachB.onclick = () => detach().catch(fail);
    box.append(el('div', { className: 'row' }, el('span', { className: 'muted', textContent: 'From role' }), el('b', { textContent: roleName(role) }),
      el('span', { className: 'muted', textContent: '(' + roleUsers(role) + ' emitters)' }), el('span', { style: 'flex-grow:1' }), detachB));
    const lines = roleLines(role);
    lines.forEach((r) => box.append(lineRow('middle', r, true, r.Kind !== KIND.curve && ownSingle(r))));
    if (!lines.length) box.append(el('span', { className: 'hint', textContent: 'The role has no lines yet: "+ to the role" below.' }));
  }

  box.append(el('span', { className: 'muted', textContent: 'Own lines' }));
  own.forEach((r) => box.append(lineRow('middle', r, false, false)));
  if (!own.length) box.append(el('span', { className: 'hint', textContent: 'none' }));

  box.append(addControls('middle', adding.emitter, [
    el('button', { textContent: '+ to this emitter', onclick: () => addLine({ key, emitter: selEmitter }, adding.emitter) }),
    el('button', { textContent: '+ to the role', disabled: !role, onclick: () => addLine({ role }, adding.emitter) }),
    el('button', { className: 'ghost', textContent: 'Make a role from these lines', disabled: !own.length && !role, onclick: () => makeRole().catch(fail) })]),
  el('p', { className: 'hint', textContent: 'Base, flat, min and max exist once per property in each place. Off: = 1 is off, × a step curve gives "only at night", a smooth one fades.' }));
  return [box];
};

builders.result = () => {
  const e = selEmitterData();
  if (!e) return [];
  const key = selKey();
  const role = roleOf(key, selEmitter);
  const own = ownLines(key, selEmitter).filter(enabled);
  const fromRole = roleLines(role).filter(enabled);
  const grid = el('div', { className: 'result' }, ...['property', 'base (=)', 'flat ×', 'curves ×', 'min (≥)', 'max (≤)', 'computed', 'in game'].map((h) => el('span', { className: 'h', textContent: h })));

  for (const f of schema.fields) {
    const pick = (kind) => {
      const o = own.filter((r) => r.Field === f.id && r.Kind === kind).pop();
      if (o) return { v: o.Value[0], all: o.Value, src: 'emitter' };
      const r = fromRole.filter((x) => x.Field === f.id && x.Kind === kind).pop();
      return r ? { v: r.Value[0], all: r.Value, src: 'role' } : null;
    };
    // Fields with several values (area, spread, colour...) show them all: "a / b / c".
    const count = f.values > 1 ? f.values : 1;
    const joined = (list) => list.slice(0, count).map(fmt).join(' / ');
    const cell = (kind, placeholder) => {
      const got = pick(kind);
      const ownRow = ownLines(key, selEmitter).find((r) => r.Field === f.id && r.Kind === kind);
      const input = el('input', { type: 'number', step: 'any', key: 'cell-' + f.id + '-' + kind, value: got ? got.v : '',
        style: 'color:' + (got ? (got.src === 'emitter' ? 'var(--own)' : '#9fd0ff') : 'var(--text)') });
      if (typeof placeholder === 'function') onLive('result', () => { input.placeholder = placeholder(); }); else input.placeholder = placeholder;
      const cellKey = key + '/' + selEmitter + '/' + f.id + '/' + kind;
      input.oninput = () => {
        if (input.value === '') { if (ownRow) removeRow('ParticleOverrides', ownRow.id); return; }
        if (!isFinite(input.value)) return;
        if (ownRow) { setThrottled('ParticleOverrides', ownRow.id, 'Value', input.value, 0); return; }
        // One new row however fast the typing: later keystrokes wait for it and the last one is set on it.
        if (creating.has(cellKey)) { creating.get(cellKey).latest = input.value; return; }
        const first = input.value;
        creating.set(cellKey, { latest: first });
        addRow('ParticleOverrides', { Model: key, Emitter: selEmitter, Field: f.id, Kind: kind, Value: [first] }).then((id) => {
          const c = creating.get(cellKey);
          creating.delete(cellKey);
          if (c && c.latest !== first) set('ParticleOverrides', id, 'Value', c.latest, 0);
        }).catch((err) => { creating.delete(cellKey); fail(err); });
      };
      const reset = ownRow ? el('button', { className: 'ghost x', textContent: '↺', title: 'Delete the emitter\'s own', onclick: () => removeRow('ParticleOverrides', ownRow.id) }) : null;
      return el('span', { className: 'cell' }, input, el('span', { className: 'src', textContent: got ? got.src : '' }), reset);
    };
    const curves = fromRole.concat(own).filter((r) => r.Field === f.id && r.Kind === KIND.curve);
    const base = pick(KIND.base), flat = pick(KIND.flat), min = pick(KIND.min), max = pick(KIND.max);
    const touched = curves.length || base || flat || min || max;
    const current = () => selEmitterData() || e;
    const ownList = () => { const c = current(); return (c.ownAll && c.ownAll[f.id]) || [c.own[f.id]]; };
    const compute = () => {
      let factor = 1;
      const parts = curves.map((r) => { const n = factorNow(r.Curve); const v = n ? n.factor : 1; factor *= v; return '×' + fmt(v); });
      const b = base ? base.v : (f.id === 1 ? 0 : current().own[f.id]);
      const raw = b * (flat ? flat.v : 1) * factor;
      let out = raw;
      if (min && out < min.v) out = min.v;
      if (max && out > max.v) out = max.v;
      // Every value of a multi-value field the same way (the factor and the limits on each).
      const bases = base ? base.all : ownList();
      const outs = bases.slice(0, count).map((v) => {
        let x = v * (flat ? flat.v : 1) * factor;
        if (min && x < min.v) x = min.v;
        if (max && x > max.v) x = max.v;
        return x;
      });
      return { parts, raw, out, outs };
    };
    const factors = el('span', { className: 'mono muted' });
    liveText('result', factors, () => compute().parts.join(' ') || '-');
    const applied = el('span', { className: 'applied', style: 'color:' + (touched ? 'var(--ok)' : 'var(--text)') });
    liveText('result', applied, () => {
      const { out, outs } = compute();
      if (count > 1) return joined(outs);
      return f.id === 1 ? (out >= 1 ? 'off' : out <= 0 ? 'on' : fmt(out)) : fmt(out);
    });
    const clamped = el('span', { className: 'clamped' });
    liveText('result', clamped, () => { const { raw, out } = compute(); return count === 1 && out !== raw ? ' ' + (out > raw ? 'raised from ' : 'cut from ') + fmt(raw) : ''; });
    const inGame = el('span', { className: 'mono muted', title: 'What the emitter uses this frame' });
    liveText('result', inGame, () => {
      if (f.id === 1) return '';
      const c = current();
      return count > 1 && c.nowAll && c.nowAll[f.id] ? joined(c.nowAll[f.id]) : fmt(c.now[f.id]);
    });
    grid.append(
      el('span', { textContent: f.name, title: f.tooltip, style: touched ? '' : 'color:var(--muted)' }),
      cell(KIND.base, f.id === 1 ? '0 (on)' : () => (count > 1 ? joined(ownList()) : fmt(current().own[f.id]))),
      cell(KIND.flat, '1'),
      factors,
      cell(KIND.min, 'none'),
      cell(KIND.max, 'none'),
      el('span', {}, applied, clamped),
      inGame);
  }
  return [el('section', { className: 'box', style: 'overflow-x:auto' },
    el('h2', { textContent: 'Emitter #' + selEmitter + ': result now' }), grid,
    el('p', { className: 'hint', textContent: 'Typing in a cell sets the emitter\'s own value (yellow); ↺ deletes it and the role\'s (blue) or the model\'s own (grey) applies again. Empty min / max: no limit. A property with several values (gravity vector, winds, area, spread, spin, colour...) shows them all as a / b / c; its cell edits the first - edit the rest in the lines above.' }))];
};

builders.right = () => {
  const box = el('section', { className: 'box' }, el('h2', { textContent: 'Curves' }));
  const curves = rows('Curves');
  if (!curves.some((c) => c.id === selCurve)) selCurve = curves.length ? curves[0].id : 0;
  const tabs = el('div', { className: 'tabs' });
  for (const c of curves) {
    const factor = el('span', { className: 'mono', style: 'color:#9fd0ff' });
    liveText('right', factor, () => { const f = factorNow(c.id); return f ? '×' + fmt(f.factor) : ''; });
    tabs.append(el('button', { className: 'ghost' + (c.id === selCurve ? ' current' : ''), onclick: () => { selCurve = c.id; render('right'); } },
      (c.Name || '#' + c.id) + ' ', factor));
  }
  tabs.append(el('button', { className: 'ghost', textContent: '+ new curve', onclick: () => newCurve().catch(fail) }));
  box.append(tabs);

  const c = curves.find((x) => x.id === selCurve);
  if (!c) {
    box.append(el('p', { className: 'hint', textContent: 'No curves yet.' }));
    return [box];
  }

  const name = el('input', { key: 'curvename-' + c.id, value: c.Name, style: 'width:150px' });
  name.oninput = () => setThrottled('Curves', c.id, 'Name', name.value);
  const input = el('select', { key: 'curveinput-' + c.id });
  const groups = [];
  for (const i of schema.inputs) if (!groups.includes(i.group || '')) groups.push(i.group || '');
  for (const gname of groups) {
    const og = el('optgroup', { label: gname || 'Inputs' });
    og.append(...schema.inputs.filter((i) => (i.group || '') === gname)
      .map((i) => el('option', { value: i.id, textContent: i.name + (i.unit && i.unit !== 'h' ? ' (' + i.unit + ')' : ''), title: i.tooltip })));
    input.append(og);
  }
  input.value = c.Input;
  input.onchange = () => set('Curves', c.id, 'Input', parseInt(input.value, 10));
  const uses = curveUses(c.id);
  const del = el('button', { className: 'ghost', textContent: 'Delete curve', disabled: uses > 0, title: uses ? 'In use' : 'Delete it and its keys', onclick: () => deleteCurve(c.id).catch(fail) });
  const info = inputInfo(c.Input) || { min: 0, max: 1, wraps: false, name: '?', unit: '' };
  const head = el('div', { className: 'row' }, el('label', {}, 'Name ', name), el('label', {}, 'Input ', input));
  if (info.liquid) {
    const filter = el('select', { key: 'curveliquid-' + c.id, title: 'Which liquids count (LiquidType\'s Type)' });
    filter.append(...(schema.liquids || []).map((l) => el('option', { value: l.id, textContent: l.name })));
    filter.value = c.Liquid || 0;
    filter.onchange = () => set('Curves', c.id, 'Liquid', parseInt(filter.value, 10));
    head.append(el('label', {}, 'Liquid ', filter));
  }
  head.append(el('span', { className: 'muted', textContent: uses ? 'used by ' + uses + (uses === 1 ? ' line' : ' lines') : 'unused' }), del);
  box.append(head);
  if (info.tooltip) box.append(el('p', { className: 'hint', textContent: info.tooltip }));

  // The graph: factor 0..2 over the input's range, the keys, and where the input is now (live).
  const L = 34, R = 508, Tp = 22, B = 162;
  const px = (x) => L + (x - info.min) / (info.max - info.min) * (R - L);
  const py = (v) => B - Math.min(2, Math.max(0, v)) / 2 * (B - Tp);
  let d = '';
  for (let i = 0; i <= 160; i++) { const x = info.min + (info.max - info.min) * i / 160; d += (i ? 'L' : 'M') + px(x).toFixed(1) + ' ' + py(evalCurve(c.id, x)).toFixed(1) + ' '; }
  const g = svg('svg', { class: 'graph', viewBox: '0 0 520 190', role: 'img', 'aria-label': 'The curve: factor over its input' });
  g.append(svg('line', { x1: L, x2: R, y1: py(1), y2: py(1), stroke: '#4a4f58', 'stroke-dasharray': '4 4' }),
    svg('line', { x1: L, x2: R, y1: B, y2: B, stroke: '#3b3f47' }));
  for (const [txt, x, y, anchor] of [['×2', 6, 26], ['×1', 6, py(1) + 4], ['×0', 6, 166], [valueText(info, info.min), L, 182], [valueText(info, info.max), R, 182, 'end']]) {
    const t = svg('text', { x, y, fill: '#a3a8b0', 'font-size': 11 });
    if (anchor) t.setAttribute('text-anchor', anchor);
    t.textContent = txt;
    g.append(t);
  }
  g.append(svg('path', { d, fill: 'none', stroke: '#4a90e2', 'stroke-width': 2 }));
  const marker = svg('line', { x1: 0, x2: 0, y1: 18, y2: B, stroke: '#f0c860', 'stroke-width': 1.5, visibility: 'hidden' });
  const dot = svg('circle', { cx: 0, cy: 0, r: 4, fill: '#f0c860', visibility: 'hidden' });
  g.append(marker, dot);
  for (const k of keysOf(c.id)) g.append(svg('circle', { cx: px(k.At), cy: py(k.Factor), r: 5, fill: '#16171a', stroke: '#e8e8e8', 'stroke-width': 2 }));
  const caption = el('p', { className: 'hint' });
  onLive('right', () => {
    const v = curveInputNow(c);
    const shown = v !== undefined;
    marker.setAttribute('visibility', shown ? 'visible' : 'hidden');
    dot.setAttribute('visibility', shown ? 'visible' : 'hidden');
    if (!shown) { caption.textContent = 'Select an emitter to see where the input is now.'; return; }
    const x = px(Math.min(info.max, Math.max(info.min, v)));
    marker.setAttribute('x1', x); marker.setAttribute('x2', x);
    dot.setAttribute('cx', x); dot.setAttribute('cy', py(evalCurve(c.id, v)));
    const where = placeText(emitterNow());
    caption.textContent = 'Now: ' + inputText(c.Input, v) + ' gives ×' + fmt(evalCurve(c.id, v)) + ' (yellow' + (info.local ? ', at the selected emitter' : '') + ')' +
      (where ? ' - ' + where : '') + '.';
  });
  box.append(g, caption);

  const keys = el('div', { className: 'keys' }, ...['at (' + info.name.toLowerCase() + ')', 'factor', 'to the next', ''].map((h) => el('span', { className: 'muted', textContent: h })));
  for (const k of rows('CurveKeys').filter((k) => k.Curve === c.id).sort((a, b) => a.At - b.At || a.id - b.id)) {
    const at = el('input', { type: 'number', step: 'any', key: 'at-' + k.id, value: k.At });
    at.oninput = () => { if (at.value !== '' && isFinite(at.value)) setThrottled('CurveKeys', k.id, 'At', at.value); };
    const factor = el('input', { type: 'number', step: 0.05, key: 'factor-' + k.id, value: k.Factor });
    factor.oninput = () => { if (factor.value !== '' && isFinite(factor.value)) setThrottled('CurveKeys', k.id, 'Factor', factor.value); };
    const ease = el('select', { key: 'ease-' + k.id });
    ease.append(...EASES.map(([v, n]) => el('option', { value: v, textContent: n })));
    ease.value = k.Ease;
    ease.onchange = () => set('CurveKeys', k.id, 'Ease', parseInt(ease.value, 10));
    keys.append(at, factor, ease, el('button', { className: 'ghost x', textContent: '×', title: 'Remove the key', onclick: () => removeRow('CurveKeys', k.id) }));
  }
  const addKey = el('button', { className: 'ghost', textContent: '+ key' });
  addKey.onclick = () => {
    const k = keysOf(c.id);
    const at = k.length ? Math.min(info.max, k[k.length - 1].At + (info.max - info.min) / 10) : info.min;
    addRow('CurveKeys', { Curve: c.id, At: Math.round(at * 100) / 100, Factor: 1, Ease: 0 }).catch(fail);
  };
  box.append(keys, el('div', { className: 'row' }, addKey),
    el('p', { className: 'hint', textContent: 'Before the first key and after the last, the curve holds the end factor. ' + (info.wraps ? 'The time of day wraps: after the last key it runs on to the first.' : '') }));
  return [box];
};

// --- live --------------------------------------------------------------------------------------------------------------

let modelIds = '';
async function pollModels() {
  try {
    const r = await sxc.get('/api/readout', { name: 'particles.models', arg: 40 });
    inWorld = r.inWorld;
    models = r.models;
    // The overlay's panel may have picked another one: follow it (not right after picking here).
    if (Date.now() - selectedAt > 2000 && r.selected && r.selected.model && r.selected.model !== selModel &&
        models.some((m) => m.id === r.selected.model)) {
      selModel = r.selected.model;
      selEmitter = r.selected.emitter;
      emitters = null;
      await pollEmitters(true);
      renderAll();
      return;
    }
    // The list is built again only when other models came or went; distances follow in place.
    const ids = (inWorld ? '1' : '0') + models.map((m) => m.id).join(',');
    if (ids !== modelIds) { modelIds = ids; render('left'); } else updateLive('left');
  } catch (e) { /* the link shows it */ }
}

let emitterShape = '';
async function pollEmitters(force) {
  if (!selModel) return;
  try {
    emitters = await sxc.get('/api/readout', { name: 'particles.emitters', arg: selModel });
  } catch (e) { emitters = { error: e.message }; }
  const shape = selModel + ':' + selEmitter + ':' + (emitters.error ? 'gone' : emitters.emitters.length);
  if (force || shape !== emitterShape) { emitterShape = shape; renderAll(); } else updateLive();
}

let loading = false, again = [];
async function reloadTables(names) {
  if (loading) { again.push(...names); return; }
  loading = true;
  try { for (const n of new Set(names)) await loadTable(n); } catch (e) { message = e.message; }
  loading = false;
  renderAll();
  if (again.length) { const next = again; again = []; reloadTables(next); }
}

sxc.onTables((state) => {
  const changed = [];
  for (const n of TABLES) {
    const s = state[n];
    if (!s) continue;
    if (!T[n] || T[n].generation !== s.generation) changed.push(n);
    if (T[n]) Object.assign(T[n], { changes: s.changes, undo: s.undo, redo: s.redo });
  }
  if (changed.length) reloadTables(changed); else renderSaveBar();
});

sxc.onLink((up) => {
  $('link').textContent = up ? 'live' : 'no client (retrying)';
  $('link').className = 'status ' + (up ? 'on' : 'off');
});

async function pollPlayer() {
  try {
    const p = await sxc.get('/api/readout', { name: 'player' });
    $('player').textContent = p.inWorld ? p.zone + (p.subzone ? ' · ' + p.subzone : '') : 'not in the world';
  } catch (e) { $('player').textContent = ''; }
}

window.addEventListener('pagehide', () => {
  navigator.sendBeacon('/api/command?token=' + encodeURIComponent(sxc.token) + '&name=particles.select&arg=');
});

(async () => {
  try {
    schema = await sxc.get('/api/readout', { name: 'particles.schema' });
    for (const n of TABLES) await loadTable(n);
  } catch (e) { message = e.message; }
  sxc.connect();
  renderAll();
  pollModels();
  pollPlayer();
  setInterval(pollModels, 1000);
  setInterval(() => pollEmitters(false), 300);
  setInterval(pollPlayer, 2000);
})();
