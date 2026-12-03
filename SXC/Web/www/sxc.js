// The pages' link to the client (kb: web-tools): the token, the API, the live events. Shared by every page.
'use strict';

const sxc = (() => {
  // The token comes in the page's address (the overlay's "Open in the browser"); kept for the other pages and reloads.
  const fromUrl = new URLSearchParams(location.search).get('token');
  if (fromUrl) localStorage.setItem('sxcToken', fromUrl);
  const token = fromUrl || localStorage.getItem('sxcToken') || '';

  async function call(method, path, params) {
    const body = new URLSearchParams(params || {});
    const url = method === 'GET' ? path + '?' + body.toString() : path;
    const response = await fetch(url, {
      method,
      headers: { 'X-SXC-Token': token, ...(method === 'POST' ? { 'Content-Type': 'application/x-www-form-urlencoded' } : {}) },
      body: method === 'POST' ? body : undefined
    });
    const json = await response.json().catch(() => ({ error: 'not JSON (' + response.status + ')' }));
    if (!response.ok) throw new Error(json.error || response.statusText);
    return json;
  }

  const listeners = { tables: [], link: [] };

  // The server-sent events; the browser reconnects by itself when the client restarts.
  function connect() {
    const source = new EventSource('/api/events?token=' + encodeURIComponent(token));
    source.addEventListener('open', () => listeners.link.forEach((f) => f(true)));
    source.addEventListener('error', () => listeners.link.forEach((f) => f(false)));
    source.addEventListener('tables', (e) => {
      const tables = JSON.parse(e.data);
      listeners.tables.forEach((f) => f(tables));
    });
  }

  // At most one call per `ms` with the latest arguments, and always the last one (a dragged slider).
  function throttle(fn, ms) {
    let timer = null, pending = null, last = 0;
    return (...args) => {
      pending = args;
      const wait = Math.max(0, last + ms - Date.now());
      if (timer) return;
      timer = setTimeout(() => { timer = null; last = Date.now(); const a = pending; pending = null; fn(...a); }, wait);
    };
  }

  return {
    token,
    get: (path, params) => call('GET', path, params),
    post: (path, params) => call('POST', path, params),
    onTables: (f) => listeners.tables.push(f),
    onLink: (f) => listeners.link.push(f),
    connect,
    throttle
  };
})();
