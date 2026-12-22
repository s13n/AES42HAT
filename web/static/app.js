// AES42HAT web interface: presentation of the ALSA controls the server
// (aes42hat-web) delivers as raw values. The meaning of the controls, their
// units and the channel status decoding live here.
"use strict";

const LETTERS = ["A", "B", "C", "D"];
const POLL_MS = 1000;

let controls = new Map();       // numid -> element description incl. value
let byKey = new Map();          // "name#index" -> numid
let readOnly = false;
let pollTimer = null;

const $ = (sel, el = document) => el.querySelector(sel);
const $$ = (sel, el = document) => Array.from(el.querySelectorAll(sel));
const keyOf = (name, index = 0) => `${name}#${index}`;
const ctl = (name, index = 0) => controls.get(byKey.get(keyOf(name, index)));

// --- formatting of values, by the meaning of the control -------------------

const FMT = {
  enum: c => c.items ? c.items[c.value[0]] ?? "?" : String(c.value[0]),
  locked: c => c.value[0] ? lamp("ok", "locked") : lamp("bad", "unlocked"),
  lamp: c => c.value[0] ? lamp("ok", "yes") : lamp("off", "no"),
  signal: c => c.value[0] ? lamp("ok", "receiving") : lamp("off", "no signal"),
  ppm: c => {
    const v = c.value[0];
    if (v === -32768) return lamp("off", "—");
    return `${v >= 0 ? "+" : "−"}${Math.abs(v / 100).toFixed(2)} ppm`;
  },
  volt: (c, ch) => {
    const v = c.value[0] / 10, on = ctl("AES $ Phantom Power Switch".replace("$", LETTERS[ch]))?.value?.[0];
    const text = `${v.toFixed(1)} V`;
    if (!on) return v > 1 ? lamp("warn", `${text} (off)`) : lamp("off", text);
    return Math.abs(v - 10) <= 0.5 ? lamp("ok", text) : lamp("bad", `${text} (10 V ± 0.5 V)`);
  },
};

function lamp(state, text) {
  return `<span class="lamp ${state}"></span>${escapeHtml(text)}`;
}

function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"})[c]);
}

// --- building the page -----------------------------------------------------

function buildChannels() {
  const host = $("#channels");
  host.innerHTML = "";
  const tpl = $("#channel-tpl");
  LETTERS.forEach((L, ch) => {
    const node = tpl.content.cloneNode(true);
    $(".letter", node).textContent = L;
    for (const el of $$("[data-ctl]", node)) {
      el.dataset.ctl = el.dataset.ctl.replace("$", L);
      el.dataset.ch = ch;
    }
    for (const el of $$("[data-cs]", node)) el.dataset.ch = ch;
    host.appendChild(node);
  });
}

function buildTxForm() {
  const form = $("#txform");
  fillSelect(form.emphasis, AES3.options("emphasis"));
  fillSelect(form.chmode, AES3.options("chmode"));
  fillSelect(form.userbits, AES3.options("userbits"));
  fillSelect(form.align, AES3.options("align"));
  fillSelect(form.dars, AES3.options("dars"));
  form.pro.onchange = () => proFields(form);
  form.onsubmit = ev => { ev.preventDefault(); applyTx(); };
  form.prodefault.onclick = () => applyTx(AES3.proDefault());
}

function proFields(form) {
  const pro = form.pro.value === "1";
  for (const l of $$("label.pro", form)) l.classList.toggle("disabled", !pro);
  for (const e of $$("label.pro select, label.pro input", form)) e.disabled = readOnly || !pro;
}

function fillSelect(sel, entries) {
  sel.innerHTML = entries.map(([v, t]) => `<option value="${v}">${escapeHtml(t)}</option>`).join("");
}

// bind the elements with data-ctl to their controls
function bind() {
  for (const el of $$("[data-ctl]")) {
    const c = ctl(el.dataset.ctl);
    el.classList.toggle("missing", !c);
    if (!c) {
      if (el.tagName === "OUTPUT") el.innerHTML = lamp("off", "n/a");
      el.disabled = true;
      continue;
    }
    el.dataset.numid = c.numid;
    if (el.tagName === "SELECT") {
      el.innerHTML = c.items.map((t, i) => `<option value="${i}">${escapeHtml(t)}</option>`).join("");
      el.disabled = readOnly || !c.access.write;
      el.onchange = () => write(c.numid, [Number(el.value)]);
    } else if (el.tagName === "INPUT" && el.type === "checkbox") {
      el.disabled = readOnly || !c.access.write;
      el.onchange = () => write(c.numid, [el.checked]);
    }
  }
  const form = $("#txform");
  $$("input, select, button", form).forEach(e => { e.disabled = readOnly; });
  proFields(form);
}

function render(numid) {
  const c = controls.get(numid);
  if (!c) return;
  for (const el of $$(`[data-numid="${numid}"]`)) {
    if (c.value == null) continue;
    if (el.tagName === "SELECT") {
      if (document.activeElement !== el) el.value = c.value[0];
    } else if (el.tagName === "INPUT") {
      el.checked = !!c.value[0];
    } else {
      const f = FMT[el.dataset.fmt] || FMT.enum;
      el.innerHTML = f(c, Number(el.dataset.ch));
    }
  }
  // dependants
  if (/^AES . Phantom Power Switch$/.test(c.name)) render(ctl(c.name.replace("Power Switch", "Voltage"))?.numid);
  if (c.name === "IEC958 Capture Default") renderCs(c);
  if (c.name === "IEC958 Playback Default" || c.name === "Sample Rate") renderTx();
  if (/^AES . Signal$/.test(c.name)) {
    const cs = ctl("IEC958 Capture Default", LETTERS.indexOf(c.name[4]));
    if (cs) renderCs(cs);
  }
  if (c.name === "Sample Rate") for (const k of controls.values()) if (k.name === "IEC958 Capture Default") renderCs(k);
  renderRaw(c);
}

function sampleRateHz() {
  const c = ctl("Sample Rate");
  const t = c?.items?.[c.value?.[0]] ?? "";
  const m = t.match(/^([\d.]+) kHz$/);
  return m ? parseFloat(m[1]) * 1000 : 0;
}

function renderCs(c) {
  const dl = $(`[data-cs="${c.name}"][data-ch="${c.index}"]`);
  if (!dl) return;
  const b = AES3.fromHex(c.value);
  const d = AES3.decode(b);
  // without a signal the controller keeps the last block received
  const stale = c.name === "IEC958 Capture Default" && !ctl(`AES ${LETTERS[c.index]} Signal`)?.value?.[0];
  dl.classList.toggle("stale", stale && !d?.empty);
  dl.innerHTML = (stale && !d?.empty ? `<dt></dt><dd class="warn">no signal: last block received</dd>` : "")
    + AES3.rows(d, sampleRateHz()).map(([k, v, s]) =>
      `<dt>${escapeHtml(k)}</dt><dd class="${s}">${escapeHtml(v)}</dd>`).join("");
}

// transmitted channel status: one parameter set for the four channels,
// which share the transmit clock; channel A is the reference
const txControls = () => LETTERS.map((_, i) => ctl("IEC958 Playback Default", i)).filter(Boolean);

function renderTx() {
  const form = $("#txform"), cs = txControls();
  if (!cs.length || cs.some(c => c.value == null)) return;
  const blocks = cs.map(c => AES3.fromHex(c.value));
  const b = blocks[0], d = AES3.decode(b);
  // bytes 0..22; byte 23 is the CRCC, which follows them
  const differ = blocks.map((x, i) => x.slice(0, 23).some((v, k) => v !== b[k]) ? LETTERS[i] : null).filter(Boolean);
  const crcBad = blocks.some(x => (x[0] & 1) && AES3.crcc(x) !== x[23]);
  const notes = [];
  const differText = `${differ.length > 1 ? "channels" : "channel"} ${differ.join(", ")} ${differ.length > 1 ? "differ" : "differs"} from A`;
  if (differ.length) notes.push(lamp("warn", differText));
  if (d && !d.empty && !d.professional) notes.push(lamp("warn", "consumer format"));
  if (d?.empty) notes.push(lamp("warn", "all zero"));
  if (crcBad) notes.push(lamp("bad", "CRCC wrong"));
  $("#txnote").innerHTML = notes.join(" ");

  form.fs.value = d?.fs ?? "—";
  form.wl.value = d?.professional ? `${d.wordlength} (${d.aux})` : "—";
  form.crcc.innerHTML = !d?.professional ? "—" : crcBad ? lamp("bad", "wrong") : lamp("ok", `ok (A: 0x${b[23].toString(16).padStart(2, "0").toUpperCase()})`);
  form.same.innerHTML = differ.length ? lamp("warn", differText) : lamp("ok", "identical");
  if (form.contains(document.activeElement)) return;
  form.pro.value = b[0] & 1 ? "1" : "0";
  form.nonpcm.value = b[0] & 2 ? "1" : "0";
  form.emphasis.value = AES3.key(b[0], 2, 3);
  form.chmode.value = AES3.key(b[1], 0, 4);
  form.userbits.value = AES3.key(b[1], 4, 4);
  form.align.value = AES3.key(b[2], 6, 2);
  form.dars.value = AES3.key(b[4], 0, 2);
  form.chnum.value = (b[3] & 0x80 ? b[3] & 0x0f : b[3] & 0x7f) + 1;
  form.origin.value = AES3.ascii(b.slice(6, 10));
  form.dest.value = AES3.ascii(b.slice(10, 14));
  proFields(form);
}

async function applyTx(bytes) {
  const form = $("#txform"), cs = txControls();
  if (!cs.length) return;
  let b = bytes;
  if (!b) {
    if (form.pro.value === "1") {
      b = AES3.fromHex(cs[0].value);
      if (!(b[0] & 1)) b = AES3.proDefault();
      b[0] = (b[0] & ~2) | (form.nonpcm.value === "1" ? 2 : 0);
      AES3.setField(b, 0, 2, form.emphasis.value || "001");
      AES3.setField(b, 1, 0, form.chmode.value || "0000");
      AES3.setField(b, 1, 4, form.userbits.value || "0000");
      AES3.setField(b, 2, 6, form.align.value || "00");
      AES3.setField(b, 4, 0, form.dars.value || "00");
      const n = Math.min(128, Math.max(1, Number(form.chnum.value) || 1));
      b[3] = (n - 1) & 0x7f;        // channel number, undefined multichannel mode
      AES3.setAscii(b, 6, form.origin.value);
      AES3.setAscii(b, 10, form.dest.value);
    } else {
      b = new Uint8Array(24);       // consumer: zero, the driver enters the sampling frequency
    }
  }
  document.activeElement?.blur();
  for (const c of cs) await write(c.numid, AES3.toHex(b));
}

// raw table of all controls
function buildRaw() {
  const tb = $("#allcontrols tbody");
  tb.innerHTML = "";
  for (const c of [...controls.values()].sort((a, b) => a.numid - b.numid)) {
    const tr = document.createElement("tr");
    tr.dataset.raw = c.numid;
    const acc = (c.access.read ? "r" : "-") + (c.access.write ? "w" : "-") + (c.access.volatile ? "v" : "-")
      + (c.access.inactive ? "i" : "") + (c.access.locked ? "L" : "");
    let type = c.type + (c.count > 1 ? `×${c.count}` : "");
    if ("min" in c) type += ` ${c.min}..${c.max}`;
    tr.innerHTML = `<td>${c.numid}</td><td>${escapeHtml(c.name)}</td><td>${c.index}</td><td>${type}</td>`
      + `<td><code>${acc}</code></td><td class="rawval"></td>`;
    tb.appendChild(tr);
    renderRaw(c);
  }
}

function renderRaw(c) {
  const td = $(`tr[data-raw="${c.numid}"] .rawval`);
  if (!td) return;
  let v = c.value;
  if (v == null) v = c.error ? `(${c.error})` : "—";
  else if (c.type === "ENUMERATED") v = v.map(i => `${i}: ${c.items[i]}`).join(", ");
  else if (Array.isArray(v)) v = v.join(", ");
  td.innerHTML = `<code>${escapeHtml(v)}</code>`;
}

// --- server communication ---------------------------------------------------

async function api(path, opts) {
  const r = await fetch(path, opts);
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw new Error(j.error || `${r.status} ${r.statusText}`);
  return j;
}

async function load() {
  const d = await api("/api/controls");
  readOnly = d.read_only;
  controls = new Map(d.controls.map(c => [c.numid, c]));
  byKey = new Map(d.controls.map(c => [keyOf(c.name, c.index), c.numid]));
  $("#cardname").textContent = d.card ? `${d.card.longname} (${d.card.driver})` : "";
  $("#readonly").hidden = !readOnly;
  bind();
  buildRaw();
  for (const n of controls.keys()) render(n);
  setConn("ok", "connected");
}

async function write(numid, value) {
  try {
    const r = await api(`/api/controls/${numid}`, {method: "PUT", headers: {"Content-Type": "application/json"},
                                                    body: JSON.stringify({value})});
    update(numid, r.value);
    // the controller enters the CRCC with the next block: read it again
    if (controls.get(numid)?.type === "IEC958") setTimeout(() => refresh([numid]), 300);
  } catch (e) {
    toast(`${controls.get(numid)?.name}: ${e.message}`);
    render(numid);                  // back to the value in effect
  }
}

function update(numid, value) {
  const c = controls.get(numid);
  if (!c) return;
  c.value = value && value.error ? null : value;
  render(numid);
}

async function refresh(ids) {
  try {
    const v = await api(`/api/values?numid=${ids.join(",")}`);
    for (const [n, val] of Object.entries(v)) update(Number(n), val);
  } catch (e) { /* the next poll will tell */ }
}

// volatile controls aren't notified: poll them, and the channel status
// defaults, which the driver (sampling frequency, word length) and the
// controller (CRCC) change without notification
async function poll() {
  clearTimeout(pollTimer);
  try {
    if (!document.hidden && controls.size) {
      const ids = [...controls.values()]
        .filter(c => c.access.volatile || (c.type === "IEC958" && /Default$/.test(c.name)))
        .map(c => c.numid);
      if (ids.length) {
        const v = await api(`/api/values?numid=${ids.join(",")}`);
        for (const [n, val] of Object.entries(v)) update(Number(n), val);
      }
    }
  } catch (e) {
    setConn("bad", "no answer");
  }
  pollTimer = setTimeout(poll, POLL_MS);
}

function events() {
  const es = new EventSource("/api/events");
  es.addEventListener("value", ev => { const d = JSON.parse(ev.data); update(d.numid, d.value); });
  es.addEventListener("reload", () => load().catch(e => setConn("bad", e.message)));
  es.addEventListener("card", ev => {
    if (!JSON.parse(ev.data).present) setConn("bad", "card not present");
    else load().catch(e => setConn("bad", e.message));
  });
  es.onopen = () => load().catch(e => setConn("bad", e.message));
  es.onerror = () => setConn("bad", "server not reachable");
}

function setConn(state, text) {
  $("#conn .lamp").className = `lamp ${state}`;
  $("#conn .text").textContent = text;
}

let toastTimer;
function toast(msg) {
  const t = $("#toast");
  t.textContent = msg;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.hidden = true; }, 6000);
}

buildChannels();
buildTxForm();
events();
poll();
