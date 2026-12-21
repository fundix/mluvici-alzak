'use strict';
/*
 * Mluvící Alzák: login, status polling, playback, mute and volume. Talks only to /api/v1 on this
 * device. Titles, categories and IDs come from uploads: they are rendered with textContent only.
 * The token never leaves memory, sessionStorage or (when remembered) localStorage, and is never logged.
 */
(() => {
  const KEY = 'alzak_token';
  const POLL_MS = 1500, POLL_MAX_MS = 15000, TIMEOUT_MS = 6000;
  const VOL_SETTLE_MS = 400, VOL_IDLE_MS = 1500;

  const $ = (sel) => document.querySelector(sel);
  const A = window.alzak = {
    $, el, api, apiError, errorText, show, say, handleError, logout, loadSounds, setBusy,
    kb, free, titleOf, token: () => token,
    lib: { sounds: [], categories: [] }, status: null, onLibrary: [],
  };

  let token = null, session = 0, pollTimer = null, inFlight = false, failures = 0, busy = false;
  let knownCount = -1, loading = false, volEditing = false, volTimer = null, msgTimer = null;

  /* ---- helpers ---- */

  function el(tag, cls, text) {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined) n.textContent = text;
    return n;
  }
  function kb(bytes) {
    return bytes > 0 && bytes < 1024 ? `${bytes} B` : Math.round((bytes || 0) / 1024).toLocaleString('cs-CZ') + ' kB';
  }
  function plural(n, one, few, many) {
    return n === 1 ? one : n >= 2 && n <= 4 ? few : many;
  }
  function free() {
    const s = A.status && A.status.storage;
    return s && s.available ? s.total_bytes - s.used_bytes : null;
  }
  function titleOf(id) {
    const s = A.lib.sounds.find((x) => x.id === id);
    return s ? s.title : id || '?';
  }
  function show(node, text, kind) {
    node.textContent = text || '';
    node.className = 'msg' + (kind ? ' ' + kind : '');
  }
  function say(text, kind) {
    show($('#msg'), text, kind);
    clearTimeout(msgTimer);
    if (text) msgTimer = setTimeout(() => show($('#msg'), ''), kind === 'err' ? 12000 : 5000);
  }

  /* ---- token storage ---- */

  function storedToken() {
    try { return sessionStorage.getItem(KEY) || localStorage.getItem(KEY); } catch (e) { return null; }
  }
  function storeToken(t, remember) {
    try {
      sessionStorage.setItem(KEY, t);
      if (remember) localStorage.setItem(KEY, t); else localStorage.removeItem(KEY);
    } catch (e) { /* storage blocked: the token lives only in this page */ }
  }
  function forgetToken() {
    try { sessionStorage.removeItem(KEY); localStorage.removeItem(KEY); } catch (e) { /* nothing stored */ }
  }

  /* ---- API ---- */

  /* status 0: no answer (network error or timeout); code: the API's stable error code */
  function apiError(status, data) {
    const e = new Error('api');
    Object.assign(e, { status, code: status ? (data && data.error) || 'http' : 'offline', data: data || {} });
    return e;
  }

  async function api(method, path, body) {
    const ctl = new AbortController();
    const timer = setTimeout(() => ctl.abort(), TIMEOUT_MS);
    const opt = { method, headers: { Authorization: 'Bearer ' + token }, signal: ctl.signal, cache: 'no-store' };
    if (body !== undefined) {
      opt.headers['Content-Type'] = 'application/json';
      opt.body = JSON.stringify(body);
    }
    let res, data = null;
    try {
      res = await fetch('/api/v1' + path, opt);
      if (res.status !== 204) data = await res.json().catch(() => null);
    } catch (e) {
      throw apiError(0, null);
    } finally {
      clearTimeout(timer);
    }
    if (!res.ok) throw apiError(res.status, data);
    return data;
  }

  function errorText(e) {
    const d = e.data || {};
    const f = free();
    switch (e.code) {
      case 'offline': return 'Alzák neodpovídá. Je zapnutý a ve stejné síti?';
      case 'cooldown':
        return `Tahle hláška právě dohrála. Znovu půjde za ${Math.max(1, Math.ceil((d.retry_after_ms || 0) / 1000))} s.`;
      case 'muted': return 'Alzák je ztlumený. Nejdřív zrušte ztlumení.';
      case 'duplicate': return 'Tahle hláška už hraje nebo čeká ve frontě.';
      case 'queue_full': return 'Fronta je plná. Počkejte, až se uvolní, nebo stiskněte Stop.';
      case 'not_found': return 'Hláška nebyla nalezena. Seznam se obnoví.';
      case 'unauthorized': return 'Token nebyl přijat. Přihlaste se znovu.';
      case 'forbidden': return 'Na tuto akci je potřeba správcovský token.';
      case 'maintenance': return 'Probíhá aktualizace firmwaru. Zkuste to za chvíli.';
      case 'storage_unavailable': return 'Úložiště hlášek teď není dostupné.';
      case 'busy':
        return 'Hláška se právě používá (hraje nebo čeká ve frontě), nebo běží jiné nahrávání. Zkuste to za chvíli.';
      case 'unsupported_format':
        return 'Nepodporovaný formát. Alzák přijímá jen MP3 mono, 16 kHz, 32 kbit/s CBR (návod je níže).';
      case 'insufficient_storage':
        return `Na zařízení není dost místa${f === null ? '' : ` (volné ${kb(f)})`}. Smažte nepotřebnou hlášku nebo soubor zmenšete.`;
      case 'library_full': return 'Knihovna je plná. Nejdřív nějakou hlášku smažte.';
      case 'invalid_id': return 'Neplatné ID: jen malá písmena bez diakritiky, číslice, _ a -, nejvýš 48 znaků.';
      case 'invalid_category': return 'Neplatná kategorie: jen malá písmena bez diakritiky, číslice, _ a -, nejvýš 32 znaků.';
      case 'invalid_title': return 'Neplatný popisek: 1 až 64 bajtů textu bez řídicích znaků.';
      case 'invalid_volume': return 'Hlasitost musí být celé číslo od 0 do 100.';
      case 'empty_body': return 'Soubor je prázdný.';
      case 'body_incomplete': return 'Přenos se přerušil. Zkuste to znovu.';
      case 'storage_error': return 'Zápis do paměti zařízení selhal.';
      case 'not_implemented': return 'Tahle funkce zatím není hotová.';
      default: return `Chyba ${e.status || ''} (${e.code}).`;
    }
  }

  function handleError(e, node) {
    if (e.code === 'unauthorized') {
      logout('Token přestal platit. Přihlaste se znovu.');
    } else if (node) {
      show(node, errorText(e), 'err');
    } else {
      say(errorText(e), 'err');
    }
  }

  /* ---- login ---- */

  async function login(candidate, remember) {
    const mine = ++session;
    token = candidate;
    try {
      const st = await api('GET', '/status');
      if (mine !== session) return;
      storeToken(candidate, remember);
      enter(st);
    } catch (e) {
      if (mine !== session) return;
      token = null;
      show($('#login-msg'), e.code === 'unauthorized' ? 'Token nebyl přijat. Zkontrolujte ho a zkuste to znovu.'
        : errorText(e), 'err');
    }
  }

  function enter(st) {
    $('#token').value = '';
    show($('#login-msg'), '');
    $('#login').hidden = true;
    $('#app').hidden = false;
    $('#logout').hidden = false;
    if (st) {
      renderStatus(st);
      schedule(POLL_MS);
    } else {
      failures = 1;
      setOffline(true);
      schedule(POLL_MS * 2);
    }
  }

  function logout(message) {
    session++;
    token = null;
    forgetToken();
    clearTimeout(pollTimer);
    clearTimeout(volTimer);
    volEditing = false;
    knownCount = -1;
    A.status = null;
    A.lib = { sounds: [], categories: [] };
    renderSounds();
    A.onLibrary.forEach((fn) => fn(A.lib));
    $('#app').hidden = true;
    $('#admin').hidden = true;
    $('#logout').hidden = true;
    $('#login').hidden = false;
    $('#conn').textContent = '';
    show($('#login-msg'), message || '', message ? 'err' : '');
    $('#token').focus();
  }

  /* ---- status ---- */

  function setOffline(on) {
    $('#offline').hidden = !on;
    if (on) $('#conn').textContent = 'neodpovídá';
  }

  function schedule(ms) {
    clearTimeout(pollTimer);
    pollTimer = setTimeout(poll, ms);
  }

  function refreshSoon() {
    if (!inFlight) schedule(250);
  }

  function setBusy(on) {
    busy = on;
    if (!on) refreshSoon();
  }

  /* One status request at a time while the page is visible; slower after errors. */
  async function poll() {
    clearTimeout(pollTimer);
    if (inFlight || !token || document.hidden || busy) return;
    const mine = session;
    let next = POLL_MS;
    inFlight = true;
    try {
      const st = await api('GET', '/status');
      if (mine === session) {
        failures = 0;
        setOffline(false);
        renderStatus(st);
      }
    } catch (e) {
      if (mine === session && e.code === 'unauthorized') {
        logout('Token přestal platit. Přihlaste se znovu.');
      } else if (mine === session) {
        failures++;
        next = Math.min(POLL_MS * 2 ** failures, POLL_MAX_MS);
        if (failures >= 2) setOffline(true);
      }
    }
    inFlight = false;
    if (token && !document.hidden && !busy) schedule(next);
  }

  const BT = { unavailable: 'není v této verzi', disabled: 'vypnutá', disconnected: 'klávesnice nepřipojená',
    pairing: 'párování…', connected: 'klávesnice připojená' };
  const WIFI = { connecting: 'připojuji se…', retrying: 'spojení ztraceno, zkouším znovu…', unconfigured: 'nenastaveno' };

  function wifiText(w) {
    let t = WIFI[w.state] || '–';
    if (w.state === 'connected') {
      const q = w.rssi >= -55 ? 'výborný' : w.rssi >= -67 ? 'dobrý' : w.rssi >= -75 ? 'slabý' : 'velmi slabý';
      t = `${w.ssid || '?'}, signál ${w.rssi} dBm (${q})`;
    }
    if (w.ap_active) {
      t += ' · nastavovací síť zapnutá';
      if (w.service_remaining_s) t += ` (ještě ${Math.ceil(w.service_remaining_s / 60)} min)`;
    }
    return t;
  }

  function uptimeText(s) {
    const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
    return (d ? `${d} d ` : '') + (d || h ? `${h} h ` : '') + `${m} min`;
  }

  function renderStatus(st) {
    A.status = st;
    const admin = st.role === 'admin';
    $('#admin').hidden = !admin;
    $('#conn').textContent = admin ? 'správce' : 'přehrávání';
    const p = st.player || {};
    const playing = p.state === 'playing';
    let now = st.muted ? 'Ztlumeno: Alzák mlčí' : playing ? `Hraje: ${titleOf(p.id)}` : 'Ticho';
    if (p.queue) now += ` · ve frontě ${p.queue}`;
    $('#now').textContent = now;
    document.querySelectorAll('#groups .sound').forEach((b) => {
      b.classList.toggle('playing', playing && b.dataset.id === p.id);
    });
    const mute = $('#mute');
    mute.textContent = st.muted ? 'Zrušit ztlumení' : 'Ztlumit';
    mute.setAttribute('aria-pressed', String(!!st.muted));
    if (!volEditing) {
      $('#volume').value = st.volume;
      $('#vol-out').textContent = st.volume + ' %';
    }
    const s = st.storage || {};
    $('#i-version').textContent = st.version || '–';
    $('#i-storage').textContent = s.available
      ? `${kb(s.total_bytes - s.used_bytes)} z ${kb(s.total_bytes)} · ${s.sounds} ${plural(s.sounds, 'hláška', 'hlášky', 'hlášek')}`
      : 'úložiště nedostupné';
    $('#i-wifi').textContent = wifiText(st.wifi || {});
    $('#i-bt').textContent = BT[st.bluetooth] || st.bluetooth || '–';
    const h = st.heap || {};
    $('#i-heap').textContent = `volno ${kb(h.free)}, nejméně ${kb(h.min)}, největší blok ${kb(h.largest)}`;
    $('#i-uptime').textContent = uptimeText(st.uptime_s || 0);
    if (s.available && s.sounds !== knownCount) {
      loadSounds(); /* the library changed (here, in another browser or over the API) */
    } else if (!s.available && knownCount !== -2) {
      knownCount = -2;
      A.lib = { sounds: [], categories: [] };
      renderSounds('Úložiště hlášek teď není dostupné.');
      A.onLibrary.forEach((fn) => fn(A.lib));
    }
  }

  /* ---- sounds ---- */

  async function loadSounds() {
    if (loading || !token) return;
    loading = true;
    const mine = session;
    knownCount = A.status && A.status.storage ? A.status.storage.sounds : -1;
    try {
      const d = await api('GET', '/sounds');
      if (mine !== session) return;
      A.lib = { sounds: d.sounds || [], categories: d.categories || [] };
      renderSounds();
      A.onLibrary.forEach((fn) => fn(A.lib));
      if (A.status) renderStatus(A.status); /* titles for the current clip */
    } catch (e) {
      if (mine !== session) return;
      if (e.code === 'offline') knownCount = -1; /* try again with the next status */
      handleError(e);
    } finally {
      loading = false;
    }
  }

  function renderSounds(emptyText) {
    const box = $('#groups');
    box.textContent = '';
    const byCat = new Map(A.lib.categories.map((c) => [c, []]));
    A.lib.sounds.forEach((s) => {
      if (!byCat.has(s.category)) byCat.set(s.category, []);
      byCat.get(s.category).push(s);
    });
    byCat.forEach((list, cat) => {
      if (!list.length) return;
      list.sort((a, b) => a.title.localeCompare(b.title, 'cs'));
      const group = el('section', 'group');
      const head = el('div', 'head');
      const rnd = el('button', 'secondary', 'Náhodně');
      rnd.type = 'button';
      rnd.setAttribute('aria-label', `Náhodná hláška z kategorie ${cat}`);
      rnd.addEventListener('click', () => play({ category: cat }));
      head.append(el('h3', null, cat), rnd);
      const grid = el('div', 'grid');
      list.forEach((s) => {
        const b = el('button', 'sound', s.title);
        b.type = 'button';
        b.dataset.id = s.id;
        b.title = s.id;
        b.addEventListener('click', () => play({ id: s.id }));
        grid.append(b);
      });
      group.append(head, grid);
      box.append(group);
    });
    const empty = $('#empty');
    empty.hidden = A.lib.sounds.length > 0;
    empty.textContent = emptyText || 'Knihovna je prázdná.' +
      (A.status && A.status.role === 'admin' ? ' Nahrajte první hlášku v části Správa hlášek.' : '');
    $('#random-all').disabled = A.lib.sounds.length === 0;
  }

  async function play(req) {
    try {
      const r = await api('POST', '/play', req);
      say(`Zařazeno: ${titleOf(r.id)}`, 'ok');
      refreshSoon();
    } catch (e) {
      handleError(e);
      if (e.code === 'not_found') loadSounds();
    }
  }

  /* A random sound from the whole library: a category weighted by its size, so every sound is
   * equally likely; the device picks within the category and knows the cooldowns. */
  async function playRandomAll() {
    const sizes = new Map();
    A.lib.sounds.forEach((s) => sizes.set(s.category, (sizes.get(s.category) || 0) + 1));
    const better = (a, b) => !b || (a.code === 'cooldown' &&
      (b.code !== 'cooldown' || a.data.retry_after_ms < b.data.retry_after_ms));
    let best = null;
    while (sizes.size) {
      let total = 0;
      sizes.forEach((n) => { total += n; });
      let r = Math.random() * total, cat = null;
      for (const [c, n] of sizes) {
        cat = c;
        if ((r -= n) < 0) break;
      }
      try {
        const res = await api('POST', '/play', { category: cat });
        say(`Zařazeno: ${titleOf(res.id)}`, 'ok');
        refreshSoon();
        return;
      } catch (e) {
        if (!['cooldown', 'duplicate', 'not_found'].includes(e.code)) {
          handleError(e);
          return;
        }
        if (better(e, best)) best = e;
        sizes.delete(cat);
      }
    }
    if (best) handleError(best); else say('Knihovna je prázdná.', 'err');
  }

  /* ---- controls ---- */

  async function stop() {
    try {
      await api('POST', '/stop');
      say('Zastaveno, fronta je prázdná.', 'ok');
      refreshSoon();
    } catch (e) {
      handleError(e);
    }
  }

  async function settings(change) {
    const r = await api('PATCH', '/settings', change);
    if (A.status) {
      A.status.volume = r.volume;
      A.status.muted = r.muted;
    }
    return r;
  }

  async function toggleMute() {
    const want = !(A.status && A.status.muted);
    try {
      await settings({ muted: want });
      say(want ? 'Ztlumeno. Alzák mlčí a další hlášky odmítá.' : 'Ztlumení zrušeno.', 'ok');
      if (A.status) renderStatus(A.status);
    } catch (e) {
      handleError(e);
    }
    refreshSoon();
  }

  /* The volume is saved (one NVS write) only when a change is finished: shortly after release
   * ("change") or after the slider rested a while ("input"), never on every step of a drag. */
  function volumeEdited(delay) {
    volEditing = true;
    $('#vol-out').textContent = $('#volume').value + ' %';
    clearTimeout(volTimer);
    volTimer = setTimeout(sendVolume, delay);
  }
  async function sendVolume() {
    volTimer = null;
    const v = Number($('#volume').value);
    if (!A.status || A.status.volume !== v) {
      try {
        await settings({ volume: v });
      } catch (e) {
        handleError(e);
      }
    }
    if (!volTimer) {
      volEditing = false;
      refreshSoon();
    }
  }

  /* ---- start ---- */

  $('#login-form').addEventListener('submit', (ev) => {
    ev.preventDefault();
    const t = $('#token').value.trim();
    if (t) login(t, $('#remember').checked);
  });
  $('#logout').addEventListener('click', () => logout());
  $('#stop').addEventListener('click', stop);
  $('#mute').addEventListener('click', toggleMute);
  $('#random-all').addEventListener('click', playRandomAll);
  $('#volume').addEventListener('input', () => volumeEdited(VOL_IDLE_MS));
  $('#volume').addEventListener('change', () => volumeEdited(VOL_SETTLE_MS));
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) clearTimeout(pollTimer); else if (token) poll();
  });

  const saved = storedToken();
  if (!saved) {
    logout();
  } else {
    const mine = ++session;
    token = saved;
    api('GET', '/status').then((st) => { if (mine === session) enter(st); }, (e) => {
      if (mine !== session) return;
      if (e.code === 'unauthorized') logout('Uložený token už neplatí. Přihlaste se znovu.'); else enter(null);
    });
  }
})();
