// The physics editor's page (kb: physics-editor, web-tools): the models near the player, a model's bones, its bodies and
// joints (PhysicsBodies, PhysicsJoints) with their fields. "+ body" asks the client to fit a body to a bone and join it to
// the bone's parent; everything else is the generic table API.
//
// Rendering as on the particle page (kb: web-tools, Lessons): a section is built when its data changes, never while an input
// in it has the focus; live text is updated in place.
'use strict';

const TABLES = ['PhysicsBodies', 'PhysicsJoints', 'ModelBones', 'ModelBoneRules'];
let islands = null;        // the selected model's islands (physics.islands)
let selNewBone = 0;        // a ModelBones row id
let newBonePick = '';      // what the next new bone takes: 'g<geoset>' or 'i<island>'
let drawShapes = true;     // the added bone's rules drawn in the world
const hiddenRules = new Set();
function show(arg) { return sxc.post('/api/command', { name: 'physics.show', arg }).catch(fail); }
function sendShapes() { show('shapes=' + (drawShapes ? 1 : 0)); show('hide=' + [...hiddenRules].join(',')); }
// The island an island rule at `p` would take, lit in the world (cyan); none: the picked one, if any.
function hoverIsland(p) {
  const picked = newBonePick[0] === 'i' ? (islands || [])[Number(newBonePick.slice(1))] : null;
  const at = p || (picked ? picked.top : null);
  show('hover=' + (at ? selModel + ':' + at.join(',') : ''));
}
const RULE_USES = {
  0: ['Geoset', 'Radius', 'Falloff', 'OnlyBone'],        // submesh
  1: ['A', 'OnlyBone'],                                  // island
  2: ['A', 'Radius', 'Falloff', 'OnlyBone'],             // sphere
  3: ['A', 'B', 'Radius', 'Falloff', 'OnlyBone'],        // capsule
  4: ['A', 'B', 'Falloff', 'OnlyBone']                   // box
};
const RULE_NAMES = { 0: 'submesh', 1: 'island', 2: 'sphere', 3: 'capsule', 4: 'box' };
const T = {};
let models = [];
let inWorld = false;
let selModel = '';
let model = null;          // the readout of the selected model (bones)
let selBone = -1;
let selBody = 0;           // a PhysicsBodies row id
let lastTable = 'PhysicsBodies';
let message = '';
let selectedAt = 0;

const $ = (id) => document.getElementById(id);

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

function fmt(v) { return v === undefined || v === null || !isFinite(v) ? '-' : (Math.round(v * 100) / 100).toFixed(2); }
function modelKey(path) { let k = (path || '').toLowerCase().replace(/\//g, '\\'); if (k.endsWith('.mdx')) k = k.slice(0, -4) + '.m2'; return k; }
function rows(name) { return T[name] ? T[name].rows : []; }

// --- sections ------------------------------------------------------------------------------------------------------------

const live = { left: [], middle: [], right: [] };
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
  for (const f of live[id]) f();
}

function renderAll() { for (const id of Object.keys(builders)) render(id); renderSaveBar(); }
function liveText(section, node, fn) { live[section].push(() => { const t = fn(); if (node.textContent !== t) node.textContent = t; }); return node; }
function updateLive(id) { for (const f of live[id]) f(); }

document.addEventListener('focusout', () => setTimeout(() => { for (const id of [...dirty]) render(id); }, 0));
document.addEventListener('change', (e) => { if (e.target.tagName === 'SELECT') e.target.blur(); }, true);

// --- tables --------------------------------------------------------------------------------------------------------------

async function loadTable(name) {
  const d = await sxc.get('/api/table', { name });
  d.rows = d.rows.map((r) => { const o = {}; d.fields.forEach((f, i) => { o[f.name] = r[i]; }); o.id = r[0]; return o; });
  T[name] = { ...(T[name] || {}), ...d };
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

// A new row with its values (one set per field and element); its id.
async function addRow(name, values) {
  lastTable = name;
  const r = await sxc.post('/api/table/add', { name });
  for (const [field, v] of Object.entries(values)) {
    if (Array.isArray(v)) { for (let e = 0; e < v.length; e++) await sxc.post('/api/table/set', { name, id: r.id, field, element: e, value: v[e] }); }
    else await sxc.post('/api/table/set', { name, id: r.id, field, element: 0, value: v });
  }
  return r.id;
}

async function removeRow(name, id) {
  lastTable = name;
  await sxc.post('/api/table/remove', { name, id }).catch(fail);
}

function fail(e) { message = e.message; renderSaveBar(); }

// --- what belongs to what ---------------------------------------------------------------------------------------------------

function selInfo() { return models.find((m) => m.id === selModel); }
function selKey() { return model && !model.error ? model.key : (selInfo() || {}).key || ''; }
function bodiesOf(key) { return rows('PhysicsBodies').filter((r) => modelKey(r.Model) === key); }
function jointsOf(key) { return rows('PhysicsJoints').filter((r) => modelKey(r.Model) === key); }
// A body's bone now: on an added bone, where its row sits in the model this load (its Bone field is only a note then).
function boneOfBody(b) { return b.ModelBone ? boneIndexOfRow(b.ModelBone) : b.Bone; }
function bodyOnBone(key, bone) { return bodiesOf(key).find((r) => boneOfBody(r) === bone); }
function bodyName(id) {
  const b = rows('PhysicsBodies').find((r) => r.id === id);
  if (!b) return '#' + id;
  const bone = boneOfBody(b);
  return (b.Name || 'body ' + id) + ' (' + (b.ModelBone ? newBoneName(b.ModelBone) + (bone >= 0 ? ', bone ' + bone : ', not placed') : 'bone ' + bone) + ')';
}

// --- a row's fields as a form, from the table's schema ------------------------------------------------------------------

// opts: custom(fieldName) -> an element in place of the editor; extra(fieldName) -> an element after it; unused(fieldName)
// -> a reason when the field does nothing for this row (dimmed and locked).
function form(name, row, skip, section, opts) {
  const t = T[name];
  const o = opts || {};
  const box = el('div', { className: 'form' });
  let group = '';
  for (const f of t.fields) {
    if (f.hidden || skip.includes(f.name)) continue;
    if (f.group && f.group !== group) { group = f.group; box.append(el('div', { className: 'group', textContent: group })); }
    const why = o.unused ? o.unused(f.name) : '';
    const custom = o.custom ? o.custom(f.name) : null;
    const input = custom || editor(name, row, f, section);
    if (why) { input.querySelectorAll ? input.querySelectorAll('input,select').forEach((x) => { x.disabled = true; }) : null; if (input.tagName === 'INPUT' || input.tagName === 'SELECT') input.disabled = true; }
    const cell = el('span', { className: 'row', style: why ? 'opacity:0.35' : '', title: why || f.tooltip || '' }, input, o.extra ? o.extra(f.name) : null);
    box.append(el('span', { textContent: f.label || f.name, title: (why ? why + '\n' : '') + (f.tooltip || ''), style: why ? 'opacity:0.35' : '' }), cell);
  }
  return box;
}

// Which joint fields each joint type uses (the rest are dimmed).
const JOINT_USES = {
  0: ['Axis', 'Limits', 'Cone', 'Motor', 'Target'],   // shoulder
  1: ['Axis', 'Limits', 'Motor', 'Target'],           // hinge
  2: ['Spring'],                                      // weld
  3: []                                               // ball
};
const JOINT_ALWAYS = ['BodyA', 'Type', 'Anchor', 'Flags', 'Comment'];
const JOINT_NAMES = { 0: 'shoulder', 1: 'hinge', 2: 'weld', 3: 'ball' };
const TYPE_HELP = {
  0: 'Shoulder: a ball in a socket. The piece may tilt away from where it rests by up to Cone degrees in any direction, and turn around its own axis (Axis) by Limits degrees. A hanging lamp, a chain link.',
  1: 'Hinge: turns around one pin only, like a door. Axis is the pin\'s direction (0,0,1: a pin standing up, it turns sideways; 1,0,0: a pin along x, it swings forward and back). Limits: how far each way. A lid, a sign on two rings.',
  2: 'Weld: held in place, as if welded - but Spring makes it springy: 0 Hz is rigid, a few Hz wobbles back (an antenna, a feather). Axis and limits do nothing.',
  3: 'Ball: a ball in a socket with no limits at all - it may turn any way. A rope link. Axis and limits do nothing.'
};
let showLimits = false;

// --- mass: density x the shape's volume ---------------------------------------------------------------------------------

let showMass = false;
function volumeOf(b) {
  const r = Math.max(0.005, b.Radius || 0);
  if (b.Shape === 1) return 4 / 3 * Math.PI * r ** 3;
  if (b.Shape === 2) return 8 * Math.max(0.005, Math.abs(b.B[0])) * Math.max(0.005, Math.abs(b.B[1])) * Math.max(0.005, Math.abs(b.B[2]));
  const len = Math.hypot(b.B[0] - b.A[0], b.B[1] - b.A[1], b.B[2] - b.A[2]);
  return Math.PI * r * r * len + 4 / 3 * Math.PI * r ** 3;
}
function massOf(b) { return (b.Density > 0 ? b.Density : 1000) * volumeOf(b); }

// --- what a body hangs from ----------------------------------------------------------------------------------------------

// The highest and lowest point of a body's shape, in model space (a capsule's ends out to its surface, a sphere's or a
// box's top and bottom); null without the bone's pivot.
function bodyEnds(b) {
  const pivot = pivotOf(boneOfBody(b));
  if (!pivot) return null;
  const at = (v) => [pivot[0] + v[0], pivot[1] + v[1], pivot[2] + v[2]];
  const r = Math.max(0.005, b.Radius || 0);
  if (b.Shape === 1) { const c = at(b.A); return { top: [c[0], c[1], c[2] + r], bottom: [c[0], c[1], c[2] - r] }; }
  if (b.Shape === 2) { const c = at(b.A); const h = Math.abs(b.B[2]); return { top: [c[0], c[1], c[2] + h], bottom: [c[0], c[1], c[2] - h] }; }
  let hi = at(b.A), lo = at(b.B);
  if (hi[2] < lo[2]) [hi, lo] = [lo, hi];
  const d = [hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]];
  const l = Math.hypot(d[0], d[1], d[2]);
  const u = l > 1e-6 ? d.map((x) => x / l) : [0, 0, 1];
  return { top: hi.map((x, k) => x + u[k] * r), bottom: lo.map((x, k) => x - u[k] * r) };
}

function pivotOf(bone) { const b = model && !model.error ? model.bones.find((x) => x.index === bone) : null; return b ? b.pivot : null; }
function jointOf(bodyId) { return jointsOf(selKey()).find((j) => j.BodyB === bodyId); }
function hangsFromText(j) {
  if (!j) return 'nothing';
  if (j.BodyA) return bodyName(j.BodyA);
  if (j.HangNew) return newBoneName(j.HangNew) + ' (follows it)';
  if (j.HangBone) return 'bone ' + (j.HangBone - 1) + ' (follows it)';
  return 'its bone\'s parent (follows it)';
}

function editor(name, row, f, section) {
  const value = row[f.name];
  if (f.target === 'PhysicsBodies') {
    // A body of this model, or 0: the bone's parent.
    const s = el('select', { title: f.tooltip || '' });
    s.append(el('option', { value: 0, textContent: f.name === 'BodyA' ? '0: the bone\'s parent (follows it)' : '-' }));
    for (const b of bodiesOf(modelKey(row.Model))) s.append(el('option', { value: b.id, textContent: bodyName(b.id) }));
    s.value = value;
    s.onchange = () => set(name, row.id, f.name, s.value);
    return s;
  }
  if (f.type === 'enum') {
    const s = el('select', { title: f.tooltip || '' });
    s.append(...f.values.map((o) => el('option', { value: o.value, textContent: o.name })));
    s.value = value;
    s.onchange = () => set(name, row.id, f.name, s.value);
    return s;
  }
  if (f.type === 'flags') {
    const box = el('span', { className: 'row' });
    for (const b of f.bits) {
      const c = el('input', { type: 'checkbox', checked: ((value >>> 0) & b.value) !== 0 });
      c.onchange = () => set(name, row.id, f.name, c.checked ? ((row[f.name] | b.value) >>> 0) : ((row[f.name] & ~b.value) >>> 0));
      box.append(el('label', {}, c, ' ' + b.name));
    }
    return box;
  }
  if (f.type === 'string' || f.type === 'text' || f.type === 'path') {
    const i = el('input', { type: 'text', value: value || '', title: f.tooltip || '' });
    i.oninput = () => setThrottled(name, row.id, f.name, i.value);
    return i;
  }
  if (f.count > 1) {
    const box = el('span', { className: 'vec' });
    for (let k = 0; k < f.count; k++) {
      const i = el('input', { type: 'number', step: 'any', value: fmtIn(value[k]) });
      i.oninput = () => { if (i.value !== '' && isFinite(i.value)) setThrottled(name, row.id, f.name, i.value, k); };
      box.append(i);
    }
    return box;
  }
  const i = el('input', { type: 'number', step: f.type === 'float' ? 'any' : '1', value: fmtIn(value), title: f.tooltip || '' });
  i.oninput = () => { if (i.value !== '' && isFinite(i.value)) setThrottled(name, row.id, f.name, i.value); };
  return i;
}

function fmtIn(v) { return typeof v === 'number' ? Math.round(v * 10000) / 10000 : v; }

// --- the sections ------------------------------------------------------------------------------------------------------------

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

function select(modelId, bone) {
  selModel = modelId;
  selBone = bone;
  selectedAt = Date.now();
  sxc.post('/api/command', { name: 'physics.select', arg: modelId ? modelId + ':' + bone : '' }).catch(fail);
}

builders.left = () => {
  const list = el('div', { className: 'list models phys' });
  for (const m of models) {
    const distance = el('span', { className: 'muted' });
    liveText('left', distance, () => { const now = models.find((x) => x.id === m.id); return now ? fmt(now.distance) + ' yd' : 'gone'; });
    const badge = m.physics === 'none' ? el('span') : el('span', { className: 'badge ' + m.physics, textContent: m.physics });
    const b = el('button', { className: m.id === selModel ? 'current' : '', title: m.key },
      el('span', { textContent: m.name }), distance, el('span', { className: 'muted', textContent: m.bones }), badge);
    b.onclick = () => { select(m.id, -1); selBody = 0; model = null; pollModel(true); };
    list.append(b);
  }
  return [el('section', { className: 'box' }, el('h2', { textContent: 'Near you' }),
    inWorld ? (models.length ? list : el('p', { className: 'hint', textContent: 'No model within 30 yd in view.' }))
      : el('p', { className: 'hint', textContent: 'Not in the world.' }),
    el('p', { className: 'hint', textContent: 'Columns: distance, bones, where its physics comes from (file: retail\'s own - kept for now; editor: these rows).' }))];
};

// The bones as a tree: depth by parent, children after their parent.
function boneOrder(bones) {
  const children = new Map();
  for (const b of bones) { const p = b.parent; if (!children.has(p)) children.set(p, []); children.get(p).push(b); }
  const out = [];
  const walk = (parent, depth) => { for (const b of children.get(parent) || []) { out.push([b, depth]); walk(b.index, depth + 1); } };
  walk(-1, 0);
  for (const b of bones) if (!out.some(([x]) => x === b)) out.push([b, 0]);   // anything a broken parent index left out
  return out;
}

builders.middle = () => {
  if (!selModel) return [el('section', { className: 'box' }, el('h2', { textContent: 'Bones' }), el('p', { className: 'hint', textContent: 'Pick a model.' }))];
  if (!model) return [el('section', { className: 'box' }, el('h2', { textContent: 'Bones' }), el('p', { className: 'hint', textContent: 'loading…' }))];
  if (model.error) return [el('section', { className: 'box' }, el('h2', { textContent: 'Bones' }), el('p', { className: 'hint gone', textContent: model.error }))];
  const key = model.key;
  const list = el('div', { className: 'bones' });
  for (const [b, depth] of boneOrder(model.bones.filter((x) => !x.added || x.row))) {   // free spares left out
    const body = bodyOnBone(key, b.index);
    const label = '#' + b.index + (b.added ? (b.row ? '  ' + newBoneName(b.row) : '  spare') : '') + (b.keyBone >= 0 ? '  key ' + b.keyBone : '');
    const btn = el('button', { className: b.index === selBone ? 'current' : '', title: 'flags 0x' + (b.flags >>> 0).toString(16) + ', pivot ' + b.pivot.map(fmt).join(' ') },
      el('span', { className: 'name', textContent: ' '.repeat(depth * 2) + label }),
      b.animated ? el('span', { className: 'badge anim', textContent: 'animated' }) : el('span'),
      el('span', { className: 'muted', textContent: b.vertices + ' verts' }),
      body ? el('span', { className: 'badge body', textContent: 'body' }) : el('span'));
    btn.onclick = () => { select(selModel, b.index); if (body) selBody = body.id; renderAll(); };
    list.append(btn);
  }
  const bone = model.bones.find((b) => b.index === selBone);
  const has = bone ? bodyOnBone(key, bone.index) : null;
  const blocked = model.physics === 'file';
  const add = el('button', { textContent: bone ? '+ body on bone #' + bone.index : '+ body (pick a bone)', disabled: !bone || !!has || blocked });
  add.onclick = async () => {
    try {
      const r = await sxc.post('/api/command', { name: 'physics.add', arg: selModel + ':' + selBone });
      if (r.error) { fail(new Error(r.error)); return; }
      selBody = r.body;
      message = 'body ' + r.body + ' added';
      lastTable = 'PhysicsBodies';
    } catch (e) { fail(e); }
  };
  const hints = [];
  if (bone) hints.push('Bone ' + bone.index + (bone.parent >= 0 ? ' (under bone ' + bone.parent + ')' : ' (the root)') + ': pivot ' + bone.pivot.map(fmt).join(', ') + ' (yd, model axes).');
  if (blocked) hints.push('This model has physics of its own (a retail file): the editor leaves it alone for now.');
  if (bone && !bone.vertices) hints.push('Nothing is skinned mostly to this bone: a body here moves only the bones below it. A part that hangs without a bone of its own waits for the bone adder.');
  if (bone && bone.animated) hints.push('This bone has its own animation: the new joint springs back to it.');
  return [el('section', { className: 'box' }, el('h2', { textContent: 'Bones of ' + model.name }), list,
    el('div', { className: 'row' }, add),
    ...hints.map((h) => el('p', { className: 'hint', textContent: h })),
    el('p', { className: 'hint', textContent: 'The selected bone is marked in the world (yellow) with the vertices it moves as dots (yellow: all of their weight, red: a little); the bodies drawn as lines: simulated orange, following blue.' })),
    addedBonesBox()];
};

// --- bones added to the model (ModelBones, ModelBoneRules) ---------------------------------------------------------------

function newBonesOf(key) { return rows('ModelBones').filter((r) => modelKey(r.Model) === key); }
function rulesOf(boneId) { return rows('ModelBoneRules').filter((r) => r.Bone === boneId); }
function newBoneName(id) { const b = rows('ModelBones').find((r) => r.id === id); return b ? (b.Name || 'new bone ' + id) : '#' + id; }
function boneIndexOfRow(rowId) { const b = model && !model.error ? model.bones.find((x) => x.row === rowId) : null; return b ? b.index : -1; }

async function newBone(name, parentBone, rule) {
  try {
    // An added bone as parent goes by its row (ParentNew); a free spare isn't a parent at all.
    const pb = model.bones.find((x) => x.index === parentBone);
    const parent = pb && pb.added ? (pb.row ? { ParentBone: 0, ParentNew: pb.row } : { ParentBone: 0 }) : { ParentBone: parentBone };
    const id = await addRow('ModelBones', { Name: name, Model: model.path, ...parent, PivotMode: 0, KeyBone: -1 });
    await addRow('ModelBoneRules', { Bone: id, Mode: 0, OnlyBone: -1, ...rule });
    selNewBone = id;
    lastTable = 'ModelBones';
    message = 'new bone ' + id + ' added';
  } catch (e) { fail(e); }
}

function addedBonesBox() {
  const key = model.key;
  const added = model.added || {};
  const free = added.loaded ? added.total - added.original - added.used : 0;
  const status = added.loaded
    ? (added.total - added.original) + ' bone(s) added to this model: ' + added.used + ' taken, ' + free + ' spare' +
      (added.waiting ? ' - ' + added.waiting + ' row(s) wait: no spare left, load the model again (leave the area and come back)' : '')
    : (added.waiting ? added.waiting + ' row(s) wait for this model to load again (leave the area and come back): it loaded without spare bones.'
      : 'This model loaded without spare bones: a new bone applies when it loads again (leave the area and come back). Models with rows, or all models (Settings > Models), load with spares.');

  // A new bone: pick what it starts from (a submesh or an island), then add it. More rules refine it afterwards. A list,
  // not a select, so the island under the mouse can light up in the world.
  const source = el('div', { className: 'list', style: 'max-height:240px;overflow:auto' });
  const pickRow = (value, text, hint, onHover) => {
    const b = el('button', { className: newBonePick === value ? 'current' : '', style: 'grid-template-columns: 1fr auto', title: hint },
      el('span', { textContent: text[0] }), el('span', { className: 'muted', textContent: text[1] }));
    b.onclick = () => { newBonePick = newBonePick === value ? '' : value; hoverIsland(null); render('middle'); };
    if (onHover) { b.onmouseenter = onHover; b.onmouseleave = () => hoverIsland(null); }
    source.append(b);
  };
  for (const g of model.geosets || []) pickRow('g' + g.id, ['geoset ' + g.id + ' (a whole submesh)', g.vertices + ' verts'], 'Every submesh with this geoset id');
  if (!islands) source.append(el('p', { className: 'hint', textContent: 'islands: loading…' }));
  (islands || []).forEach((is, i) => pickRow('i' + i, ['island ' + i + ' - top at z ' + fmt(is.top[2]), is.vertices + ' verts, bone ' + is.bone],
    'A connected piece of mesh (lit cyan in the world). Top vertex ' + is.top.map(fmt).join(' ') + ', geoset ' + is.geoset, () => hoverIsland(is.top)));
  const addBone = el('button', { textContent: '+ add bone', disabled: !newBonePick, title: 'A new bone taking what you picked (a row of ModelBones and its first rule)' });
  addBone.onclick = () => {
    const v = newBonePick;
    if (v[0] === 'g') newBone('geoset ' + v.slice(1), 0, { Kind: 0, Geoset: Number(v.slice(1)) });
    else if (v[0] === 'i') {
      const is = (islands || [])[Number(v.slice(1))];
      // Its top vertex, not its centre: a ring's or a shade's centre is in the air, nearer another piece.
      if (is) newBone('island ' + v.slice(1), is.bone, { Kind: 1, A: is.top });
    }
    newBonePick = '';
    hoverIsland(null);
  };
  const pickHint = el('p', { className: 'hint', textContent: 'What a new bone takes to begin with: a whole submesh, or an island - a piece of mesh joined by its triangles (and points within 1 mm), listed top to bottom. Hover an island to light it in the world.' });

  const list = el('div', { className: 'list' });
  for (const b of newBonesOf(key)) {
    const index = boneIndexOfRow(b.id);
    const btn = el('button', { className: b.id === selNewBone ? 'current' : '', style: 'grid-template-columns: 1fr 90px 60px' },
      el('span', { textContent: b.Name || 'new bone ' + b.id }), el('span', { className: 'muted', textContent: index >= 0 ? 'bone ' + index : 'waits' }),
      el('span', { className: 'muted', textContent: rulesOf(b.id).length + ' rule(s)' }));
    btn.onclick = () => { selNewBone = b.id; if (index >= 0) select(selModel, index); renderAll(); };
    list.append(btn);
  }

  const parts = [el('h2', { textContent: 'Added bones' }), el('p', { className: 'hint', textContent: status }), pickHint, source, el('div', { className: 'row' }, addBone)];
  if (newBonesOf(key).length) parts.push(list);

  const b = newBonesOf(key).find((x) => x.id === selNewBone);
  if (b) {
    const parentOpts = {
      // One picker for ParentBone and ParentNew: the file's bones by number, added bones by row.
      custom: (n) => {
        if (n !== 'ParentBone') return null;
        const s = el('select', { title: 'The bone it hangs from: one of the file\'s, or another added bone (a chain)' });
        s.append(el('option', { value: 'f-1', textContent: 'the model\'s root' }));
        for (const bone of model.bones) if (!bone.added) s.append(el('option', { value: 'f' + bone.index, textContent: 'bone ' + bone.index }));
        for (const o of newBonesOf(key)) if (o.id !== b.id) s.append(el('option', { value: 'r' + o.id, textContent: newBoneName(o.id) + ' (added)' }));
        s.value = b.ParentNew ? 'r' + b.ParentNew : 'f' + b.ParentBone;
        if (s.selectedIndex < 0) s.append(el('option', { value: s.value = 'f' + b.ParentBone, textContent: 'bone ' + b.ParentBone + ' (not one of the file\'s - pick again)' }));
        s.onchange = async () => {
          const v = s.value;
          if (v[0] === 'r') { await set('ModelBones', b.id, 'ParentNew', v.slice(1)); await set('ModelBones', b.id, 'ParentBone', 0); }
          else { await set('ModelBones', b.id, 'ParentBone', v.slice(1)); await set('ModelBones', b.id, 'ParentNew', 0); }
        };
        return s;
      },
      unused: (n) => n === 'Pivot' && b.PivotMode !== 2 ? 'Read only when PivotMode is the defined Pivot point' : ''
    };
    const del = el('button', { className: 'ghost', textContent: 'Delete this bone', title: 'And its rules; bodies on it lose their bone' });
    del.onclick = async () => {
      for (const r of rulesOf(b.id)) await removeRow('ModelBoneRules', r.id);
      await removeRow('ModelBones', b.id);
      selNewBone = 0;
    };
    parts.push(el('h2', { textContent: newBoneName(b.id) + (boneIndexOfRow(b.id) >= 0 ? ' (bone ' + boneIndexOfRow(b.id) + ')' : ' (waits for a bone)') }),
      form('ModelBones', b, ['ID', 'Model', 'ParentNew'], 'middle', parentOpts), el('div', { className: 'row' }, del));

    for (const r of rulesOf(b.id)) {
      const uses = RULE_USES[r.Kind] || [];
      const opts = { unused: (n) => ['Kind', 'Mode', 'Flags', 'Comment'].includes(n) || uses.includes(n) ? '' : 'Not used by a ' + (RULE_NAMES[r.Kind] || 'rule of this kind') };
      // An island's point snapped onto the mesh: exact, so a nearby piece can't take over when the mesh is close.
      opts.extra = (n) => {
        if (n !== 'A' || r.Kind !== 1) return null;
        const snap = el('button', { className: 'ghost', textContent: 'snap', title: 'Move A onto the nearest vertex of the model' });
        snap.onclick = async () => {
          try {
            const res = await sxc.post('/api/command', { name: 'physics.snap', arg: selModel + ':' + r.A.join(',') });
            if (res.error) { fail(new Error(res.error)); return; }
            for (let k = 0; k < 3; k++) await set('ModelBoneRules', r.id, 'A', res.at[k], k);
            render('middle');
          } catch (e) { fail(e); }
        };
        return snap;
      };
      const delR = el('button', { className: 'ghost', textContent: 'Delete rule' });
      delR.onclick = () => removeRow('ModelBoneRules', r.id);
      const drawn = el('label', { title: 'Draw this rule\'s shape in the world' }, el('input', { type: 'checkbox', checked: !hiddenRules.has(r.id),
        onchange: (e) => { if (e.target.checked) hiddenRules.delete(r.id); else hiddenRules.add(r.id); sendShapes(); } }), ' draw');
      const ruleBox = el('div', { className: 'box', style: 'background:#1f2228' },
        el('div', { className: 'row', style: 'justify-content:space-between' }, el('span', { className: 'muted', textContent: (r.Mode === 1 ? 'cut out: ' : 'add: ') + (RULE_NAMES[r.Kind] || 'rule') + ' (rule ' + r.id + ')' }), drawn),
        form('ModelBoneRules', r, ['ID', 'Bone'], 'middle', opts), el('div', { className: 'row' }, delR));
      // The rule being worked on drawn brighter in the world.
      ruleBox.addEventListener('focusin', () => show('focus=' + r.id));
      ruleBox.addEventListener('mouseenter', () => show('focus=' + r.id));
      ruleBox.addEventListener('mouseleave', () => { if (!ruleBox.contains(document.activeElement)) show('focus=0'); });
      parts.push(ruleBox);
    }

    const kind = el('select');
    Object.entries(RULE_NAMES).forEach(([v, n]) => kind.append(el('option', { value: v, textContent: n })));
    const pivot = (() => { const i = boneIndexOfRow(b.id); const bone = i >= 0 ? model.bones.find((x) => x.index === i) : null; return bone ? bone.pivot : [0, 0, 0]; })();
    const addRule = (mode) => addRow('ModelBoneRules', { Bone: b.id, Kind: Number(kind.value), Mode: mode, OnlyBone: -1, A: pivot, B: [0.1, 0.1, 0.1], Radius: 0.2 }).catch(fail);
    const drawAll = el('label', { title: 'This bone\'s rules drawn in the world: adds green, cut-outs red, the falloff\'s outer edge fainter, the rule under the mouse brighter' },
      el('input', { type: 'checkbox', checked: drawShapes, onchange: (e) => { drawShapes = e.target.checked; sendShapes(); } }), ' draw the shapes in the world');
    parts.push(el('div', { className: 'row' }, kind, el('button', { className: 'ghost', textContent: '+ add rule', onclick: () => addRule(0) }),
      el('button', { className: 'ghost', textContent: '+ cut-out rule', onclick: () => addRule(1) }), drawAll),
      el('p', { className: 'hint', textContent: 'The adds together are what the bone takes (none: the whole model), the cut-outs take from that; the order doesn\'t matter. Shapes are in the model\'s own space and rest pose: a box is A (its centre) out to B (half its size) along the model\'s axes. Falloff fades the weight over that many yards past the edge. A new shape starts at the bone\'s pivot; the bone\'s dot is its pivot.' }));
  }
  return el('section', { className: 'box' }, ...parts);
}

// The bodies as a tree of who hangs from whom: roots hang from a bone (or nothing), each body under the body it hangs from.
function bodyTree(bodies) {
  const key = selKey();
  const parentOf = (b) => { const j = jointsOf(key).find((x) => x.BodyB === b.id); return j && j.BodyA && bodies.some((x) => x.id === j.BodyA) ? j.BodyA : 0; };
  const out = [];
  const seen = new Set();
  const walk = (parent, depth) => {
    for (const b of bodies) {
      if (seen.has(b.id) || parentOf(b) !== parent) continue;
      seen.add(b.id);
      out.push([b, depth]);
      walk(b.id, depth + 1);
    }
  };
  walk(0, 0);
  for (const b of bodies) if (!seen.has(b.id)) out.push([b, 0]);   // a loop of joints
  return out;
}

builders.right = () => {
  const key = selKey();
  if (!key) return [];
  const bodies = bodiesOf(key);
  const parts = [];
  const list = el('div', { className: 'list' });
  for (const [b, depth] of bodyTree(bodies)) {
    const j = jointOf(b.id);
    const from = depth === 0 ? el('span', { className: 'muted', textContent: '← ' + hangsFromText(j) }) : el('span');
    const btn = el('button', { className: b.id === selBody ? 'current' : '', style: 'grid-template-columns: 1fr 1fr 64px 70px' },
      el('span', { textContent: ' '.repeat(depth * 3) + (depth ? '└ ' : '') + (b.Name || 'body ' + b.id) }), from,
      el('span', { className: 'muted', textContent: boneOfBody(b) >= 0 ? 'bone ' + boneOfBody(b) : 'not placed' }),
      el('span', { className: 'muted', textContent: b.Type === 1 ? (j ? JOINT_NAMES[j.Type] : 'loose') : 'follows' }));
    btn.onclick = () => { selBody = b.id; if (boneOfBody(b) >= 0) select(selModel, boneOfBody(b)); renderAll(); };
    list.append(btn);
  }
  const massToggle = el('label', {}, el('input', { type: 'checkbox', checked: showMass, onchange: (e) => { showMass = e.target.checked; render('right'); } }), ' mass instead of density');
  const limitsToggle = el('label', {}, el('input', { type: 'checkbox', checked: showLimits, onchange: (e) => { showLimits = e.target.checked; sxc.post('/api/command', { name: 'physics.show', arg: 'limits=' + (showLimits ? 1 : 0) }).catch(fail); } }), ' draw the limits in the world');
  parts.push(el('section', { className: 'box' }, el('h2', { textContent: 'Bodies (who hangs from whom)' }),
    bodies.length ? list : el('p', { className: 'hint', textContent: 'None yet: pick a bone and add one.' }),
    el('div', { className: 'row' }, massToggle, limitsToggle),
    el('p', { className: 'hint', textContent: 'In the world: each joint\'s anchor is a yellow dot (the point it turns around), a grey line to what it hangs from, an orange one to the hanging body; red when the two ends of a joint have come apart.' })));

  const body = bodies.find((b) => b.id === selBody);
  if (body) {
    const refit = el('button', { className: 'ghost', textContent: 'Fit to the bone again', title: 'A capsule along the vertices skinned to the bone' });
    refit.onclick = async () => {
      const r = await sxc.post('/api/command', { name: 'physics.refit', arg: selModel + ':' + body.id }).catch(fail);
      if (r && r.error) fail(new Error(r.error));
    };
    const del = el('button', { className: 'ghost', textContent: 'Delete body', title: 'And the joints that name it' });
    del.onclick = async () => {
      for (const j of jointsOf(key).filter((j) => j.BodyA === body.id || j.BodyB === body.id)) await removeRow('PhysicsJoints', j.id);
      await removeRow('PhysicsBodies', body.id);
      selBody = 0;
    };
    // Density, or mass (density x the shape's volume) - the same field underneath.
    const bodyOpts = {
      custom: (n) => {
        if (n !== 'Density' || !showMass) return null;
        const i = el('input', { type: 'number', step: 'any', value: Math.round(massOf(body) * 100) / 100, title: 'Mass: written as density = mass / the shape\'s volume' });
        i.oninput = () => { if (i.value !== '' && isFinite(i.value) && i.value > 0) setThrottled('PhysicsBodies', body.id, 'Density', i.value / volumeOf(body)); };
        return i;
      },
      unused: (n) => n === 'Bone' && body.ModelBone ? 'On an added bone (ModelBone): this number is only a note - the bone is found by its row' : '',
      extra: (n) => n === 'Density' ? liveText('right', el('span', { className: 'muted' }), () => showMass ? 'density ' + fmt(body.Density) : '= mass ' + fmt(massOf(body))) : null
    };
    parts.push(el('section', { className: 'box' }, el('h2', { textContent: 'Body: ' + bodyName(body.id) }),
      form('PhysicsBodies', body, ['ID', 'Model'], 'right', bodyOpts), el('div', { className: 'row' }, refit, del)));

    for (const j of jointsOf(key).filter((j) => j.BodyB === body.id)) {
      const delJ = el('button', { className: 'ghost', textContent: 'Delete joint' });
      delJ.onclick = () => removeRow('PhysicsJoints', j.id);
      const uses = JOINT_USES[j.Type] || [];
      const jointOpts = {
        unused: (n) => JOINT_ALWAYS.includes(n) || uses.includes(n) ? '' : 'Not used by a ' + (JOINT_NAMES[j.Type] || 'joint of this type'),
        // What it hangs from: a body of this model, a bone that only follows its animation, or the bone's parent.
        custom: (n) => {
          if (n !== 'BodyA') return null;
          const s = el('select', { title: 'What this body hangs from' });
          s.append(el('option', { value: 'p', textContent: 'its bone\'s parent (follows it)' }));
          for (const b of bodies) if (b.id !== body.id) s.append(el('option', { value: 'b' + b.id, textContent: 'body: ' + bodyName(b.id) }));
          // The file's bones by number; added bones by their row (their number changes between loads).
          for (const bone of (model && !model.error ? model.bones : [])) if (!bone.added) s.append(el('option', { value: 'n' + bone.index, textContent: 'bone ' + bone.index + ' (follows it)' }));
          for (const nb of newBonesOf(key)) s.append(el('option', { value: 'h' + nb.id, textContent: newBoneName(nb.id) + ' (added; follows it)' }));
          s.value = j.BodyA ? 'b' + j.BodyA : j.HangNew ? 'h' + j.HangNew : j.HangBone ? 'n' + (j.HangBone - 1) : 'p';
          s.onchange = async () => {
            const v = s.value;
            await set('PhysicsJoints', j.id, 'BodyA', v[0] === 'b' ? v.slice(1) : 0);
            await set('PhysicsJoints', j.id, 'HangBone', v[0] === 'n' ? Number(v.slice(1)) + 1 : 0);
            await set('PhysicsJoints', j.id, 'HangNew', v[0] === 'h' ? v.slice(1) : 0);
          };
          return s;
        },
        // The anchor at a bone's pivot, without subtracting pivots by hand.
        extra: (n) => {
          if (n !== 'Anchor' || !model || model.error) return null;
          const own = pivotOf(boneOfBody(body));
          if (!own) return null;
          // Points in model space: each bone's pivot, and the top and bottom of each body's shape.
          const points = new Map();
          const s = el('select', { title: 'Put the anchor (the point it turns around) at a bone\'s pivot, or at the top or bottom of a body' });
          s.append(el('option', { value: '', textContent: 'hinge at…' }));
          const bonesGroup = el('optgroup', { label: 'a bone\'s pivot' });
          for (const bone of model.bones) {
            points.set('p' + bone.index, bone.pivot);
            bonesGroup.append(el('option', { value: 'p' + bone.index, textContent: 'bone ' + bone.index + ' (' + bone.pivot.map(fmt).join(' ') + ')' }));
          }
          const endsGroup = el('optgroup', { label: 'the top or bottom of a body' });
          for (const b of bodies) {
            const ends = bodyEnds(b);
            if (!ends) continue;
            points.set('t' + b.id, ends.top);
            points.set('b' + b.id, ends.bottom);
            endsGroup.append(el('option', { value: 't' + b.id, textContent: 'top of ' + bodyName(b.id) + ' (' + ends.top.map(fmt).join(' ') + ')' }),
              el('option', { value: 'b' + b.id, textContent: 'bottom of ' + bodyName(b.id) + ' (' + ends.bottom.map(fmt).join(' ') + ')' }));
          }
          s.append(endsGroup, bonesGroup);
          s.onchange = async () => {
            const p = points.get(s.value);
            if (!p) return;
            for (let k = 0; k < 3; k++) await set('PhysicsJoints', j.id, 'Anchor', p[k] - own[k], k);
            render('right');
          };
          return s;
        }
      };
      // Pieces of very different weight make a chain stretch and shake.
      const hangsFrom = j.BodyA ? bodies.find((b) => b.id === j.BodyA) : null;
      let warning = null;
      if (hangsFrom && hangsFrom.Type === 1) {
        const ratio = Math.max(massOf(body), massOf(hangsFrom)) / Math.max(1e-6, Math.min(massOf(body), massOf(hangsFrom)));
        if (ratio > 5) warning = el('p', { className: 'hint gone', textContent: 'The two pieces weigh ' + fmt(massOf(hangsFrom)) + ' and ' + fmt(massOf(body)) + ' (1:' + Math.round(ratio) + '): above about 1:5 a chain stretches and shakes. Bring their masses closer.' });
      }
      parts.push(el('section', { className: 'box' }, el('h2', { textContent: 'Joint: ' + bodyName(body.id) + ' hangs from ' + hangsFromText(j) }),
        form('PhysicsJoints', j, ['ID', 'Model', 'BodyB', 'HangBone', 'HangNew'], 'right', jointOpts), warning, el('div', { className: 'row' }, delJ),
        el('p', { className: 'hint', textContent: TYPE_HELP[j.Type] || '' })));
    }
    if (!jointsOf(key).some((j) => j.BodyB === body.id) && body.Type === 1) {
      parts.push(el('p', { className: 'hint gone', textContent: 'This simulated body hangs off nothing: it falls but is never written to its bone. Add it again, or add a joint in the tables.' }));
    }
  }
  return parts;
};

// --- live ------------------------------------------------------------------------------------------------------------------

let modelIds = '';
async function pollModels() {
  try {
    const r = await sxc.get('/api/readout', { name: 'physics.models', arg: 30 });
    inWorld = r.inWorld;
    models = r.models;
    const ids = (inWorld ? '1' : '0') + models.map((m) => m.id + m.physics).join(',');
    if (ids !== modelIds) { modelIds = ids; render('left'); } else updateLive('left');
  } catch (e) { /* the link shows it */ }
}

let modelShape = '';
async function pollModel(force) {
  if (!selModel) return;
  try { model = await sxc.get('/api/readout', { name: 'physics.model', arg: selModel }); } catch (e) { model = { error: e.message }; }
  const added = model.added ? [model.added.total, model.added.used, model.added.waiting].join('/') + model.bones.map((b) => b.row).join(',') : '';
  const shape = selModel + ':' + (model.error ? 'gone' : model.bones.length + model.physics + added);
  if (force || shape !== modelShape) {
    const newModel = !modelShape.startsWith(selModel + ':');
    modelShape = shape;
    if (newModel || force) {
      islands = null;
      sxc.get('/api/readout', { name: 'physics.islands', arg: selModel }).then((r) => { islands = r.islands || []; render('middle'); }).catch(() => { islands = []; });
    }
    renderAll();
  }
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
  navigator.sendBeacon('/api/command?token=' + encodeURIComponent(sxc.token) + '&name=physics.select&arg=');
});

(async () => {
  try { for (const n of TABLES) await loadTable(n); } catch (e) { message = e.message; }
  sxc.connect();
  sendShapes();
  show('hover=');
  renderAll();
  pollModels();
  pollPlayer();
  setInterval(pollModels, 1000);
  setInterval(() => pollModel(false), 1000);
  setInterval(pollPlayer, 2000);
})();
