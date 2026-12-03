// The tables page: every cdbc table the client registered, its rows edited live (kb: web-tools).
'use strict';

const listEl = document.getElementById('tables');
const tableEl = document.getElementById('table');
const filterEl = document.getElementById('tableFilter');
const linkEl = document.getElementById('link');
const playerEl = document.getElementById('player');

let tables = [];          // [{name, rows, generation, changes, undo, redo, description}]
let current = null;       // the open table: {name, generation, fields, rows}
let updaters = new Map(); // rowId -> [per field: update(value)]
let rowFilter = '';
let statusText = '';

// --- the list ----------------------------------------------------------------------------------------------------------

function renderList() {
  const filter = filterEl.value.toLowerCase();
  listEl.replaceChildren(...tables.filter((t) => t.name.toLowerCase().includes(filter)).map((t) => {
    const li = document.createElement('li');
    const b = document.createElement('button');
    b.className = current && current.name === t.name ? 'current' : '';
    b.title = t.description || '';
    b.innerHTML = '<span></span><span class="muted"></span>';
    b.firstChild.textContent = t.name + (t.changes ? ' •' : '');
    if (t.changes) b.firstChild.classList.add('changes');
    b.lastChild.textContent = t.rows;
    b.onclick = () => openTable(t.name);
    li.append(b);
    return li;
  }));
}

async function loadList() {
  tables = await sxc.get('/api/tables');
  renderList();
}

// --- editors -------------------------------------------------------------------------------------------------------------

const send = new Map();
function sender(id, field, element) {
  const key = id + '/' + field + '/' + element;
  if (!send.has(key)) {
    send.set(key, sxc.throttle((value) => {
      sxc.post('/api/table/set', { name: current.name, id, field, element, value }).catch((e) => setStatus(e.message, true));
    }, 33));
  }
  return send.get(key);
}

function focused(...els) { return els.includes(document.activeElement); }

function el(tag, props, ...children) {
  const e = document.createElement(tag);
  Object.assign(e, props || {});
  e.append(...children);
  return e;
}

function hex(v) { return '0x' + (v >>> 0).toString(16).toUpperCase(); }

// One editor for one value; returns [element, update(value)].
function editor(field, id, element, value) {
  const put = sender(id, field.name, element);
  const t = field.type;

  if (t === 'id' || field.readOnly) {
    const s = el('span', { textContent: value });
    return [s, (v) => { s.textContent = v; }];
  }
  if (t === 'string' || t === 'text' || t === 'path') {
    const i = el('input', { type: 'text', className: t === 'path' ? 'path' : 'text', value });
    i.oninput = () => put(i.value);
    return [i, (v) => { if (!focused(i)) i.value = v; }];
  }
  if (t === 'bool') {
    const c = el('input', { type: 'checkbox', checked: !!value });
    c.onchange = () => put(c.checked ? 1 : 0);
    return [c, (v) => { c.checked = !!v; }];
  }
  if (t === 'enum') {
    const s = el('select');
    const fill = (v) => {
      const options = field.values.map((o) => el('option', { value: o.value, textContent: o.name }));
      if (!field.values.some((o) => o.value === v)) options.push(el('option', { value: v, textContent: v + ' (unnamed)' }));
      s.replaceChildren(...options);
      s.value = v;
    };
    fill(value);
    s.onchange = () => put(s.value);
    return [s, (v) => { if (!focused(s)) fill(v); }];
  }
  if (t === 'flags') {
    const box = el('span', { className: 'flags' });
    const text = el('input', { type: 'text', className: 'num-s', value: hex(value) });
    const checks = field.bits.map((b) => {
      const c = el('input', { type: 'checkbox' });
      c.onchange = () => {
        let v = parseInt(text.value, 16) >>> 0;
        v = c.checked ? (v | b.value) >>> 0 : (v & ~b.value) >>> 0;
        text.value = hex(v);
        put(v);
      };
      box.append(el('label', { title: hex(b.value) }, c, b.name));
      return [c, b.value];
    });
    text.onchange = () => put(parseInt(text.value, 16) >>> 0);
    box.prepend(text);
    const update = (v) => {
      if (!focused(text)) text.value = hex(v);
      checks.forEach(([c, bit]) => { c.checked = ((v >>> 0) & bit) !== 0; });
    };
    update(value);
    return [box, update];
  }
  if (t === 'color' && field.colorFormat !== 'float3') {
    const c = el('input', { type: 'color' });
    let alpha = 0;
    const update = (v) => {
      alpha = field.colorFormat === 'argb' ? ((v >>> 24) & 0xFF) : 0;
      if (!focused(c)) c.value = '#' + ((v >>> 0) & 0xFFFFFF).toString(16).padStart(6, '0');
    };
    update(value);
    c.oninput = () => put((((alpha << 24) >>> 0) | parseInt(c.value.slice(1), 16)) >>> 0);
    return [c, update];
  }
  // Numbers: a slider beside it when the schema gives a range.
  const isFloat = t === 'float' || t === 'color';
  const n = el('input', { type: 'number', step: isFloat ? 'any' : '1', value, className: field.count > 1 ? 'num-s' : '' });
  if (field.min < field.max && field.count === 1) {
    const r = el('input', { type: 'range', min: field.min, max: field.max, step: isFloat ? (field.max - field.min) / 400 : 1, value });
    r.oninput = () => { n.value = r.value; put(r.value); };
    n.oninput = () => { r.value = n.value; put(n.value); };
    return [el('span', {}, r, ' ', n), (v) => { if (!focused(r)) r.value = v; if (!focused(n)) n.value = v; }];
  }
  n.oninput = () => put(n.value);
  return [n, (v) => { if (!focused(n)) n.value = v; }];
}

// --- the open table ------------------------------------------------------------------------------------------------------

function setStatus(text, bad) {
  statusText = text;
  const s = document.getElementById('status');
  if (s) { s.textContent = text; s.className = bad ? 'error' : 'saved'; }
}

function cellText(v) { return Array.isArray(v) ? v.join(' ') : String(v); }

function applyRowFilter() {
  const f = rowFilter.toLowerCase();
  for (const tr of tableEl.querySelectorAll('tbody tr')) {
    tr.hidden = f !== '' && !tr.dataset.text.includes(f);
  }
}

function build() {
  updaters = new Map();
  const t = current;
  const info = tables.find((x) => x.name === t.name) || t;
  const visible = t.fields.map((f, i) => [f, i]).filter(([f]) => !f.hidden);

  const action = (label, path, enabled, title) => {
    const b = el('button', { className: 'ghost', textContent: label, disabled: !enabled, title: title || '' });
    b.onclick = async () => {
      try {
        const r = await sxc.post(path, { name: t.name });
        setStatus(label === 'Save' ? 'saved' : label === 'Add row' ? 'row ' + r.id + ' added' : '', false);
      } catch (e) { setStatus(e.message, true); }
    };
    return b;
  };

  const filter = el('input', { type: 'search', placeholder: 'filter rows', value: rowFilter });
  filter.oninput = () => { rowFilter = filter.value; applyRowFilter(); };

  const head = el('tr', {}, ...visible.map(([f]) => el('th', { textContent: f.label || f.name, title: (f.tooltip || '') + (f.target ? '\n→ ' + f.target : '') })), el('th'));
  const body = el('tbody');

  for (const row of t.rows) {
    const id = row[0];
    const ups = [];
    const tr = el('tr');
    tr.dataset.text = row.map(cellText).join(' ').toLowerCase();
    for (const [f, i] of visible) {
      const td = el('td');
      if (f.type === 'color' && f.colorFormat === 'float3') {
        const toHex = (v) => '#' + v.map((x) => Math.round(Math.min(1, Math.max(0, x)) * 255).toString(16).padStart(2, '0')).join('');
        const c = el('input', { type: 'color', value: toHex(row[i]) });
        const puts = [0, 1, 2].map((e) => sender(id, f.name, e));
        c.oninput = () => [0, 1, 2].forEach((e) => puts[e](parseInt(c.value.slice(1 + 2 * e, 3 + 2 * e), 16) / 255));
        td.append(c);
        ups[i] = (v) => { if (!focused(c)) c.value = toHex(v); };
      } else if (f.count > 1) {
        const parts = row[i].map((v, e) => editor(f, id, e, v));
        parts.forEach(([e], k) => td.append(e, k < parts.length - 1 ? ' ' : ''));
        ups[i] = (v) => parts.forEach(([, u], e) => u(v[e]));
      } else {
        const [e, u] = editor(f, id, 0, row[i]);
        td.append(e);
        ups[i] = u;
      }
      tr.append(td);
    }
    const del = el('button', { className: 'ghost', textContent: '×', title: 'Delete the row' });
    del.onclick = () => sxc.post('/api/table/remove', { name: t.name, id }).catch((e) => setStatus(e.message, true));
    tr.append(el('td', {}, del));
    updaters.set(id, ups);
    body.append(tr);
  }

  tableEl.replaceChildren(
    el('div', { className: 'bar' },
      el('h2', { textContent: t.name, style: 'margin:0;font-size:15px' }),
      el('span', { className: 'muted', textContent: t.rows.length + ' rows · ' + t.path }),
      action('Save', '/api/table/save', info.changes, 'Write the cdbc (the first save of a session keeps a .bak)'),
      action('Undo', '/api/table/undo', info.undo),
      action('Redo', '/api/table/redo', info.redo),
      action('Reload', '/api/table/reload', true, 'Read the file again; unsaved edits are lost'),
      action('Add row', '/api/table/add', true),
      filter,
      el('span', { id: 'status', textContent: statusText })),
    el('p', { className: 'muted', textContent: t.description, style: 'margin:0' }),
    el('div', { className: 'grid-box' }, el('table', { className: 'rows' }, el('thead', {}, head), body)));
  applyRowFilter();
}

// New data for the open table: values updated in place (never the field being typed in), rebuilt when rows changed.
function refresh(data) {
  const sameShape = current && data.name === current.name && data.rows.length === current.rows.length &&
    data.rows.every((r, k) => r[0] === current.rows[k][0]) && data.fields.length === current.fields.length;
  current = data;
  if (!sameShape) { build(); return; }
  for (const row of data.rows) {
    const ups = updaters.get(row[0]);
    row.forEach((v, i) => { if (ups && ups[i]) ups[i](v); });
  }
  const info = tables.find((x) => x.name === data.name);
  const buttons = tableEl.querySelectorAll('.bar button');
  if (info && buttons.length >= 3) {
    buttons[0].disabled = !info.changes;
    buttons[1].disabled = !info.undo;
    buttons[2].disabled = !info.redo;
  }
}

async function openTable(name) {
  rowFilter = current && current.name === name ? rowFilter : '';
  statusText = '';
  current = null;
  const data = await sxc.get('/api/table', { name });
  current = data;
  build();
  renderList();
  history.replaceState(null, '', '#' + encodeURIComponent(name));
}

let fetching = false, again = false;
async function refetch() {
  if (!current) return;
  if (fetching) { again = true; return; }
  fetching = true;
  try { refresh(await sxc.get('/api/table', { name: current.name })); } catch (e) { setStatus(e.message, true); }
  fetching = false;
  if (again) { again = false; refetch(); }
}

// --- live --------------------------------------------------------------------------------------------------------------

sxc.onTables((state) => {
  let listChanged = false;
  for (const t of tables) {
    const s = state[t.name];
    if (s && (s.changes !== t.changes || s.undo !== t.undo || s.redo !== t.redo || s.generation !== t.generation)) {
      Object.assign(t, s);
      listChanged = true;
    }
  }
  if (Object.keys(state).length !== tables.length) { loadList(); return; }
  if (listChanged) renderList();
  if (current && state[current.name] && state[current.name].generation !== current.generation) refetch();
});

sxc.onLink((up) => {
  linkEl.textContent = up ? 'live' : 'no client (retrying)';
  linkEl.className = 'status ' + (up ? 'on' : 'off');
  if (up) loadList().catch(() => {});
});

async function pollPlayer() {
  try {
    const p = await sxc.get('/api/readout', { name: 'player' });
    playerEl.textContent = p.inWorld ? p.zone + (p.subzone ? ' · ' + p.subzone : '') + ' · ' + p.position.map((v) => v.toFixed(1)).join(' ') + ' (map ' + p.map + ')' : 'not in the world';
  } catch (e) { playerEl.textContent = ''; }
}

filterEl.oninput = renderList;
sxc.connect();
loadList().then(() => {
  const wanted = decodeURIComponent(location.hash.slice(1));
  if (wanted && tables.some((t) => t.name === wanted)) openTable(wanted);
}).catch((e) => { tableEl.textContent = e.message; });
setInterval(pollPlayer, 1000);
pollPlayer();
