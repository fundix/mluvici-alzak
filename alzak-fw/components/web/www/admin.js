'use strict';
/*
 * Mluvící Alzák: sound library management, shown only for the admin token (the device enforces
 * the role on every request). Upload with a local preview and progress, replace with confirmation,
 * the Bluetooth button and firmware updates; the list of sounds is library.js. Untrusted text is
 * rendered with textContent only.
 */
(() => {
  const A = window.alzak;
  if (!A) return;
  const $ = A.$;
  const ID_RE = /^[a-z0-9_-]{1,48}$/, CAT_RE = /^[a-z0-9_-]{1,32}$/;
  const TITLE_MAX_BYTES = 64, UPLOAD_TIMEOUT_MS = 120000;

  const form = $('#up-form'), file = $('#up-file'), info = $('#up-info'), preview = $('#up-preview');
  const idIn = $('#up-id'), titleIn = $('#up-title'), catIn = $('#up-cat');
  const prog = $('#up-progress'), submit = $('#up-submit'), msg = $('#up-msg');
  let idTouched = false, previewUrl = null, uploading = false;

  /* "Máš na to Tiket (final).mp3" -> "mas_na_to_tiket_final" */
  function idFromName(name) {
    return name.replace(/\.[^.]*$/, '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase()
      .replace(/[^a-z0-9_-]+/g, '_').replace(/^[_-]+/, '').slice(0, 48).replace(/[_-]+$/, '');
  }

  function fieldError(input, node, text) {
    input.setAttribute('aria-invalid', text ? 'true' : 'false');
    node.textContent = text;
    return !text;
  }
  function checkId() {
    const v = idIn.value;
    return fieldError(idIn, $('#up-id-err'), !v ? 'Zadejte ID.'
      : ID_RE.test(v) ? '' : 'Jen malá písmena bez diakritiky, číslice, _ a -, nejvýš 48 znaků.');
  }
  function checkTitle() {
    const n = new TextEncoder().encode(titleIn.value.trim()).length;
    return fieldError(titleIn, $('#up-title-err'),
      n > TITLE_MAX_BYTES ? `Popisek je moc dlouhý: ${n} bajtů, nejvýš ${TITLE_MAX_BYTES} (znak s diakritikou má 2).` : '');
  }
  function checkCat() {
    const v = catIn.value.trim();
    return fieldError(catIn, $('#up-cat-err'), !v || CAT_RE.test(v) ? ''
      : 'Jen malá písmena bez diakritiky, číslice, _ a -, nejvýš 32 znaků.');
  }

  /* ---- format check of the chosen file (a hint; the device decides) ---- */

  const RATES = { 3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000] };
  const KBPS_V1 = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320];
  const KBPS_V2 = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160];

  async function sniff(f) {
    let b = new Uint8Array(await f.slice(0, 4096).arrayBuffer());
    if (b[0] === 0x49 && b[1] === 0x44 && b[2] === 0x33) { /* ID3v2 tag: skip it */
      const off = 10 + ((b[6] & 0x7f) << 21 | (b[7] & 0x7f) << 14 | (b[8] & 0x7f) << 7 | (b[9] & 0x7f)) +
        (b[5] & 0x10 ? 10 : 0);
      b = new Uint8Array(await f.slice(off, off + 4096).arrayBuffer());
    }
    for (let i = 0; i + 3 < b.length; i++) {
      if (b[i] !== 0xff || (b[i + 1] & 0xe0) !== 0xe0) continue;
      const ver = (b[i + 1] >> 3) & 3, layer = (b[i + 1] >> 1) & 3, br = b[i + 2] >> 4, sr = (b[i + 2] >> 2) & 3;
      if (ver === 1 || layer !== 1 || br === 0 || br === 15 || sr === 3) continue; /* not an MPEG Layer III header */
      const rate = RATES[ver][sr], mono = (b[i + 3] >> 6) === 3;
      const kbps = (ver === 3 ? KBPS_V1 : KBPS_V2)[br];
      const desc = `MP3 ${(rate / 1000).toLocaleString('cs-CZ')} kHz, ${mono ? 'mono' : 'stereo'}, ${kbps} kbit/s`;
      return rate === 16000 && mono ? { ok: true, text: desc }
        : { ok: false, text: `${desc}. Alzák chce mono 16 kHz, takový soubor nejspíš odmítne.` };
    }
    return { ok: false, text: 'V souboru jsem nenašel zvuk MP3, Alzák ho nejspíš odmítne.' };
  }

  function clearPreview() {
    if (previewUrl) URL.revokeObjectURL(previewUrl);
    previewUrl = null;
    preview.hidden = true;
    preview.removeAttribute('src');
    preview.load();
  }

  async function fileChosen() {
    clearPreview();
    A.show(msg, '');
    info.textContent = '';
    const f = file.files[0];
    if (!f) return;
    if (!idTouched) {
      idIn.value = idFromName(f.name);
      checkId();
    }
    previewUrl = URL.createObjectURL(f);
    preview.src = previewUrl;
    preview.hidden = false;
    let text = `${f.name}, ${A.kb(f.size)}`;
    const room = A.free();
    if (room !== null && f.size > room) text += `. Pozor: větší než volné místo (${A.kb(room)}).`;
    info.textContent = text;
    try {
      const fmt = await sniff(f);
      if (file.files[0] !== f) return;
      info.textContent = `${text} · ${fmt.text}`;
      if (!fmt.ok) $('#fmt-help').open = true;
    } catch (e) { /* the file could not be read: the device will say what is wrong */ }
  }

  /* ---- upload ---- */

  function put(id, title, cat, f) {
    return new Promise((resolve) => {
      const q = new URLSearchParams();
      if (title) q.set('title', title);
      if (cat) q.set('category', cat);
      const qs = q.toString();
      const x = new XMLHttpRequest();
      x.open('PUT', `/api/v1/sounds/${id}${qs ? '?' + qs : ''}`);
      x.setRequestHeader('Authorization', 'Bearer ' + A.token());
      x.setRequestHeader('Content-Type', 'audio/mpeg');
      x.timeout = UPLOAD_TIMEOUT_MS;
      x.upload.addEventListener('progress', (e) => {
        if (e.lengthComputable) {
          prog.max = e.total;
          prog.value = e.loaded;
        }
      });
      x.addEventListener('load', () => {
        let data = null;
        try { data = JSON.parse(x.responseText); } catch (e) { data = null; }
        resolve(x.status >= 200 && x.status < 300 ? { status: x.status, data } : { error: A.apiError(x.status, data) });
      });
      const fail = () => resolve({ error: A.apiError(0, null) });
      x.addEventListener('error', fail);
      x.addEventListener('timeout', fail);
      x.addEventListener('abort', fail);
      x.send(f);
    });
  }

  async function upload(ev) {
    ev.preventDefault();
    if (uploading) return;
    const f = file.files[0];
    if (!f) {
      A.show(msg, 'Vyberte soubor MP3.', 'err');
      file.focus();
      return;
    }
    const okId = checkId(), okTitle = checkTitle(), okCat = checkCat();
    if (!okId || !okTitle || !okCat) {
      (!okId ? idIn : !okTitle ? titleIn : catIn).focus();
      return;
    }
    const id = idIn.value;
    const old = A.lib.sounds.find((s) => s.id === id);
    if (old && !window.confirm(`Hláška „${old.title}“ (${id}) už existuje. Nahradit ji novým souborem?` +
      ' Nevyplněný popisek a kategorie zůstanou původní.')) return;
    /* the device would reset an omitted title to the ID and the category to "default" */
    const title = titleIn.value.trim() || (old ? old.title : '');
    const cat = catIn.value.trim() || (old ? old.category : '');

    uploading = true;
    submit.disabled = true;
    prog.value = 0;
    prog.max = f.size || 1;
    prog.hidden = false;
    A.show(msg, `Nahrávám ${A.kb(f.size)}…`);
    A.setBusy(true); /* the device serves one request at a time: no status polling meanwhile */
    const r = await put(id, title, cat, f);
    A.setBusy(false);
    uploading = false;
    submit.disabled = false;
    prog.hidden = true;
    if (r.error) {
      A.handleError(r.error, msg);
      if (r.error.code === 'unsupported_format') $('#fmt-help').open = true;
      return;
    }
    const s = r.data || { id, title: title || id };
    A.show(msg, `${r.status === 201 ? 'Nahráno' : 'Nahrazeno'}: ${s.title} (${s.id}).`, 'ok');
    form.reset();
    idTouched = false;
    clearPreview();
    info.textContent = '';
    [idIn, titleIn, catIn].forEach((n) => n.removeAttribute('aria-invalid'));
    A.loadSounds();
  }

  /* ---- Bluetooth button: what each kind of press does (GET /button, PATCH /button/bindings) ---- */

  const btnForm = $('#btn-form'), btnInfo = $('#btn-info'), btnMsg = $('#btn-msg'), btnSubmit = $('#btn-submit');
  const BTN_EVENTS = ['press', 'double', 'triple', 'long'];
  let btn = null, btnDirty = false;

  /* select values: "none:", "random:" (whole library), "random:<category>", "play:<id>" */
  const btnValue = (b) => (b.action === 'play' ? `play:${b.id}` : b.action === 'random' ? `random:${b.category || ''}` : 'none:');

  function btnOption(sel, value, text) {
    const o = document.createElement('option');
    o.value = value;
    o.textContent = text;
    sel.append(o);
  }

  function fillButtonSelect(sel, b, lib) {
    sel.textContent = '';
    btnOption(sel, 'none:', 'Nic');
    btnOption(sel, 'random:', 'Náhodná hláška z celé knihovny');
    lib.categories.forEach((c) => btnOption(sel, `random:${c}`, `Náhodná hláška z kategorie ${c}`));
    [...lib.sounds].sort((a, z) => a.title.localeCompare(z.title, 'cs'))
      .forEach((s) => btnOption(sel, `play:${s.id}`, `${s.title} (${s.id})`));
    const v = btnValue(b);
    sel.value = v;
    if (sel.value !== v) { /* a deleted sound or category, or the list is not loaded yet */
      btnOption(sel, v, b.missing ? `Chybí: ${b.id || b.category}` : (b.title || b.id || b.category));
      sel.value = v;
    }
  }

  function renderButton() {
    if (!btn) return;
    if (!btn.available) {
      btnInfo.textContent = 'Tento firmware je sestavený bez Bluetooth.';
      btnForm.hidden = true;
      return;
    }
    let t;
    if (!btn.enabled) t = 'Ovládání Bluetooth je vypnuté (zapne ho příkaz btn on v konzoli). Akce stisků jde nastavit i tak.';
    else if (!btn.bound) t = 'Tlačítko zatím není naučené (příkaz btn learn v konzoli).';
    else {
      t = btn.listening ? 'Tlačítko je naučené a Alzák ho poslouchá.' : 'Tlačítko je naučené, ale Bluetooth neběží.';
      if (btn.last_seen_s !== null) {
        t += ` Naposledy slyšet před ${btn.last_seen_s} s, signál ${btn.rssi} dBm` +
          (btn.battery !== null ? `, baterie ${btn.battery} %.` : '.');
      }
      t += ` Stisků od startu: ${btn.presses}.`;
    }
    btnInfo.textContent = t;
    btnForm.hidden = false;
    if (!btnDirty) BTN_EVENTS.forEach((e) => fillButtonSelect($(`#btn-${e}`), btn.bindings[e], A.lib));
  }

  async function loadButton() {
    if (!A.status || A.status.role !== 'admin') return;
    try {
      btn = await A.api('GET', '/button');
      renderButton();
    } catch (e) {
      A.handleError(e, btnMsg);
    }
  }

  async function saveButton(ev) {
    ev.preventDefault();
    if (!btn) return;
    const body = {};
    BTN_EVENTS.forEach((e) => { /* only the changed presses: an untouched missing sound stays as it is */
      const v = $(`#btn-${e}`).value;
      if (v === btnValue(btn.bindings[e])) return;
      const i = v.indexOf(':'), action = v.slice(0, i), arg = v.slice(i + 1);
      body[e] = action === 'play' ? { action, id: arg } : action === 'random' && arg ? { action, category: arg } : { action };
    });
    if (!Object.keys(body).length) {
      A.show(btnMsg, 'Nic se nezměnilo.');
      return;
    }
    btnSubmit.disabled = true;
    try {
      btn = await A.api('PATCH', '/button/bindings', body);
      btnDirty = false;
      renderButton();
      A.show(btnMsg, 'Uloženo. Platí hned pro další stisk.', 'ok');
    } catch (e) {
      A.handleError(e, btnMsg);
      if (e.code === 'not_found') A.loadSounds();
    }
    btnSubmit.disabled = false;
  }

  btnForm.addEventListener('submit', saveButton);
  btnForm.addEventListener('change', () => {
    btnDirty = true;
    A.show(btnMsg, '');
  });

  /* ---- firmware update (POST /ota, admin only) ---- */

  const fwForm = $('#fw-form'), fwFile = $('#fw-file'), fwProg = $('#fw-progress');
  const fwSubmit = $('#fw-submit'), fwMsg = $('#fw-msg'), fwInfo = $('#fw-info');
  const FW_MIN = 288, FW_MAX = 1572864, FW_TIMEOUT_MS = 300000, FW_RESTART_WAIT_MS = 120000;
  let updating = false;
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  function renderFirmware() {
    const st = A.status, f = st && st.firmware;
    if (!f) return;
    let t = `Běží verze ${st.version} z oddílu ${f.partition || '?'}.`;
    if (f.rolled_back) t += ` Poslední aktualizace neprošla kontrolou po startu (oddíl ${f.rolled_back}).`;
    if (!f.updates) t += ' Tento firmware aktualizace po síti nepřijímá: je sestavený bez podpisového klíče (README).';
    fwInfo.textContent = t;
    fwSubmit.disabled = updating || !f.updates;
  }

  function fwErrorText(status, data) {
    switch ((data && data.error) || (status ? 'http' : 'offline')) {
      case 'offline': return 'Spojení se přerušilo. Při chybě běží dál dosavadní firmware.';
      case 'unsupported_format': return 'Soubor není firmware Alzáka pro tento čip.';
      case 'invalid_image':
        return 'Podpis nebo kontrolní součet nesedí. Nahrajte soubor podepsaný klíčem Alzáka (alzak-signed.bin).';
      case 'body_too_large': return 'Velikost souboru neodpovídá firmwaru.';
      case 'not_implemented': return 'Tento firmware aktualizace po síti nepřijímá (sestavení bez podpisového klíče).';
      case 'busy': return 'Už běží jiná aktualizace.';
      case 'body_incomplete': return 'Přenos se přerušil. Běží dosavadní firmware, zkuste to znovu.';
      case 'storage_error': return 'Zápis do paměti selhal. Běží dosavadní firmware.';
      default: return A.errorText(A.apiError(status, data));
    }
  }

  function postFirmware(f) {
    return new Promise((resolve) => {
      const x = new XMLHttpRequest();
      x.open('POST', '/api/v1/ota');
      x.setRequestHeader('Authorization', 'Bearer ' + A.token());
      x.setRequestHeader('Content-Type', 'application/octet-stream');
      x.timeout = FW_TIMEOUT_MS;
      x.upload.addEventListener('progress', (e) => {
        if (e.lengthComputable) {
          fwProg.max = e.total;
          fwProg.value = e.loaded;
        }
      });
      x.addEventListener('load', () => {
        let data = null;
        try { data = JSON.parse(x.responseText); } catch (e) { data = null; }
        resolve({ status: x.status, data });
      });
      const fail = () => resolve({ status: 0, data: null });
      x.addEventListener('error', fail);
      x.addEventListener('timeout', fail);
      x.addEventListener('abort', fail);
      x.send(f);
    });
  }

  /* After the restart: the new version runs, or the device went back to the old one. */
  async function waitForRestart(oldVersion, newVersion) {
    const until = Date.now() + FW_RESTART_WAIT_MS;
    await sleep(5000);
    while (Date.now() < until) {
      try {
        const st = await A.api('GET', '/status');
        if (st.version === newVersion && !(st.firmware && st.firmware.pending_verify)) {
          A.show(fwMsg, `Hotovo: běží verze ${st.version}.`, 'ok');
          return;
        }
        if (st.version === oldVersion && st.firmware && st.firmware.rolled_back) {
          A.show(fwMsg, `Nová verze neprošla kontrolou po startu. Alzák se vrátil k verzi ${st.version}.`, 'err');
          return;
        }
      } catch (e) { /* restarting */ }
      await sleep(3000);
    }
    A.show(fwMsg, 'Alzák se po restartu zatím neozval. Zkontrolujte ho; nouzově jde firmware nahrát přes USB.', 'err');
  }

  async function updateFirmware(ev) {
    ev.preventDefault();
    if (updating) return;
    const f = fwFile.files[0];
    if (!f) {
      A.show(fwMsg, 'Vyberte soubor s firmwarem.', 'err');
      return;
    }
    if (f.size < FW_MIN || f.size > FW_MAX) {
      A.show(fwMsg, fwErrorText(413, { error: 'body_too_large' }), 'err');
      return;
    }
    const oldVersion = A.status ? A.status.version : '';
    if (!window.confirm(`Nahrát firmware ${f.name} (${A.kb(f.size)}) a restartovat Alzáka?`)) return;
    updating = true;
    renderFirmware();
    fwProg.value = 0;
    fwProg.hidden = false;
    A.show(fwMsg, 'Nahrávám firmware… Nezavírejte stránku.');
    const r = await postFirmware(f);
    fwProg.hidden = true;
    if (r.status === 200 && r.data && r.data.version) {
      A.show(fwMsg, `Firmware ${r.data.version} je nahraný a ověřený. Alzák se restartuje…`, 'ok');
      await waitForRestart(oldVersion, r.data.version);
    } else {
      A.show(fwMsg, fwErrorText(r.status, r.data), 'err');
    }
    updating = false;
    fwFile.value = '';
    renderFirmware();
  }

  fwForm.addEventListener('submit', updateFirmware);
  setInterval(renderFirmware, 2000); /* A.status follows the page's regular status poll */

  file.addEventListener('change', fileChosen);
  idIn.addEventListener('input', () => {
    idTouched = idIn.value !== '';
    checkId();
  });
  titleIn.addEventListener('input', checkTitle);
  catIn.addEventListener('input', checkCat);
  form.addEventListener('submit', upload);
  A.onLibrary.push(() => { /* new sounds to choose from, or a bound one deleted */
    btnDirty = false;
    loadButton();
  });
})();
