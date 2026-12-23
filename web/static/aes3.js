// AES3 channel status (AES3-2-2009, clause 5): decoding and encoding.
// Byte values in ALSA order: bit 0 is the first transmitted bit and the least
// significant bit of numerical values. The tables are keyed by the field
// value written highest bit first, as in AES3-2 (and test/aes3cs.py).
"use strict";

const AES3 = (() => {
  const T = {
    emphasis: {"000": "not indicated", "001": "none", "011": "50/15 µs", "111": "ITU-T J.17"},
    fs0: {"00": "not indicated", "10": "48 kHz", "01": "44.1 kHz", "11": "32 kHz"},
    chmode: {"0000": "not indicated", "1000": "two-channel", "0100": "single channel (mono)",
             "1100": "primary/secondary", "0010": "stereo (channel 1 left)",
             "1110": "single channel, double fs", "0001": "single channel, double fs, stereo left",
             "1001": "single channel, double fs, stereo right", "1111": "multichannel"},
    userbits: {"0000": "not indicated", "1000": "192-bit block (e.g. AES42)", "0100": "AES18",
               "1100": "user defined", "0010": "IEC 60958-3", "1010": "AES52", "0110": "IEC 62537"},
    aux: {"000": "max. 20 bits", "100": "max. 24 bits", "010": "max. 20 bits + coordination",
          "110": "user defined"},
    wl24: {"000": null, "100": 23, "010": 22, "110": 21, "001": 20, "101": 24},
    wl20: {"000": null, "100": 19, "010": 18, "110": 17, "001": 16, "101": 20},
    align: {"00": "not indicated", "10": "SMPTE RP155 (−20 dB)", "01": "EBU R68 (−18.06 dB)",
            "11": "reserved"},
    dars: {"00": "no", "10": "grade 1", "01": "grade 2", "11": "reserved"},
    fs4: {"0000": null, "0001": 24000, "0010": 96000, "0011": 192000, "0100": 384000,
          "1001": 22050, "1010": 88200, "1011": 176400, "1100": 352800},
    fs0hz: {"10": 48000, "01": 44100, "11": 32000},
    conFs: {0: 44100, 2: 48000, 3: 32000, 4: 22050, 6: 24000, 8: 88200, 10: 96000,
            12: 176400, 14: 192000, 0x8b: 128000},
  };

  const bits = (v, lo, n) => (v >> lo) & ((1 << n) - 1);
  const key = (v, lo, n) => bits(v, lo, n).toString(2).padStart(n, "0");
  const field = (v, lo, table) => {
    const n = Object.keys(table)[0].length, k = key(v, lo, n);
    return k in table ? table[k] : `reserved (${k})`;
  };
  // 7-bit characters; some sources (e.g. the ATS-2) send odd parity in bit 7
  const ascii = b => {
    let s = "";
    for (const x of b) { const c = x & 0x7f; if (!c) break; s += c >= 0x20 && c < 0x7f ? String.fromCharCode(c) : "·"; }
    return s;
  };
  const le32 = (b, o) => (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0;

  function crcc(b) {
    let c = 0xff;
    for (let i = 0; i < 23; i++) {
      c ^= b[i];
      for (let k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xb8 : c >> 1;
    }
    return c;
  }

  const fromHex = h => Uint8Array.from((h || "").match(/../g) || [], x => parseInt(x, 16));
  const toHex = b => Array.from(b, x => x.toString(16).padStart(2, "0")).join("");
  const khz = hz => (hz / 1000).toLocaleString("en", {maximumFractionDigits: 3}) + " kHz";

  function decode(b) {
    if (!b || b.length < 24) return null;
    if (b.every(x => x === 0)) return {empty: true};
    const d = {professional: !!(b[0] & 1)};
    if (!d.professional) {
      const fs = T.conFs[b[3] & 0x8f];
      d.format = "consumer (IEC 60958-3)";
      d.audio = b[0] & 2 ? "non-PCM" : "linear PCM";
      d.fs = fs ? khz(fs) : "not indicated";
      if (!(b[0] & 2)) d.emphasis = {0: "none", 1: T.emphasis["011"]}[bits(b[0], 3, 3)] ?? `reserved (${key(b[0], 3, 3)})`;
      d.deemphasisRate = [32000, 44100, 48000].includes(fs);
      d.copyright = b[0] & 4 ? "not asserted" : "asserted";
      return d;
    }
    d.format = "professional (AES3)";
    d.audio = b[0] & 2 ? "non-PCM" : "linear PCM";
    d.emphasis = field(b[0], 2, T.emphasis);
    d.lock = b[0] & 0x20 ? "source unlocked" : "not indicated";
    const fs4 = T.fs4[key(b[4], 3, 4)];
    let fs = fs4 || T.fs0hz[key(b[0], 6, 2)] || null;
    if (fs && b[4] & 0x80) fs /= 1.001;
    d.fs = fs ? khz(fs) : "not indicated";
    // the SRC4392's automatic de-emphasis goes by byte 0, also with x 1/1.001 in byte 4
    d.deemphasisRate = !fs4 && key(b[0], 6, 2) in T.fs0hz;
    d.chmode = field(b[1], 0, T.chmode);
    d.userbits = field(b[1], 4, T.userbits);
    const aux = key(b[2], 0, 3), wl = key(b[2], 3, 3);
    const wlt = aux === "100" ? T.wl24 : T.wl20;
    d.aux = T.aux[aux] || `reserved (${aux})`;
    d.wordlength = wl in wlt ? (wlt[wl] ? `${wlt[wl]} bits` : "not indicated") : `reserved (${wl})`;
    d.align = field(b[2], 6, T.align);
    d.channel = b[3] & 0x80 ? `${bits(b[3], 0, 4) + 1} (multichannel mode ${bits(b[3], 4, 3)})`
                            : `${bits(b[3], 0, 7) + 1}`;
    d.dars = field(b[4], 0, T.dars);
    d.origin = ascii(b.slice(6, 10));
    d.dest = ascii(b.slice(10, 14));
    d.address = le32(b, 14);
    d.tod = le32(b, 18);
    d.crcc = b[23];
    d.crccOk = crcc(b) === b[23];
    return d;
  }

  // rows for display: [label, value, state] with state "", "warn" or "bad"
  function rows(d, fsHz) {
    if (!d) return [["", "—", ""]];
    if (d.empty) return [["Format", "all zero (nothing set or received)", "warn"]];
    if (!d.professional)
      return [["Format", d.format, "warn"], ["Data", d.audio, ""], ["Sampling freq.", d.fs, ""],
              ...(d.emphasis ? [["Emphasis", d.emphasis, ""]] : [])];
    const r = [
      ["Format", d.format, ""],
      ["Data", d.audio, d.audio === "linear PCM" ? "" : "warn"],
      ["Sampling freq.", d.fs, ""],
      ["Word length", `${d.wordlength} (${d.aux})`, ""],
      ["Channel mode", d.chmode, ""],
      ["Emphasis", d.emphasis, ""],
      ["User bits", d.userbits, ""],
    ];
    if (d.align !== "not indicated") r.push(["Alignment", d.align, ""]);
    if (d.dars !== "no") r.push(["Reference", d.dars, ""]);
    if (d.lock !== "not indicated") r.push(["Lock", d.lock, "warn"]);
    if (d.origin) r.push(["Origin", d.origin, ""]);
    if (d.dest) r.push(["Destination", d.dest, ""]);
    if (d.address || d.tod) {
      r.push(["Sample address", d.address.toLocaleString("en"), ""]);
      if (fsHz) {
        const t = d.tod / fsHz, h = Math.floor(t / 3600), m = Math.floor(t / 60) % 60, s = t % 60;
        r.push(["Time of day", `${String(h).padStart(2, "0")}:${String(m).padStart(2, "0")}:${s.toFixed(3).padStart(6, "0")}`, ""]);
      }
    }
    r.push(["CRCC", `0x${d.crcc.toString(16).padStart(2, "0").toUpperCase()} ${d.crccOk ? "ok" : "wrong"}`, d.crccOk ? "" : "bad"]);
    return r;
  }

  // professional default as the driver sets it (sampling frequency and word
  // length are entered by the driver)
  const proDefault = () => Uint8Array.from([0x05, 0x08, 0x2c, ...new Array(21).fill(0)]);

  // edit helpers: options for selects, and setting a field
  const options = name => Object.entries(T[name]);
  function setField(b, idx, lo, keystr) {
    const n = keystr.length, v = parseInt(keystr, 2), m = ((1 << n) - 1) << lo;
    b[idx] = (b[idx] & ~m) | (v << lo);
  }
  function setAscii(b, off, s) {
    for (let i = 0; i < 4; i++) b[off + i] = i < s.length ? s.charCodeAt(i) & 0x7f : 0;
  }

  return {decode, rows, crcc, fromHex, toHex, key, options, setField, setAscii, proDefault, ascii, EMPHASIS_50_15: T.emphasis["011"]};
})();
