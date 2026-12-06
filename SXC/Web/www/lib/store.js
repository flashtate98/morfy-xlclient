// The page's one store (kb: web-ui): everything a page knows lives here - the tables it uses, the readouts it polls,
// its own state (selection, toggles) - and nothing else holds data. Views are drawn from it on every change.
//
// Edits go to the client: set() updates the row here at once (typing feels instant) and sends it; the client's change
// event comes back, the table is read again and confirms or corrects it. Rows changed elsewhere (ImGui, another tab,
// undo) arrive the same way. The client's events say which tables changed, not which rows: a changed table is read
// again whole (the tables are small).

export function createStore(client, options) {
  const o = options || {};
  const state = {
    link: false,          // the client is there
    error: '',            // the last thing that went wrong (shown in the toolbar)
    tables: {},           // name -> { name, fields, rows: [row objects, .id], generation, changes, undo, redo }
    readouts: {},         // key -> the readout's last reply ({ error } when it failed)
    ui: { ...(o.ui || {}) }
  };
  const listeners = new Set();
  const names = [...(o.tables || [])];
  let lastTable = names[0] || '';
  let scheduled = false;

  // --- change notification (batched: one redraw per frame) -----------------------------------------------------------

  const later = typeof requestAnimationFrame === 'function' ? requestAnimationFrame : (f) => setTimeout(f, 0);
  function changed() {
    if (scheduled) return;
    scheduled = true;
    later(() => { scheduled = false; for (const f of [...listeners]) f(state); });
  }
  function subscribe(f) { listeners.add(f); return () => listeners.delete(f); }
  function fail(e) { state.error = e && e.message ? e.message : String(e); changed(); }

  // --- tables ---------------------------------------------------------------------------------------------------------

  const loading = new Map();   // name -> a promise; asked again while loading: once more after it

  function toTable(d) {
    const idField = (d.fields.find((f) => f.type === 'id') || d.fields[0]).name;
    const rows = d.rows.map((r) => { const row = {}; d.fields.forEach((f, i) => { row[f.name] = r[i]; }); row.id = row[idField]; return row; });
    return { name: d.name, fields: d.fields, rows, generation: d.generation, changes: d.changes, undo: d.undo, redo: d.redo, description: d.description };
  }

  function load(name) {
    if (loading.has(name)) { loading.get(name).again = true; return loading.get(name).promise; }
    const entry = { again: false };
    entry.promise = (async () => {
      try {
        do {
          entry.again = false;
          state.tables[name] = toTable(await client.get('/api/table', { name }));
          changed();
        } while (entry.again);
      } catch (e) { fail(e); } finally { loading.delete(name); }
    })();
    loading.set(name, entry);
    return entry.promise;
  }

  function table(name) { return state.tables[name] || null; }
  function rows(name) { const t = state.tables[name]; return t ? t.rows : []; }
  function row(name, id) { return rows(name).find((r) => r.id === id) || null; }
  function field(name, fieldName) { const t = state.tables[name]; return t ? t.fields.find((f) => f.name === fieldName) || null : null; }

  function setLocal(name, id, fieldName, value, element) {
    const r = row(name, id);
    const f = field(name, fieldName);
    if (!r || !f) return;
    const v = f.type === 'string' || f.type === 'text' || f.type === 'path' ? String(value) : Number(value);
    if (Array.isArray(r[fieldName])) r[fieldName][element || 0] = v; else r[fieldName] = v;
  }

  function send(name, id, fieldName, value, element) {
    return client.post('/api/table/set', { name, id, field: fieldName, element: element || 0, value }).catch((e) => { fail(e); load(name); });
  }

  // At most one send per 33 ms per field, always the last value (a dragged number, typing).
  const throttles = new Map();
  function throttled(key, fn) {
    let t = throttles.get(key);
    if (!t) {
      t = { timer: null, pending: null, last: 0 };
      throttles.set(key, t);
    }
    t.pending = fn;
    if (t.timer) return;
    t.timer = setTimeout(() => { t.timer = null; t.last = Date.now(); const f = t.pending; t.pending = null; f(); }, Math.max(0, t.last + 33 - Date.now()));
  }

  // One field (one element of a vector) of a row.
  function set(name, id, fieldName, value, element) {
    lastTable = name;
    setLocal(name, id, fieldName, value, element);
    changed();
    throttled(name + '/' + id + '/' + fieldName + '/' + (element || 0), () => send(name, id, fieldName, value, element));
  }

  // Several fields of a row at once, in order (an array value sets each element): resolves when all were sent.
  async function setMany(name, id, values) {
    lastTable = name;
    for (const [f, v] of Object.entries(values)) {
      if (Array.isArray(v)) v.forEach((x, e) => setLocal(name, id, f, x, e)); else setLocal(name, id, f, v, 0);
    }
    changed();
    for (const [f, v] of Object.entries(values)) {
      if (Array.isArray(v)) { for (let e = 0; e < v.length; e++) await send(name, id, f, v[e], e); } else await send(name, id, f, v, 0);
    }
  }

  // A new row with its values; its id.
  async function add(name, values) {
    lastTable = name;
    const r = await client.post('/api/table/add', { name });
    for (const [f, v] of Object.entries(values || {})) {
      if (Array.isArray(v)) { for (let e = 0; e < v.length; e++) await send(name, r.id, f, v[e], e); } else await send(name, r.id, f, v, 0);
    }
    await load(name);
    return r.id;
  }

  async function remove(name, id) {
    lastTable = name;
    const t = state.tables[name];
    if (t) { t.rows = t.rows.filter((r) => r.id !== id); changed(); }
    await client.post('/api/table/remove', { name, id }).catch(fail);
  }

  // Undo and redo act on the table edited last (the page's tables share one toolbar); save writes every changed one.
  const undo = () => client.post('/api/table/undo', { name: lastTable }).catch(fail);
  const redo = () => client.post('/api/table/redo', { name: lastTable }).catch(fail);
  async function save() {
    for (const n of names) {
      if (state.tables[n] && state.tables[n].changes) await client.post('/api/table/save', { name: n }).catch(fail);
    }
  }
  const changes = () => names.filter((n) => state.tables[n] && state.tables[n].changes);
  const canUndo = () => !!(state.tables[lastTable] && state.tables[lastTable].undo);
  const canRedo = () => !!(state.tables[lastTable] && state.tables[lastTable].redo);

  // --- readouts and commands ----------------------------------------------------------------------------------------------

  // Every `ms`, the readout `name` with arg() into readouts[key]; arg() returning null skips (and clears it).
  function poll(key, name, arg, ms) {
    let busy = false;
    const tick = async () => {
      const a = typeof arg === 'function' ? arg() : arg;
      if (a === null || a === undefined) { if (state.readouts[key]) { delete state.readouts[key]; changed(); } return; }
      if (busy) return;
      busy = true;
      try { state.readouts[key] = await client.get('/api/readout', { name, arg: a }); } catch (e) { state.readouts[key] = { error: e.message }; }
      busy = false;
      changed();
    };
    tick();
    const timer = setInterval(tick, ms);
    return { now: tick, stop: () => clearInterval(timer) };
  }

  const readout = (name, arg) => client.get('/api/readout', { name, arg: arg || '' });
  const command = (name, arg) => client.post('/api/command', { name, arg: arg || '' }).catch((e) => { fail(e); return { error: e.message }; });

  // --- the page's own state -------------------------------------------------------------------------------------------------

  function setUi(patch) { Object.assign(state.ui, patch); changed(); }

  // --- start ----------------------------------------------------------------------------------------------------------------

  async function start() {
    client.connect({
      link: (up) => { if (state.link !== up) { state.link = up; changed(); if (up) for (const n of names) load(n); } },
      tables: (events) => {
        for (const n of names) {
          const e = events[n];
          const t = state.tables[n];
          if (!e || !t) continue;
          if (e.generation !== t.generation) load(n);
          else if (e.changes !== t.changes || e.undo !== t.undo || e.redo !== t.redo) { Object.assign(t, { changes: e.changes, undo: e.undo, redo: e.redo }); changed(); }
        }
      }
    });
    await Promise.all(names.map(load));
  }

  return {
    state, subscribe, changed, fail, start,
    load, table, rows, row, field, set, setMany, add, remove, undo, redo, save, changes, canUndo, canRedo,
    poll, readout, command, setUi,
    client
  };
}
