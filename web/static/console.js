// Terminal window for the console of an AES42 microphone (SCHOEPS console
// mode). The server passes the bytes on; the terminal is xterm.js.
"use strict";

const letter = (new URLSearchParams(location.search).get("ch") ?? "A").toUpperCase();
const channel = "ABCD".indexOf(letter);
const $ = sel => document.querySelector(sel);

const term = new Terminal({
  convertEol: true,             // the microphone ends lines with LF alone
  cursorBlink: true,
  scrollback: 10000,
  fontSize: 14,
  fontFamily: 'ui-monospace, "Cascadia Mono", Consolas, Menlo, "DejaVu Sans Mono", monospace',
  theme: {background: "#17171a", foreground: "#e8e8ea", cursor: "#e0575d", selectionBackground: "#55606e"},
});
const fit = new FitAddon.FitAddon();
term.loadAddon(fit);

let session = null;             // while connected
let outbox = [], sending = false;

const toBase64 = b => btoa(Array.from(b, x => String.fromCharCode(x)).join(""));
const fromBase64 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));

function note(text) {
  term.write(`${term.buffer.active.cursorX ? "\r\n" : ""}\x1b[90m[${text}]\x1b[0m\r\n`);
}

function setState(state, text) {
  $("#state .lamp").className = `lamp ${state}`;
  $("#state .text").textContent = text;
}

function setPending(n) {
  $("#pending").hidden = !n;
  $("#pending .n").textContent = `sending, ${n} characters left`;
}

async function put(path, body) {
  const r = await fetch(path, {method: "PUT", headers: {"Content-Type": "application/json"}, body: JSON.stringify(body)});
  if (!r.ok) {
    const e = new Error((await r.json().catch(() => ({}))).error || `${r.status} ${r.statusText}`);
    e.status = r.status;
    throw e;
  }
  return r;
}

// --- input: one request at a time, so that the order is kept ----------------

// ^C and ^\ are never sent, neither typed nor pasted: the CMD 42's shell isn't
// prepared for them. It takes ^H as backspace, not DEL, which terminals send.
const forMicrophone = text => text.replace(/[\x03\x1c]/g, "").replace(/\x7f/g, "\b");

function send(text, clear = false) {
  if (!session) return;
  text = forMicrophone(text);
  if (!text && !clear) return;
  if (clear) outbox = [];
  outbox.push({data: new TextEncoder().encode(text), clear});
  if (!sending) flush();
}

async function flush() {
  sending = true;
  while (outbox.length && session) {
    const batch = outbox;
    outbox = [];
    const data = batch.flatMap(x => Array.from(x.data));
    try {
      await put("/api/console/input", {session, data: toBase64(data), clear: batch[0].clear});
    } catch (e) {
      note(`not sent: ${e.message}`);
    }
  }
  sending = false;
}

// --- connection ---------------------------------------------------------------

async function connect(takeover = false) {
  $("#connect").hidden = true;
  setState("", "connecting");
  let reason = "connection lost";
  try {
    const r = await put("/api/console", {channel, takeover});
    const reader = r.body.pipeThrough(new TextDecoderStream()).getReader();
    let rest = "";
    for (;;) {
      const {value, done} = await reader.read();
      if (done) break;
      const lines = (rest + value).split("\n");
      rest = lines.pop();
      for (const l of lines) {
        const m = JSON.parse(l);
        if (m.session) {
          session = m.session;
          setState("ok", "connected");
          note(`channel ${letter} connected, press Enter for the prompt`);
          term.focus();
        }
        if (m.data) term.write(fromBase64(m.data));
        if (m.pending != null) setPending(m.pending);
        if (m.closed) reason = m.closed;
      }
    }
  } catch (e) {
    if (e.status) reason = e.message;
    if (e.status === 409 && /another window/.test(e.message)) takeover = true;
    else takeover = false;
    $("#connect").dataset.takeover = takeover ? "1" : "";
  }
  if (session) $("#connect").dataset.takeover = "";
  session = null;
  outbox = [];
  setPending(0);
  setState("bad", "not connected");
  note(reason);
  $("#connect").textContent = $("#connect").dataset.takeover ? "Take over" : "Connect";
  $("#connect").hidden = false;
}

// --- keyboard and clipboard -----------------------------------------------------
// navigator.clipboard only exists on https or localhost, so this relies on the
// browser's own copy and paste events, which xterm.js handles.

term.attachCustomKeyEventHandler(ev => {
  if (ev.type !== "keydown" || ev.altKey || !(ev.ctrlKey || ev.metaKey)) return true;
  const key = ev.key.toLowerCase();
  if (key === "v") return false;                        // the browser pastes
  if (key === "c" && (ev.shiftKey || term.hasSelection())) {
    if (term.hasSelection()) {
      document.execCommand("copy");
      term.clearSelection();                            // as terminals do
    }
    ev.preventDefault();
    return false;
  }
  if (key === "c" && ev.ctrlKey) {                      // only stops what is still being sent
    if (!$("#pending").hidden) send("", true);
    ev.preventDefault();
    return false;
  }
  return true;
});
term.onData(d => send(d));

$("#clear").onclick = () => { term.clear(); term.focus(); };
$("#pending button").onclick = () => { send("", true); term.focus(); };
$("#connect").onclick = () => connect(!!$("#connect").dataset.takeover);

document.title = `Console ${letter} – AES42HAT`;
$("h1 .letter").textContent = letter;
term.open($("#term"));
fit.fit();
new ResizeObserver(() => fit.fit()).observe($("#term"));
if (channel < 0) { setState("bad", "no such channel"); note("no such channel"); }
else connect();
