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

// The deviation is measured over single windows (96 ms with a microphone in
// mode 2) in steps of 1.4 ppm, so it is averaged over the latest polls. A real
// change of frequency starts a new average.
const DEV_AVG = 10, DEV_JUMP = 2000;    // polls; 0.01 ppm
const deviations = new Map();           // numid -> latest values

function averageDeviation(numid, v) {
  let h = deviations.get(numid) ?? [];
  if (v == null || v === -32768) return deviations.delete(numid);
  if (h.length && Math.abs(v - h.reduce((a, b) => a + b) / h.length) > DEV_JUMP) h = [];
  deviations.set(numid, [...h, v].slice(-DEV_AVG));
}

// --- receive errors --------------------------------------------------------
// The driver counts them by type and notifies new ones, about 4 times a second
// while they go on. An error counts as current for a while after the latest one.

const ERR_TYPES = ["parity errors", "coding errors", "lock lost", "invalid samples", "slips"];
const ERR_CURRENT_MS = 1500;
const rxErrors = LETTERS.map(() => ({counts: null, last: [], timer: null}));     // last: time per type

function noteErrors(ch, counts) {
  const e = rxErrors[ch];
  if (!counts) return;
  const now = Date.now();
  if (e.counts) counts.forEach((n, i) => { if (n > e.counts[i]) e.last[i] = now; });
  e.counts = [...counts];
  clearTimeout(e.timer);                // show their end, which isn't notified
  if (currentErrors(ch).length) e.timer = setTimeout(() => {
    render(ctl(`AES ${LETTERS[ch]} Signal`)?.numid);
  }, ERR_CURRENT_MS + 50);
}

const currentErrors = ch => ERR_TYPES.filter((_, i) => Date.now() - (rxErrors[ch].last[i] ?? 0) < ERR_CURRENT_MS);

// So many errors that no block gets through: the controller has no phase, and
// the channel status isn't updated
const receptionFaulty = ch => ctl(`AES ${LETTERS[ch]} Deviation`)?.value?.[0] === -32768
  && !!ctl(`AES ${LETTERS[ch]} Signal`)?.value?.[0] && /parity|coding/.test(currentErrors(ch));

// The input's sampling rate if it isn't the card's: text, else "". The converter
// measures the rate; the deviation is at its limit at another one, or invalid.
function otherRate(ch) {
  const hz = ctl(`AES ${LETTERS[ch]} SRC Input Rate`)?.value?.[0], card = sampleRateHz();
  if (hz && card && Math.abs(hz / card - 1) > 0.01) return `other sampling rate (${(hz / 1000).toFixed(1)} kHz)`;
  return Math.abs(ctl(`AES ${LETTERS[ch]} Deviation`)?.value?.[0] ?? 0) === 32767 ? "other sampling rate" : "";
}

// Whether another sampling rate is fine: the user has put the converter in the
// path, and nothing needs the input to be synchronous, i.e. neither the
// microphone's synchronization, nor the card's clock, nor the output (Receiver
// Output passes the samples on without the converter).
function anyRateFine(ch) {
  const value = name => ctl(name)?.value?.[0], L = LETTERS[ch], src = ctl("Clock Source");
  return value(`AES ${L} Capture Path`) === 0 && !value(`AES ${L} Mic Sync Switch`)
    && src?.items?.[src.value?.[0]] !== `AES ${L}` && value(`AES ${L} Transmit Source`) !== 2;
}

// One indicator for the state of the input. ok: the card can synchronize to it
// and measures its phase, or it needn't, see anyRateFine(); bad: it can't, for
// errors; warn: anything else that is wrong, the signal may be usable all the same.
function signalState(ch) {
  const now = currentErrors(ch), dev = ctl(`AES ${LETTERS[ch]} Deviation`)?.value?.[0];
  const muted = autoMuted(ch), note = Object.values(muted).some(Boolean) ? " (muted)" : "";
  if (!ctl(`AES ${LETTERS[ch]} Signal`)?.value?.[0]) return ["off", "no signal"];
  if (receptionFaulty(ch) || now.includes("lock lost")) return ["bad", `no sync possible: ${now.join(", ")}${note}`];
  const other = otherRate(ch), fine = other && anyRateFine(ch);
  const problems = [...now, ...(other && !fine ? [other] : [])];
  if (muted.nonAudio || isNonAudio(ch)) problems.unshift("non-audio");
  if (muted.invalid && !now.includes("invalid samples")) problems.push("invalid samples");
  if (muted.waiting) problems.push("waiting for channel status");
  if (!problems.length && !fine && dev === -32768) problems.push("phase not measurable");
  return problems.length ? ["warn", problems.join(", ") + note] : ["ok", fine ? `good, ${other}` : "good"];
}

// Why the received signal is muted automatically at the moment. A recording of
// the playback instead of the input isn't affected.
function autoMuted(ch) {
  const v = ctl(`AES ${LETTERS[ch]} Auto-Muted`)?.value ?? [];
  if (ctl(`AES ${LETTERS[ch]} Internal Loopback Switch`)?.value?.[0]) return {};
  return {noLock: !!v[0], nonAudio: !!v[1], invalid: !!v[2], waiting: !!v[3]};
}

// data instead of audio, by the received channel status
const isNonAudio = ch => ["", "Right "].some(s =>
  AES3.fromHex(ctl(`IEC958 ${s}Capture Default`, ch)?.value ?? "")[0] & 2);

// the latest errors, once they are over
function pastErrors(ch) {
  const last = rxErrors[ch].last, t = Math.max(0, ...last.filter(Boolean));
  if (!t || currentErrors(ch).length) return "";
  const what = ERR_TYPES.filter((_, i) => last[i] && t - last[i] < ERR_CURRENT_MS);
  return `${what.join(", ")} until ${new Date(t).toLocaleTimeString("en-GB")}`;
}

function renderSignal(ch) {
  const c = ctl(`AES ${LETTERS[ch]} Signal`), el = c?.value && $(`output[data-numid="${c.numid}"]`);
  if (el) el.innerHTML = FMT.signal(c, ch);
}

// --- formatting of values, by the meaning of the control -------------------

const FMT = {
  enum: c => c.items ? c.items[c.value[0]] ?? "?" : String(c.value[0]),
  locked: c => c.value[0] ? lamp("ok", "locked") : lamp("bad", "unlocked"),
  lamp: c => c.value[0] ? lamp("ok", "yes") : lamp("off", "no"),
  // internal loopback takes port A away from both the SRC and the receiver
  bypass: (c, ch) => ctl(`AES ${LETTERS[ch]} Internal Loopback Switch`)?.value?.[0]
    ? lamp("off", "— (internal loopback)")
    : c.value[0] && ctl(`AES ${LETTERS[ch]} Frequency Lock`)?.value?.[0] === false && ctl(`AES ${LETTERS[ch]} Signal`)?.value?.[0]
      ? lamp("warn", "yes, without lock: slips") : FMT.lamp(c),
  signal: (c, ch) => {
    const past = pastErrors(ch);
    return lamp(...signalState(ch)) + (past && `<div class="muted small">${escapeHtml(past)}</div>`);
  },
  ppm: c => {
    if (c.value[0] === -32768) return lamp("off", "—");
    const h = deviations.get(c.numid) ?? c.value, v = h.reduce((a, b) => a + b) / h.length;
    return `${v >= 0 ? "+" : "−"}${Math.abs(v / 100).toFixed(2)} ppm`;
  },
  hz: c => c.value[0] ? `${(c.value[0] / 1000).toFixed(2)} kHz` : lamp("off", "—"),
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
    $(".channel", node).dataset.ch = ch;
    // the tooltip of a name also on its value
    for (const dt of $$("dt[title]", node)) dt.nextElementSibling.title = dt.title;
    buildSrc($(".srcfold", node), ch);
    $(".udfold", node).ontoggle = ev => {
      if (ev.target.open) renderUd(ch);
      else mics[ch].pending = {};
    };
    host.appendChild(node);
  });
}

// transmitted channel status: per channel, with the subchannels linked
// (one parameter set) or separate (left and right)
const TX = {
  left: ch => ctl("IEC958 Playback Default", ch),
  right: ch => ctl("IEC958 Right Playback Default", ch),
  link: ch => ctl("IEC958 Subchannel Link Playback Switch", ch),
};

function buildTx() {
  const host = $("#txchannels");
  host.innerHTML = "";
  const tpl = $("#txch-tpl");
  LETTERS.forEach((L, ch) => {
    const form = tpl.content.firstElementChild.cloneNode(true);
    form.dataset.ch = ch;
    $(".letter", form).textContent = L;
    for (const n of ["emphasis", "chmode", "userbits", "align", "dars"]) fillSelect(form[n], AES3.options(n));
    // second field per value for the right subchannel, named with a suffix
    for (const row of $$(".row:not(.sides)", form)) {
      const l = $("[name]", row), r = l.cloneNode(true), text = $("span", row).textContent;
      r.name += RIGHT;
      r.classList.add("right");
      l.setAttribute("aria-label", text);
      r.setAttribute("aria-label", `${text}, right subchannel`);
      row.append(r);
    }
    // edits not applied yet are kept from being overwritten by the polling
    form.oninput = ev => {
      if (!ev.target.name) return;
      setDirty(form, true);
      proFields(form);
    };
    form.onsubmit = ev => { ev.preventDefault(); applyTx(form, formBlock); };
    form.prodefault.onclick = () => applyTx(form, () => AES3.proDefault());
    $(".link", form).onchange = async ev => {
      const c = TX.link(ch);
      if (!c) return;
      await write(c.numid, [ev.target.checked]);
      if (TX.right(ch)) await refresh([TX.right(ch).numid]);
      renderTxCh(ch, true);
    };
    host.appendChild(form);
  });
}

function setDirty(form, dirty) {
  form.classList.toggle("dirty", dirty);
}

const RIGHT = "_r";              // name suffix of the right subchannel's fields
const isSplit = form => form.classList.contains("split");

// enable the fields that apply to the format, mark values that differ
function proFields(form) {
  for (const row of $$(".row:not(.sides)", form)) {
    const [l, r] = $$("[name]", row);
    if (row.classList.contains("pro")) {
      l.disabled = readOnly || form.pro.value !== "1";
      r.disabled = readOnly || form["pro" + RIGHT].value !== "1";
      row.classList.toggle("disabled", l.disabled && (!isSplit(form) || r.disabled));
    }
    row.classList.toggle("differs", isSplit(form) && l.value !== r.value);
    // narrow fields: the full text as a tooltip
    for (const e of [l, r]) e.title = e.selectedOptions?.[0]?.text ?? e.value;
  }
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
      if (el.tagName !== "OUTPUT") (el.closest("dd") ?? el).title = "Needs a newer driver or firmware";
      continue;
    }
    el.dataset.numid = c.numid;
    if (el.tagName === "SELECT") {
      el.innerHTML = c.items.map((t, i) => `<option value="${i}">${escapeHtml(t)}</option>`).join("");
      el.disabled = readOnly || !c.access.write;
      el.onchange = () => write(c.numid, [Number(el.value)]);
    } else if (el.tagName === "INPUT" && el.type === "checkbox") {
      el.disabled = readOnly || !c.access.write;
      // data-invert: ALSA's switches are on when not muted
      el.onchange = () => write(c.numid, [el.checked !== ("invert" in el.dataset)]);
    }
  }
  for (const form of $$("form.txch")) {
    const ch = Number(form.dataset.ch), ok = !!TX.left(ch);
    form.hidden = !ok;
    $$("input, select, button", form).forEach(e => { e.disabled = readOnly; });
    $(".link", form).disabled = readOnly || !TX.link(ch);
    proFields(form);
  }
}

// force: also a selection that has the focus (else it may be open just now)
function render(numid, force = false) {
  const c = controls.get(numid);
  if (!c) return;
  for (const el of $$(`[data-numid="${numid}"]`)) {
    if (c.value == null) continue;
    if (el.tagName === "SELECT") {
      if (/ Remote Mode$/.test(c.name)) fillModes(el, c);
      if (force || document.activeElement !== el) el.value = c.value[0];
    } else if (el.tagName === "INPUT") {
      el.checked = !!c.value[0] !== ("invert" in el.dataset);
    } else {
      const f = FMT[el.dataset.fmt] || FMT.enum;
      el.innerHTML = f(c, Number(el.dataset.ch));
    }
  }
  // dependants
  if (/^AES . Phantom Power Switch$/.test(c.name)) render(ctl(c.name.replace("Power Switch", "Voltage"))?.numid);
  if (/^AES . (Internal Loopback Switch|Frequency Lock|Signal)$/.test(c.name)) render(ctl(`AES ${c.name[4]} SRC Bypass`)?.numid);
  if (/^IEC958 (Right )?Capture Default$/.test(c.name)) { renderRx(c.index); renderSignal(c.index); }
  if (/^AES . (Deviation|Receive Errors|SRC Input Rate|Auto-Muted|Internal Loopback Switch|Capture Path|Mic Sync Switch|Transmit Source)$/.test(c.name)) renderSignal(LETTERS.indexOf(c.name[4]));
  if (/^(Clock Source|Sample Rate)$/.test(c.name)) LETTERS.forEach((_, i) => renderSignal(i));
  if (/^AES . (Signal|Deviation)$/.test(c.name)) renderRx(LETTERS.indexOf(c.name[4]));
  if (/^AES . (Signal|User Data)$/.test(c.name)) renderUdNone(LETTERS.indexOf(c.name[4]));
  if (/^IEC958 (Right )?Playback Default$|^IEC958 Subchannel Link Playback Switch$/.test(c.name)) renderTxCh(c.index);
  if (/^AES . (Mic Sync Switch|Signal|Deviation|Remote Mode)$/.test(c.name)) renderSync(LETTERS.indexOf(c.name[4]));
  if (/^AES . (Playback Switch|Transmit Source)$/.test(c.name)) renderOutNote(LETTERS.indexOf(c.name[4]));
  if (/^AES . (Capture Path|Internal Loopback Switch|SRC Capture Volume|SRC Capture Switch)$/.test(c.name)) renderSrc(LETTERS.indexOf(c.name[4]));
  if (/^AES . (Capture Path|De-Emphasis)$/.test(c.name)) renderRx(LETTERS.indexOf(c.name[4]));
  if (c.name === "IEC958 Capture Default") renderSync(c.index);
  if (c.name === "Sample Rate") {
    LETTERS.forEach((_, i) => { renderRx(i); renderSync(i); });
    renderTxCommon();
  }
  renderRaw(c);
}

// --- functions of the sample rate converter --------------------------------
// Only with the capture path SRC: the others ask for the unprocessed input, and the
// driver keeps them neutral.

const VOL_MAX = 255;            // 0 dB, steps of 0.5 dB
const volCtl = ch => ctl(`AES ${LETTERS[ch]} SRC Capture Volume`);
const vols = LETTERS.map(() => ({linked: null, next: null, busy: false}));   // linked: null until known

function buildSrc(fold, ch) {
  const st = vols[ch], box = $(".vol", fold);
  $("summary", fold).onclick = ev => { if (fold.classList.contains("locked")) ev.preventDefault(); };
  for (const row of $$(".volrow", fold)) {
    const side = Number(row.dataset.side), [range, num] = $$("input", row);
    const set = v => {
      const value = [...(st.next ?? volCtl(ch).value)];
      value[side] = Math.min(VOL_MAX, Math.max(0, Math.round(v)));
      if (st.linked) value[1 - side] = value[side];
      sendVolume(ch, value);
    };
    range.oninput = () => set(Number(range.value));
    num.onchange = () => num.value === "" ? renderSrc(ch, true) : set(VOL_MAX + 2 * Number(num.value));
  }
  $(".vollink", box).onchange = ev => {
    st.linked = ev.target.checked;
    const [l, r] = volCtl(ch).value;
    if (st.linked && l !== r) sendVolume(ch, [l, l]);
    else renderSrc(ch);
  };
}

// While the slider moves, only the latest value is sent once the previous one
// is through; the display follows the slider, not the answers.
async function sendVolume(ch, value) {
  const st = vols[ch];
  st.next = value;
  renderSrc(ch, true);
  if (st.busy) return;
  st.busy = true;
  let sent;
  do {
    sent = st.next;
    if (!await write(volCtl(ch).numid, sent)) break;
  } while (st.next !== sent);
  st.busy = false;
  st.next = null;
  renderSrc(ch);
}

// force: also a number field that has the focus
function renderSrc(ch, force = false) {
  const L = LETTERS[ch], fold = $(".srcfold", panel(ch)), c = volCtl(ch), st = vols[ch];
  const path = ctl(`AES ${L} Capture Path`)?.value?.[0], loop = ctl(`AES ${L} Internal Loopback Switch`)?.value?.[0];
  const locked = !c || path !== 0;
  fold.classList.toggle("locked", locked);
  if (locked) fold.open = false;
  $(".srcnote", fold).innerHTML = !c ? lamp("off", "needs a newer driver") : locked ? lamp("off", "needs capture path SRC")
    : loop ? lamp("warn", "not recorded: internal loopback")
    : ctl(`AES ${L} SRC Capture Switch`)?.value?.[0] === false ? lamp("warn", "soft mute on") : "";
  if (!c?.value) return;
  const value = st.next ?? c.value;
  st.linked = (st.linked ?? true) && value[0] === value[1];
  $(".vol", fold).classList.toggle("linked", st.linked);
  $(".vollink", fold).checked = st.linked;
  $$(".volrow", fold).forEach((row, i) => {
    const [range, num] = $$("input", row);
    range.value = value[i];
    if (force || document.activeElement !== num) num.value = ((value[i] - VOL_MAX) / 2).toFixed(1);
  });
  for (const e of $$(".vol input", fold)) e.disabled = readOnly;
}

// The input's pre-emphasis, and whether the converter removes it: a note
function emphasisNote(ch, d) {
  if (!d?.emphasis || /^(not indicated|none)$/.test(d.emphasis)) return "";
  const L = LETTERS[ch], src = ctl(`AES ${L} Capture Path`)?.value?.[0] === 0;
  const item = ctl(`AES ${L} De-Emphasis`), mode = src && item?.value ? item.items[item.value[0]] : "Off";
  const removed = d.emphasis === AES3.EMPHASIS_50_15 && (mode === "Automatic" ? d.deemphasisRate : mode !== "Off");
  return removed ? lamp("ok", "emphasis removed") : lamp("warn", `emphasis ${d.emphasis}`);
}

// the transmitter's mute doesn't reach a line input passed on
function renderOutNote(ch) {
  const L = LETTERS[ch], sw = ctl(`AES ${L} Playback Switch`);
  const vain = sw && !sw.value?.[0] && ctl(`AES ${L} Transmit Source`)?.value?.[0] === 3;
  $(".outnote", panel(ch)).innerHTML = vain ? lamp("warn", "no effect on line input") : "";
}

function sampleRateHz() {
  const c = ctl("Sample Rate");
  const t = c?.items?.[c.value?.[0]] ?? "";
  const m = t.match(/^([\d.]+) kHz$/);
  return m ? parseFloat(m[1]) * 1000 : 0;
}

// The sampling rate the input indicates in its channel status ("48 kHz")
const micRate = ch => AES3.decode(AES3.fromHex(ctl("IEC958 Capture Default", ch)?.value))?.fs;

// Why the microphone's rate rules out mode 2 synchronization, "" if it doesn't
// or isn't known. The deviation alone won't do: an input at half the card's
// rate measures as 0 ppm, because the controller takes every other block for
// missed. At its limits (±327.67 ppm), or invalid (-32768) despite a signal, as
// at four times the card's rate, the rates differ in any case.
function rateMismatch(ch) {
  const L = LETTERS[ch], card = Math.round(sampleRateHz());
  if (!ctl(`AES ${L} Signal`)?.value?.[0]) return "";
  const text = micRate(ch), mic = Math.round(parseFloat(text) * 1000);     // NaN: not indicated
  if (card && mic && mic !== card) return `mic at ${text}`;
  return Math.abs(ctl(`AES ${L} Deviation`)?.value?.[0] ?? 0) >= 32767 ? "other mic rate" : "";
}

// The remote control modes on offer. A microphone advertises mode 2
// synchronization in its status page; nothing advertises mode 3 yet, and the
// controller's firmware doesn't support it. So mode 3 only appears if it was
// set by other means, to show the state and to leave it. Mode 2 is always there:
// it also serves microphones with remote control but without synchronization.
function fillModes(el, c) {
  const modes = c.items.map((t, i) => [i, t]).filter(([i]) => i === 0 || i === c.value[0]);
  if (el.options.length !== modes.length) fillSelect(el, modes);
}

// Why synchronization can't be used: [reason, whether it is certain], or null
function syncObstacle(ch) {
  const L = LETTERS[ch], signal = !!ctl(`AES ${L} Signal`)?.value?.[0], status = micStatus(ch);
  if (!signal) return ["no signal", false];
  if (receptionFaulty(ch)) return ["reception errors", true];
  if (!status) return [hasUserData(ch) ? "waiting for mic status" : "no mic status", false];
  if (!AES42.hasSync(status)) return ["not supported", true];
  if (ctl(`AES ${L} Remote Mode`)?.value?.[0] !== 0) return ["needs Mode 2", true];
  const why = rateMismatch(ch);
  return why ? [why, true] : null;
}

// Synchronization is only offered if the microphone advertises it and runs at
// the card's sampling rate. If it is on already, it can still be switched off.
function renderSync(ch) {
  const c = ctl(`AES ${LETTERS[ch]} Mic Sync Switch`), el = c && $(`input[data-numid="${c.numid}"]`);
  if (!el) return;
  const [why, certain] = syncObstacle(ch) ?? ["", false], on = !!c.value?.[0], note = $(".syncnote", el.closest("dd"));
  el.disabled = readOnly || !c.access.write || (!!why && !on);
  note.innerHTML = !why ? "" : lamp(on && certain ? "warn" : "off", why);
  note.title = why ? "Synchronization needs a microphone that supports it and is set to the card's sampling rate." : "";
}

const csRows = (b, fs, extra = "") => AES3.rows(AES3.decode(b), fs).map(([k, v, s]) =>
  `<dt>${escapeHtml(k)}</dt><dd class="${s}">${escapeHtml(v)}</dd>`).join("") + extra;
const sameBlock = (a, b) => a.length >= 23 && b.length >= 23 && a.slice(0, 24).every((v, k) => v === b[k]);

// received channel status: one list while the subchannels agree, else two
function renderRx(ch) {
  const host = $(".rxcs", panel(ch)), l = ctl("IEC958 Capture Default", ch);
  if (!host || !l || l.value == null) return;
  const r = ctl("IEC958 Right Capture Default", ch);
  const bl = AES3.fromHex(l.value), br = r?.value != null ? AES3.fromHex(r.value) : null;
  const empty = bl.every(x => !x) && (!br || br.every(x => !x));
  // without a signal or good blocks, the controller keeps the last block received
  const why = !ctl(`AES ${LETTERS[ch]} Signal`)?.value?.[0] ? "no signal" : receptionFaulty(ch) ? "reception errors" : "";
  const stale = !!why && !empty;
  const fs = sampleRateHz();
  let html = stale ? `<p class="warn small">${why}: last good block</p>` : "";
  if (!br || sameBlock(bl, br)) {
    html += `<dl class="csdl">${csRows(bl, fs)}</dl>`;
  } else {
    html += `<h4>Left subchannel</h4><dl class="csdl">${csRows(bl, fs)}</dl>`
          + `<h4>Right subchannel</h4><dl class="csdl">${csRows(br, fs)}</dl>`;
  }
  host.innerHTML = html;
  host.classList.toggle("stale", stale);
  // in the collapsed panel's title: only what is out of the ordinary
  const notes = [], blocks = br ? [bl, br] : [bl];
  if (stale) notes.push(lamp(why === "no signal" ? "off" : "warn", why));
  else if (!empty) {
    if (blocks.some(b => !(b[0] & 1))) notes.push(lamp("warn", "consumer"));
    if (blocks.some(b => (b[0] & 1) && AES3.crcc(b) !== b[23])) notes.push(lamp("bad", "CRCC wrong"));
    notes.push(emphasisNote(ch, AES3.decode(bl)));
    if (br && !sameBlock(bl, br)) notes.push(`<span class="muted">subchannels differ</span>`);
  } else notes.push(lamp("off", "none"));
  $(".rxnote", panel(ch)).innerHTML = notes.join(" ");
}

// --- AES42 user data -------------------------------------------------------
// The microphone sends its pages one per block, most of them only once a
// second: the server samples the control in quick succession, and the latest
// block of every page is kept. This goes on while the channel's panel is open;
// while it is closed, only until the status page tells what the microphone
// supports.

const UD_SAMPLE_MS = 500, UD_PAUSE_MS = 500, UD_STALE_MS = 6000;
const UD_TRIES = 10;            // rounds without a status page, then only every UD_TRIES-th

// per channel: pages: key -> {block, time}; known: the status page is from the
// microphone connected now; pending: settings sent, not confirmed yet
const mics = LETTERS.map((_, ch) => ({ch, pages: new Map(), known: false, tries: 0, differ: false, error: "", pending: {}}));

const panel = ch => $(`.channel[data-ch="${ch}"]`);
const udCtl = ch => ctl(`AES ${LETTERS[ch]} User Data`);
const hasSignal = ch => !!ctl(`AES ${LETTERS[ch]} Signal`)?.value?.[0];
const hasUserData = ch => /[^0]/.test(udCtl(ch)?.value ?? "");
const micStatus = ch => mics[ch].known ? mics[ch].pages.get("0").block : null;

// a note in the panel's title if there is nothing to show
function renderUdNone(ch) {
  const m = mics[ch];
  if (!hasSignal(ch)) {                 // switched off: what was set may be gone
    remoteSet[ch] = {};
    m.known = false;
    m.tries = 0;
  }
  const why = !udCtl(ch) ? "needs a newer driver" : !hasSignal(ch) ? "no signal" : m.known || hasUserData(ch) ? "" : "no user data";
  $(".udnone", panel(ch)).innerHTML = why && lamp("off", why);
  renderSync(ch);
}

// The microphone's console has a window of its own. One already open for the
// channel is brought to the front, not loaded again.
function openConsole(ch) {
  const w = window.open("", `aes42console${LETTERS[ch]}`, "width=860,height=540");
  if (!w) return toast("the browser blocked the console window");
  if (!w.location.pathname.endsWith("/console.html")) w.location = new URL(`console.html?ch=${LETTERS[ch]}`, location.href);
  w.focus();
}

async function sampleMic(m) {
  try {
    const r = await api(`/api/sample?numid=${udCtl(m.ch).numid}&ms=${UD_SAMPLE_MS}`), now = Date.now();
    const live = r.values.filter(v => /[^0]/.test(v)).map(AES3.fromHex);
    for (const b of live) m.pages.set(AES42.keyOf(b), {block: b.slice(0, 24), time: now});
    if (live.some(b => AES42.keyOf(b) === "0") && hasSignal(m.ch)) m.known = true;
    m.differ = live.some(b => b.slice(0, 24).some((x, i) => x !== b[24 + i]));
    m.error = "";
  } catch (e) { m.error = e.message; }
  renderUdNone(m.ch);
  renderUd(m.ch);
}

async function sampleMics() {
  for (;;) {
    if (!document.hidden)
      await Promise.all(mics.filter(({ch, known, tries}) => udCtl(ch) && hasSignal(ch) && ($(".udfold", panel(ch)).open
        || (!known && hasUserData(ch) && (tries < UD_TRIES || tries % UD_TRIES === 0)))).map(sampleMic));
    for (const m of mics) {
      m.tries = m.known ? 0 : m.tries + 1;
      if (!hasSignal(m.ch)) renderUd(m.ch);
    }
    await new Promise(r => setTimeout(r, UD_PAUSE_MS));
  }
}

function renderUd(ch) {
  const m = mics[ch], host = $(".udfold", panel(ch));
  if (!host.open) return;
  const now = Date.now(), keys = [...m.pages.keys()].sort(), signal = hasSignal(ch);
  const notes = [];
  if (m.error) notes.push(lamp("bad", m.error));
  if (!signal && keys.length) notes.push(lamp("warn", "no signal: last data received"));
  if (signal && !keys.length && hasUserData(ch)) notes.push("waiting for data …");
  // SCHOEPS console mode uses the right subchannel's user bits for text
  if (m.differ) notes.push("The subchannels differ (console mode?); shown is the left one.");
  $(".udnote", host).innerHTML = notes.join(" &nbsp; ") || (keys.length ? "Updated about once a second." : "");
  const list = rows => `<dl class="csdl">${rows.map(([k, v, s]) =>
    `<dt>${escapeHtml(k)}</dt><dd class="${s}">${escapeHtml(v)}</dd>`).join("")}</dl>`;
  let html = "";
  // the flags of the most recent block, preferably of the status page
  const latest = m.pages.get("0") ?? m.pages.get(keys[0]);
  if (latest) html += `<section class="${signal ? "" : "stale"}"><h4>Current state</h4>${list(AES42.common(latest.block))}</section>`;
  for (const k of keys) {
    const {block, time} = m.pages.get(k), p = AES42.page(block);
    if (AES42.pageOf(block) === 3 && !block.slice(1, 23).some(x => x)) continue;    // reserved and empty
    html += `<section class="${now - time > UD_STALE_MS ? "stale" : ""}"><h4>${p.title}</h4>${list(p.rows)}</section>`;
  }
  $(".udpages", host).innerHTML = html;
  renderSettings(m);
}

// --- remote settings of the microphone --------------------------------------
// Settings that the status page reports show the microphone's state; after a
// change, the report must follow within UD_CONFIRM_MS. The others show what
// was last set here.

const UD_CONFIRM_MS = 3000;
const remoteSet = LETTERS.map(() => ({}));      // per channel: command byte -> data byte last sent

// the value of a setting, or null if unknown
function settingValue(m, s, status) {
  if (s.report) return AES42.getField(s, s.report(status));
  if (s.fromSignal) return AES42.optionsOf(s, status).find(([, t]) => t === micRate(m.ch))?.[0] ?? null;
  const data = remoteSet[m.ch][s.cmd];
  return data == null ? null : AES42.getField(s, data);
}

function renderSettings(m) {
  const host = panel(m.ch), sec = $(".udset", host), status = m.pages.get("0")?.block, cmd = ctl(`AES ${LETTERS[m.ch]} Remote Command`);
  if (!status || !cmd) return;
  // build the fields only when the set of features changes, so that an open
  // selection isn't torn down by the updates
  const key = [...status.slice(3, 6), status[9], status[12]].join();
  if (sec.dataset.key !== key) {
    sec.dataset.key = key;
    const fields = $(".fields", sec), buttons = $(".buttons", sec);
    fields.innerHTML = buttons.innerHTML = "";
    for (const s of AES42.SETTINGS) {
      const has = !!s.has(status);
      if (!has && !s.report) continue;
      const tip = [s.tip, !has ? "The microphone reports this setting, but it can't be changed by remote control."
        : s.report || s.fromSignal ? "" : "The microphone doesn't report this setting; shown is what was last set here."].filter(Boolean).join("\n");
      let e;
      if (s.options === AES42.OFFON && s.id !== "comp") {
        e = document.createElement("input");            // a switch
        e.type = "checkbox";
      } else if (!has) {
        e = document.createElement("output");           // reported, but not settable
      } else if (s.options) {
        e = document.createElement("select");
        fillSelect(e, [...(s.report ? [] : [["", s.fromSignal ? "—" : "not reported"]]), ...AES42.optionsOf(s, status)]);
      } else {
        e = document.createElement("input");
        Object.assign(e, {type: "number", min: s.min, max: s.max, placeholder: "not reported"});
      }
      e.dataset.setting = s.id;
      e.setAttribute("aria-label", s.label);
      e.onchange = () => changeSetting(m, s, e);
      let row = s.group && $(`[data-group="${s.group}"]`, fields);
      if (!row) {
        row = document.createElement("div");
        row.className = "setrow";
        row.innerHTML = `<span>${escapeHtml(s.group ?? s.label)}</span>`;
        if (s.group) {
          row.dataset.group = s.group;
          row.insertAdjacentHTML("beforeend", `<div class="switches"></div>`);
        }
        row.title = tip;
        fields.append(row);
      }
      let field = e;
      if (e.type === "checkbox") {
        field = document.createElement("label");
        field.className = "switch";
        field.append(e, document.createElement("span"));
      }
      if (s.group) {
        const item = document.createElement("span");
        item.append(field, s.label.replace("Light ", ""));
        $(".switches", row).append(item);
      } else row.append(field);
      if (s.unit && has) row.append(s.unit);
    }
    for (const a of AES42.ACTIONS.filter(a => a.has(status))) {
      const b = document.createElement("button");
      b.type = "button";
      b.textContent = a.label;
      b.title = a.tip;
      b.onclick = () => micAction(m, a);
      buttons.append(b);
    }
    const con = document.createElement("button");
    con.type = "button";
    con.className = "console";
    con.textContent = "Console …";
    con.hidden = !AES42.hasConsole(status);
    con.onclick = () => openConsole(m.ch);
    buttons.append(con);
    sec.hidden = false;
  }
  const on = !!ctl(`AES ${LETTERS[m.ch]} Phantom Power Switch`)?.value?.[0];
  const mode2 = ctl(`AES ${LETTERS[m.ch]} Remote Mode`)?.value?.[0] === 0;
  const why = readOnly ? "The server is read-only." : !on ? "Needs phantom power." : !mode2 ? "Needs remote control mode 2." : "";
  const con = $(".console", sec);
  con.disabled = !!why || !ctl("Console Channel");
  con.title = why || (ctl("Console Channel") ? "Command line of the microphone, in a window of its own" : "Needs a newer driver");
  $(".udsetnote", sec).textContent = why || "Changes are sent at once. “Not reported”: the microphone doesn’t report this setting; shown is what was last set here.";
  for (const s of AES42.SETTINGS) {
    const e = $(`[data-setting="${s.id}"]`, sec);
    if (!e) continue;
    let v = settingValue(m, s, status);
    if (e.tagName === "OUTPUT") {
      e.textContent = s.options ? AES42.optionsOf(s, status).find(([i]) => i === v)?.[1] ?? "?" : `${v} ${s.unit ?? ""}`;
      continue;
    }
    e.disabled = !!why || !s.has(status);
    const p = m.pending[s.id];
    if (p) {
      if (v === p.value) delete m.pending[s.id];
      else if (Date.now() < p.until) continue;          // not confirmed yet
      else {
        delete m.pending[s.id];
        toast(`${s.label}: the microphone didn't take the value`);
      }
    }
    if (e.type === "checkbox") {
      e.checked = !!v;
      e.indeterminate = v == null;          // not reported and not set yet
    } else if (document.activeElement !== e || p) e.value = v ?? "";
  }
}

async function sendRemote(m, ...pairs) {
  return write(ctl(`AES ${LETTERS[m.ch]} Remote Command`).numid, AES42.packet(pairs));
}

async function changeSetting(m, s, e) {
  const status = m.pages.get("0").block, max = (1 << s.bits) - 1;
  let v;
  if (e.type === "checkbox") v = Number(e.checked);
  else {
    if (e.value === "") return renderSettings(m);
    v = Math.min(s.max ?? max, Math.max(s.min ?? 0, Math.round(Number(e.value)) || 0));
    e.value = v;
  }
  // the other fields of the same data byte stay as they are: as just set, as
  // reported, or else at their defaults (0)
  const waiting = AES42.SETTINGS.filter(o => o.cmd === s.cmd && m.pending[o.id]);
  let data = s.report ? s.report(status) : remoteSet[m.ch][s.cmd] ?? 0;
  for (const o of waiting) data = AES42.setField(o, data, m.pending[o.id].value);
  const present = [s.cmd, data];
  data = AES42.setField(s, data, v);
  if (s.report || s.fromSignal) m.pending[s.id] = {value: v, until: Date.now() + UD_CONFIRM_MS};
  // The CMD 42 ignores a value it was sent before, even if it has reset the
  // setting meanwhile (preattenuation, by a change of the sampling rate). So
  // the reported state goes first, which changes nothing.
  const before = remoteSet[m.ch][s.cmd];
  if (!s.report) remoteSet[m.ch][s.cmd] = data;     // now, for a next change of the same byte
  const ok = await sendRemote(m, ...(s.report ? [present] : []), [s.cmd, data]);
  if (!ok) {
    delete m.pending[s.id];
    if (!s.report && remoteSet[m.ch][s.cmd] === data) remoteSet[m.ch][s.cmd] = before;
  }
  renderSettings(m);
}

async function micAction(m, a) {
  if (!confirm(a.ask)) return;
  if (!await sendRemote(m, a.pair)) return;
  if (a.resets) { remoteSet[m.ch] = {}; m.pending = {}; }
  renderSettings(m);
  if (a.done) setTimeout(() => {
    if ($(".udfold", panel(m.ch)).open && !a.done(m.pages.get("0").block)) toast(`${a.label}: the microphone didn't react`);
  }, UD_CONFIRM_MS);
}

function renderTxCommon() {
  const l = TX.left(0);
  if (!l || l.value == null) return;
  const d = AES3.decode(AES3.fromHex(l.value));
  $("#txfs").textContent = d?.fs ?? "—";
  $("#txwl").textContent = d?.professional ? `${d.wordlength} (${d.aux})` : "—";
}

function renderTxCh(ch, force) {
  const form = $(`form.txch[data-ch="${ch}"]`), l = TX.left(ch);
  if (!form || !l || l.value == null) return;
  const r = TX.right(ch), lk = TX.link(ch);
  const linked = lk ? !!lk.value?.[0] : true;
  $(".link", form).checked = linked;
  form.classList.toggle("split", !linked);
  const bl = AES3.fromHex(l.value), br = r?.value != null ? AES3.fromHex(r.value) : bl;
  // CRCC: per subchannel; the controller enters it in professional format
  const crc = (b, name) => (b[0] & 1) ? (AES3.crcc(b) === b[23] ? lamp("ok", `${name}CRCC ok`) : lamp("bad", `${name}CRCC wrong`)) : lamp("off", `${name}no CRCC (consumer)`);
  $(".crcline", form).innerHTML = linked ? crc(bl, "") : `${crc(bl, "L: ")} &nbsp; ${crc(br, "R: ")}`;
  if (ch === 0) renderTxCommon();
  renderTxNote();
  if (!force && form.classList.contains("dirty")) return;
  setDirty(form, false);
  for (const [b, x] of [[bl, ""], [br, RIGHT]]) {
    form["pro" + x].value = b[0] & 1 ? "1" : "0";
    form["nonpcm" + x].value = b[0] & 2 ? "1" : "0";
    form["emphasis" + x].value = AES3.key(b[0], 2, 3);
    form["chmode" + x].value = AES3.key(b[1], 0, 4);
    form["userbits" + x].value = AES3.key(b[1], 4, 4);
    form["align" + x].value = AES3.key(b[2], 6, 2);
    form["dars" + x].value = AES3.key(b[4], 0, 2);
    form["chnum" + x].value = (b[3] & 0x80 ? b[3] & 0x0f : b[3] & 0x7f) + 1;
    form["origin" + x].value = AES3.ascii(b.slice(6, 10));
    form["dest" + x].value = AES3.ascii(b.slice(10, 14));
  }
  proFields(form);
}

// notes in the collapsed panel's title: only what is out of the ordinary
function renderTxNote() {
  const notes = [], separate = [];
  LETTERS.forEach((L, ch) => {
    const l = TX.left(ch), r = TX.right(ch), lk = TX.link(ch);
    if (!l || l.value == null) return;
    const blocks = [AES3.fromHex(l.value)];
    if (lk && !lk.value?.[0] && r?.value != null) blocks.push(AES3.fromHex(r.value));
    if (blocks.some(b => b.every(x => !x))) notes.push(lamp("warn", `${L}: all zero`));
    else if (blocks.some(b => !(b[0] & 1))) notes.push(lamp("warn", `${L}: consumer format`));
    if (blocks.some(b => (b[0] & 1) && AES3.crcc(b) !== b[23])) notes.push(lamp("bad", `${L}: CRCC wrong`));
    if (blocks.length > 1) separate.push(L);
  });
  if (separate.length) notes.push(`<span class="muted">subchannels separate: ${separate.join(", ")}</span>`);
  $("#txnote").innerHTML = notes.join(" ");
}

// the channel status block for one side of the form; x: name suffix
function formBlock(form, x, current) {
  const v = name => form[name + x].value;
  if (v("pro") !== "1") return new Uint8Array(24);  // consumer: zero, the driver enters the sampling frequency
  const b = current[0] & 1 ? current.slice() : AES3.proDefault();
  b[0] = (b[0] & ~2) | (v("nonpcm") === "1" ? 2 : 0);
  AES3.setField(b, 0, 2, v("emphasis") || "001");
  AES3.setField(b, 1, 0, v("chmode") || "0000");
  AES3.setField(b, 1, 4, v("userbits") || "0000");
  AES3.setField(b, 2, 6, v("align") || "00");
  AES3.setField(b, 4, 0, v("dars") || "00");
  const n = Math.min(128, Math.max(1, Number(v("chnum")) || 1));
  b[3] = (n - 1) & 0x7f;            // channel number, undefined multichannel mode
  AES3.setAscii(b, 6, v("origin"));
  AES3.setAscii(b, 10, v("dest"));
  return b;
}

// write both sides, or only the left one (which sets both) while linked
async function applyTx(form, block) {
  const ch = Number(form.dataset.ch), l = TX.left(ch), r = TX.right(ch), split = isSplit(form);
  if (!l) return;
  const jobs = [[l, ""]];
  if (split && r) jobs.push([r, RIGHT]);
  // all values before the first write, whose answer may redraw the form
  const data = jobs.map(([c, x]) => [c.numid, AES3.toHex(block(form, x, AES3.fromHex(c.value)))]);
  for (const [numid, hex] of data) await write(numid, hex);
  renderTxCh(ch, true);
  if (!split && r) setTimeout(() => refresh([r.numid]), 300);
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
  if (!r.ok) throw Object.assign(new Error(j.error || `${r.status} ${r.statusText}`), {status: r.status, streams: j.streams});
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
  LETTERS.forEach((L, ch) => noteErrors(ch, ctl(`AES ${L} Receive Errors`)?.value));
  for (const n of controls.keys()) render(n);
  setConn("ok", "connected");
}

// why the clock source can't change now, and what to do about it
function clockBusy(streams) {
  const users = new Map();              // program -> what it does
  for (const {pcm, program} of streams) {
    const p = program ?? "an unknown program";
    users.set(p, [...(users.get(p) ?? []), pcm.endsWith("p") ? "playback" : "recording"]);
  }
  const list = [...users].map(([p, w]) => `${p} (${[...new Set(w)].join(" and ")})`).join(", ");
  let s = `The clock source can't be changed while the card is in use, to avoid disturbing the audio. In use by: ${list}.\n`;
  if ([...users.keys()].some(p => p !== "pipewire")) s += "Stop playback and recording there first.\n";
  if (users.has("pipewire")) s += "PipeWire keeps the card open even when nothing is playing. To release it, run on the Pi, as the user logged in there:\n"
    + "    systemctl --user stop wireplumber\nThis interrupts all audio on the Pi. After the change, run the same with “start”.";
  return s.trim();
}

async function write(numid, value) {
  try {
    const r = await api(`/api/controls/${numid}`, {method: "PUT", headers: {"Content-Type": "application/json"},
                                                    body: JSON.stringify({value})});
    update(numid, r.value);
    // the controller enters the CRCC with the next block: read it again
    if (controls.get(numid)?.type === "IEC958") setTimeout(() => refresh([numid]), 300);
    return true;
  } catch (e) {
    const name = controls.get(numid)?.name;
    if (name === "Clock Source" && e.streams?.length) toast(clockBusy(e.streams), 20000);
    else toast(`${name}: ${e.message}`);
    render(numid, true);            // back to the value in effect
    return false;
  }
}

function update(numid, value) {
  const c = controls.get(numid);
  if (!c) return;
  c.value = value && value.error ? null : value;
  if (/^AES . Deviation$/.test(c.name)) averageDeviation(numid, c.value?.[0]);
  if (/^AES . Receive Errors$/.test(c.name)) noteErrors(LETTERS.indexOf(c.name[4]), c.value);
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
function toast(msg, ms = 6000) {
  const t = $("#toast");
  t.textContent = msg;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.hidden = true; }, ms);
}

buildChannels();
buildTx();
events();
poll();
sampleMics();
