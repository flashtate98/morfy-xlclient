// A stand-in for the client (kb: web-ui): tables in memory, the same API and change events, readouts and commands from
// functions. Pages open on it without the game (the gallery, layout work, tests): add ?fake to a page's address where
// the page supports it.
//
//   fakeClient({ tables: { Name: { fields: [...], rows: [[...], ...] } }, readouts: { name: (arg) => reply },
//                commands: { name: (arg) => reply } })

export function fakeClient(setup) {
  const s = setup || {};
  const tables = {};
  for (const [name, t] of Object.entries(s.tables || {})) {
    tables[name] = { name, fields: t.fields.map(fill), rows: t.rows.map((r) => clone(r)), generation: 1, changes: false, undo: [], redo: [], description: t.description || '' };
  }
  let on = null;

  function fill(f) {
    return { count: 1, vector: false, readOnly: false, hidden: false, label: '', tooltip: '', group: '', min: 0, max: 0, default: 0, values: [], bits: [], ...f };
  }
  function clone(v) { return JSON.parse(JSON.stringify(v)); }
  function json(t) { return { name: t.name, generation: t.generation, changes: t.changes, undo: t.undo.length > 0, redo: t.redo.length > 0, description: t.description, fields: t.fields, rows: clone(t.rows) }; }

  // An edit: the old rows kept for undo, the generation bumped, an event sent (after the reply, as the client does).
  function edit(t, fn) {
    t.undo.push(clone(t.rows));
    t.redo = [];
    fn();
    t.generation++;
    t.changes = true;
    emit(t);
  }
  function emit(t) {
    if (!on) return;
    const events = { [t.name]: { generation: t.generation, changes: t.changes, undo: t.undo.length > 0, redo: t.redo.length > 0 } };
    setTimeout(() => on.tables(events), 0);
  }
  function need(params) {
    const t = tables[params.name];
    if (!t) throw new Error('no table ' + params.name);
    return t;
  }
  function value(f, v) { return ['string', 'text', 'path'].includes(f.type) ? String(v) : Number(v); }

  const posts = {
    '/api/table/set': (p) => {
      const t = need(p);
      const i = t.fields.findIndex((f) => f.name === p.field);
      const r = t.rows.find((x) => x[0] === Number(p.id));
      if (i < 0 || !r) throw new Error(i < 0 ? 'no field ' + p.field : 'no row ' + p.id);
      edit(t, () => { if (Array.isArray(r[i])) r[i][Number(p.element || 0)] = value(t.fields[i], p.value); else r[i] = value(t.fields[i], p.value); });
      return { ok: true, generation: t.generation };
    },
    '/api/table/add': (p) => {
      const t = need(p);
      const id = t.rows.reduce((m, r) => Math.max(m, r[0]), 0) + 1;
      const r = t.fields.map((f, i) => {
        if (i === 0) return id;
        const one = ['string', 'text', 'path'].includes(f.type) ? '' : f.default || 0;
        return f.count > 1 ? Array(f.count).fill(one) : one;
      });
      edit(t, () => t.rows.push(r));
      return { ok: true, generation: t.generation, id };
    },
    '/api/table/remove': (p) => {
      const t = need(p);
      edit(t, () => { t.rows = t.rows.filter((r) => r[0] !== Number(p.id)); });
      return { ok: true, generation: t.generation };
    },
    '/api/table/undo': (p) => {
      const t = need(p);
      if (t.undo.length) { t.redo.push(clone(t.rows)); t.rows = t.undo.pop(); t.generation++; emit(t); }
      return { ok: true, generation: t.generation };
    },
    '/api/table/redo': (p) => {
      const t = need(p);
      if (t.redo.length) { t.undo.push(clone(t.rows)); t.rows = t.redo.pop(); t.generation++; emit(t); }
      return { ok: true, generation: t.generation };
    },
    '/api/table/save': (p) => { const t = need(p); t.changes = false; emit(t); return { ok: true, generation: t.generation }; },
    '/api/command': (p) => {
      const f = (s.commands || {})[p.name];
      if (!f) throw new Error('no command ' + p.name);
      return f(p.arg || '');
    }
  };

  const gets = {
    '/api/table': (p) => json(need(p)),
    '/api/readout': (p) => {
      const f = (s.readouts || {})[p.name];
      if (!f) throw new Error('no readout ' + p.name);
      return f(p.arg || '');
    }
  };

  async function call(map, path, params) {
    await new Promise((resolve) => setTimeout(resolve, 0));   // replies come later, as over the network
    const f = map[path];
    if (!f) throw new Error('fake client: no ' + path);
    const reply = f(params || {});
    if (reply && reply.error) throw new Error(reply.error);
    return clone(reply);
  }

  return {
    token: 'fake',
    fake: true,
    tables,
    get: (path, params) => call(gets, path, params),
    post: (path, params) => call(posts, path, params),
    connect(handlers) { on = handlers; setTimeout(() => handlers.link(true), 0); },
    beacon() {}
  };
}
