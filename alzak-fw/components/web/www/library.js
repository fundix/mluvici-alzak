'use strict';
/*
 * Mluvící Alzák: the list of uploaded sounds, shown only for the admin token. A sound gets a new ID,
 * title or category without a new upload (PATCH /api/v1/sounds/{id}), or is deleted after a
 * confirmation. Untrusted text is rendered with textContent only.
 */
(() => {
  const A = window.alzak;
  if (!A) return;
  const $ = A.$;
  const ID_RE = /^[a-z0-9_-]{1,48}$/, CAT_RE = /^[a-z0-9_-]{1,32}$/, TITLE_MAX_BYTES = 64;
  const libMsg = $('#lib-msg');
  let editing = null; /* id of the sound whose form is open */
  let draft = null;   /* what was typed there, kept when the list is drawn again */

  async function remove(s, button) {
    if (!window.confirm(`Opravdu smazat hlášku „${s.title}“ (${s.id})? Smazání nejde vrátit.`)) return;
    button.disabled = true;
    try {
      await A.api('DELETE', '/sounds/' + s.id);
      A.show(libMsg, `Smazáno: ${s.title}`, 'ok');
      A.loadSounds();
    } catch (e) {
      button.disabled = false;
      A.handleError(e, libMsg);
      if (e.code === 'not_found') A.loadSounds();
    }
  }

  function close() {
    editing = null;
    draft = null;
    renderLibrary(A.lib);
  }

  function field(form, name, label, max, list) {
    const input = document.createElement('input');
    input.id = `ed-${name}`;
    input.type = 'text';
    input.maxLength = max;
    input.autocomplete = 'off';
    input.value = draft[name];
    if (name !== 'title') {
      input.autocapitalize = 'off';
      input.spellcheck = false;
    }
    if (list) input.setAttribute('list', list);
    input.addEventListener('input', () => {
      draft[name] = input.value;
      input.removeAttribute('aria-invalid');
    });
    const l = A.el('label', null, label);
    l.htmlFor = input.id;
    form.append(l, input);
    return input;
  }

  /* [field, text] of the first problem, or null */
  function problem(v) {
    if (!ID_RE.test(v.id)) return ['id', 'ID: jen malá písmena bez diakritiky, číslice, _ a -, nejvýš 48 znaků.'];
    const n = new TextEncoder().encode(v.title).length;
    if (!n || n > TITLE_MAX_BYTES) {
      return ['title', `Popisek musí mít 1 až ${TITLE_MAX_BYTES} bajtů (znak s diakritikou má 2), teď má ${n}.`];
    }
    if (!CAT_RE.test(v.category)) {
      return ['category', 'Kategorie: jen malá písmena bez diakritiky, číslice, _ a -, nejvýš 32 znaků.'];
    }
    if (v.id !== editing && A.lib.sounds.some((x) => x.id === v.id)) return ['id', `ID ${v.id} už má jiná hláška.`];
    return null;
  }

  async function save(s, inputs, err, button) {
    const v = { id: inputs.id.value.trim(), title: inputs.title.value.trim(), category: inputs.category.value.trim() };
    const bad = problem(v);
    if (bad) {
      err.textContent = bad[1];
      inputs[bad[0]].setAttribute('aria-invalid', 'true');
      inputs[bad[0]].focus();
      return;
    }
    const body = {}; /* only what changed */
    ['id', 'title', 'category'].forEach((k) => { if (v[k] !== s[k]) body[k] = v[k]; });
    if (!Object.keys(body).length) {
      close();
      A.show(libMsg, 'Nic se nezměnilo.');
      return;
    }
    button.disabled = true;
    try {
      const r = await A.api('PATCH', '/sounds/' + s.id, body);
      editing = null;
      draft = null;
      A.show(libMsg, `Uloženo: ${r.title} (${r.id}).`, 'ok');
      A.loadSounds();
    } catch (e) {
      button.disabled = false;
      if (e.code === 'id_taken') {
        err.textContent = `ID ${v.id} už má jiná hláška.`;
        inputs.id.focus();
        return;
      }
      A.handleError(e, libMsg);
      if (e.code === 'not_found') {
        editing = null;
        A.loadSounds();
      }
    }
  }

  function editForm(s, li) {
    if (!draft) draft = { id: s.id, title: s.title, category: s.category };
    const form = document.createElement('form');
    form.className = 'edit';
    form.noValidate = true;
    const inputs = { id: field(form, 'id', 'ID', 48) };
    form.append(A.el('p', 'hint', 'Nové ID platí hned pro API i tlačítko Bluetooth. Kdo volá API se starým ID, dostane 404.'));
    inputs.title = field(form, 'title', 'Popisek', 64);
    inputs.category = field(form, 'category', 'Kategorie', 32, 'cats');
    const err = A.el('p', 'field-err');
    err.setAttribute('aria-live', 'polite');
    const ok = A.el('button', 'primary', 'Uložit');
    ok.type = 'submit';
    const cancel = A.el('button', 'secondary', 'Zrušit');
    cancel.type = 'button';
    cancel.addEventListener('click', close);
    const buttons = A.el('div', 'buttons');
    buttons.append(ok, cancel);
    form.append(err, buttons);
    form.addEventListener('submit', (ev) => {
      ev.preventDefault();
      save(s, inputs, err, ok);
    });
    form.addEventListener('keydown', (ev) => { if (ev.key === 'Escape') close(); });
    li.append(form);
    return inputs.id;
  }

  function renderLibrary(lib) {
    const cats = $('#cats');
    cats.textContent = '';
    lib.categories.forEach((c) => {
      const o = document.createElement('option');
      o.value = c;
      cats.append(o);
    });
    const ul = $('#lib');
    ul.textContent = '';
    if (!lib.sounds.length) {
      ul.append(A.el('li', 'hint', 'Zatím tu žádná hláška není.'));
      return;
    }
    if (editing && !lib.sounds.some((s) => s.id === editing)) {
      editing = null;
      draft = null;
    }
    let focus = null;
    [...lib.sounds].sort((a, b) => a.title.localeCompare(b.title, 'cs')).forEach((s) => {
      const li = document.createElement('li');
      const t = A.el('div', 't', s.title);
      t.append(A.el('small', null, `${s.id} · ${s.category} · ${A.kb(s.size_bytes)}`));
      const ed = A.el('button', 'secondary', 'Upravit');
      ed.type = 'button';
      ed.setAttribute('aria-label', `Upravit hlášku ${s.title}`);
      ed.setAttribute('aria-expanded', String(editing === s.id));
      ed.addEventListener('click', () => {
        if (editing === s.id) {
          close();
          return;
        }
        editing = s.id;
        draft = null;
        renderLibrary(A.lib);
      });
      const del = A.el('button', 'danger', 'Smazat');
      del.type = 'button';
      del.setAttribute('aria-label', `Smazat hlášku ${s.title}`);
      del.addEventListener('click', () => remove(s, del));
      const actions = A.el('div', 'actions');
      actions.append(ed, del);
      li.append(t, actions);
      if (editing === s.id) focus = editForm(s, li);
      ul.append(li);
    });
    if (focus && !ul.contains(document.activeElement)) focus.focus();
  }

  A.onLibrary.push(renderLibrary);
})();
