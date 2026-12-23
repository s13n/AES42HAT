// AES42 microphone status data in the user bits (AES42-2019, annex D):
// decoding of the 24-byte pages (bit 0 first transmitted), as test/aes42ud.py.
// Byte 0 carries the page number; page 1 has subpages, given by byte 21.
"use strict";

const AES42 = (() => {
  const PAGES = ["Status", "Identification", "Revision", "Reserved"];
  const PREATT = ["none", "−6 dB", "−12 dB", "−18 dB"];                          // table A.3
  const LOWCUT = ["off", "40 Hz", "80 Hz", "160 Hz"];                            // table A.5
  const PATTERN = {0: "manufacturer default", 1: "omni", 5: "sub-cardioid", 8: "cardioid",
                   10: "supercardioid", 11: "hypercardioid", 15: "figure of eight"};  // table A.4
  const BATTERY = ["not indicated", "primary cell", "rechargeable", "reserved"];  // table D.13
  const FEC = ["0 %", "20 %", "40 %", "60 %", "80 %", "100 %", "overloaded", "reserved"];  // table D.14
  const CONCEAL = ["not in use", "in use", "reserved", "reserved"];
  const RATES = ["44.1", "48", "88.2", "96", "176.4", "192", "352.8", "384"];     // table D.15
  const BUTTONS = ["none", "button 1", "button 2", "buttons 1 and 2"];            // table D.16
  const COMPONENT = ["Microphone model", "Microphone head", "Wireless transmitter", "Wireless receiver",
                     "Wireless channel no.", "Wireless channel name"];            // table D.25
  const FEAT3 = ["EQ curve", "balance/width", "MS-XY", "peak limiter", "signal gain", "low-cut",
                 "pattern", "preattenuation"];                                    // table D.9
  const FEAT4 = ["mode 2 sync", "dither/noise shaping", null, null, "test signal", "ADC calibration",
                 "reset", "mute"];                                                // table D.10
  const FEAT5 = ["polarity", "compressor/limiter", "stereo", "peak limiter threshold", null,
                 "config status 3", "console mode (SCHOEPS)", "fast DPP remote data"];  // table D.11, bit 6 SCHOEPS

  const set = (v, names) => names.filter((n, i) => n && v & (1 << i));
  const onoff = v => v ? "on" : "off";
  const bcd = b => (b >> 4) < 10 && (b & 15) < 10 ? (b >> 4) * 10 + (b & 15) : null;
  const text = b => {
    let s = "";
    for (const c of b) { if (!c) break; s += c >= 0x20 && c < 0x7f ? String.fromCharCode(c) : "·"; }
    return s.trim() || "—";
  };
  const revision = (a, b) => bcd(a) == null || bcd(b) == null ? "invalid"
    : [a, b].map(x => String(bcd(x)).padStart(2, "0")).join(".");
  // extended address bits (table A.10): 0 = command 0, 1 = command 4, ...
  const command = field => field ? field + 3 : 0;

  const pageOf = b => b[0] >> 6;
  const keyOf = b => pageOf(b) === 1 ? `1.${b[21]}` : String(pageOf(b));

  // flags sent with every page (tables D.5, D.6): [label, value, state]
  function common(b) {
    return [
      ["Peak limiting", b[0] & 0x20 ? "active" : "no", b[0] & 0x20 ? "warn" : ""],
      ["Overload", b[0] & 0x10 ? "yes" : "no", b[0] & 0x10 ? "bad" : ""],
      ["Muted", b[0] & 0x08 ? "yes" : "no", b[0] & 0x08 ? "warn" : ""],
      ["Gain reduction", `${b[23] * 0.25} dB`, ""],
    ];
  }

  function status(b) {
    const lights = b[4] >> 2 & 3;
    const feats = [...set(b[3], FEAT3), ...set(b[4], FEAT4), ...set(b[5], FEAT5)];
    if (lights) feats.push(["", "light 2", "light 1", "lights 1 and 2"][lights]);
    const r = [                   // the settings (bytes 1 and 2) are shown separately
      ["Capsule", b[11] & 1 ? "error" : "ok", b[11] & 1 ? "bad" : ""],
      ["Call button", BUTTONS[b[10] >> 5 & 3], ""],
      ["Remote off", onoff(b[10] & 0x80), ""],
      ["Sampling rates", set(b[9], RATES).join(", ") + " kHz", ""],
      ["Remote features", feats.join(", ") || "none", ""],
      ["Reset to", [b[12] & 1 && "AES42 default", b[12] & 2 && "user defined"].filter(Boolean).join(", ") || "not supported", ""],
    ];
    if (b[6] & 0xe0 || b[7] >> 6) {
      const c = b[7] >> 2 & 15;
      r.push(["Battery", `${BATTERY[b[7] >> 6]}, ${c <= 10 ? `${100 - 10 * c} %` : "reserved"}${b[6] & 0x80 ? ", low" : ""}`, b[6] & 0x80 ? "bad" : ""]);
      r.push(["Wireless link", [b[6] & 0x40 ? "lost" : "ok", b[6] & 0x20 && "squelch", `error correction ${FEC[b[8] >> 5]}`, `concealment ${CONCEAL[b[8] >> 3 & 3]}`].filter(Boolean).join(", "), b[6] & 0x40 ? "bad" : ""]);
    }
    if (b[21] || b[22])
      r.push(["Last command", `${command(b[21] >> 3)}, data 0x${b[22].toString(16).padStart(2, "0").toUpperCase()}`, ""]);
    return r;
  }

  const identification = b => [
    ["Manufacturer", text(b.slice(1, 13)), ""],
    [COMPONENT[b[21]] ?? `Component ${b[21]}`, text(b.slice(13, 21)), ""],
  ];

  function revisions(b) {
    const d = [13, 14, 15].map(i => bcd(b[i]));       // byte 13 is the least significant
    return [
      ["Serial number", text(b.slice(1, 9)), ""],
      ["Hardware", revision(b[9], b[10]), ""],
      ["Software", revision(b[11], b[12]), ""],
      ["Delay", d.includes(null) ? "invalid" : `${(d[0] + 100 * d[1] + 10000 * d[2]).toLocaleString("en")} samples`, ""],
    ];
  }

  const reserved = b => [["Data", Array.from(b, x => x.toString(16).padStart(2, "0")).join(" "), ""]];

  // --- remote commands (annex A) ---------------------------------------------
  // A setting is a field of `bits` bits from bit `lo` in the data byte of a
  // command, given by its command byte. has(b): supported according to the
  // status page b; report(b): data byte reported in the status page.
  const enumOf = names => names.map((t, i) => [i, t]);
  const OFFON = enumOf(["off", "on"]);
  const TIMES = ["50 ms", "0.1 s", "0.2 s", "0.5 s", "1 s", "2 s", "5 s"];
  const ATTACK = ["0 ms", "0.1 ms", "0.3 ms", "1 ms", "3 ms", "10 ms", "30 ms", "100 ms"];
  const auto = [1, 2, 3, 4, 5, 6, 7, 8].map(n => `auto ${n}`);
  const D1 = b => b[1], D2 = b => b[2];
  const SETTINGS = [
    {id: "preatt", label: "Preattenuation", cmd: 0x01, lo: 6, bits: 2, has: b => b[3] & 0x80, report: D1, options: enumOf(PREATT)},
    {id: "pattern", label: "Pattern", cmd: 0x01, lo: 2, bits: 4, has: b => b[3] & 0x40, report: D1,
     options: Array.from({length: 16}, (_, i) => [i, PATTERN[i] ?? `directivity step ${i}`])},
    {id: "lowcut", label: "Low-cut", cmd: 0x01, lo: 0, bits: 2, has: b => b[3] & 0x20, report: D1, options: enumOf(LOWCUT)},
    {id: "gain", label: "Gain", cmd: 0x02, lo: 2, bits: 6, has: b => b[3] & 0x10, report: D2, unit: "dB", min: 0, max: 63},
    {id: "limiter", label: "Peak limiter", cmd: 0x02, lo: 1, bits: 1, has: b => b[3] & 0x08, report: D2, options: OFFON},
    {id: "mute", label: "Mute", cmd: 0x02, lo: 0, bits: 1, has: b => b[4] & 0x80, report: D2, options: OFFON},
    {id: "fs", label: "Sampling rate", cmd: 0x10, lo: 4, bits: 3, has: b => set(b[9], RATES).length > 1, fromSignal: true,
     options: b => RATES.map((t, i) => [i, `${t} kHz`]).filter(([i]) => b[9] & (1 << i))},
    {id: "limthr", label: "Limiter threshold", cmd: 0xc8, lo: 0, bits: 4, has: b => b[5] & 0x08,
     options: Array.from({length: 16}, (_, i) => [i, `${i ? "−" + i : 0} dBFS`])},
    {id: "comp", label: "Compressor", cmd: 0xe0, lo: 7, bits: 1, has: b => b[5] & 0x02, options: OFFON},
    {id: "compthr", label: "– threshold", cmd: 0xe0, lo: 0, bits: 6, has: b => b[5] & 0x02,
     options: Array.from({length: 64}, (_, i) => [i, `${i ? "−" + i : 0} dBFS`])},
    {id: "ratio", label: "– ratio", cmd: 0xd8, lo: 0, bits: 3, has: b => b[5] & 0x02,
     options: enumOf(["1.2 : 1", "1.5 : 1", "2 : 1", "3 : 1", "4 : 1", "6 : 1", "8 : 1", "∞ : 1 (limiter)"])},
    {id: "sidechain", label: "– side chain", cmd: 0xd8, lo: 4, bits: 2, has: b => b[5] & 0x02,
     options: enumOf(["flat", "1 kHz high-pass", "2 kHz high-pass", "4 kHz high-pass"])},
    {id: "attack", label: "– attack", cmd: 0xd0, lo: 0, bits: 4, has: b => b[5] & 0x02, options: enumOf([...ATTACK, ...auto])},
    {id: "recovery", label: "– recovery", cmd: 0xd0, lo: 4, bits: 4, has: b => b[5] & 0x02,
     options: enumOf(["manufacturer default", ...TIMES, ...auto])},
    {id: "eq", label: "Equalizer curve", cmd: 0x20, lo: 0, bits: 8, has: b => b[3] & 0x01, min: 0, max: 255},
    {id: "msxy", label: "Stereo method", cmd: 0x18, lo: 7, bits: 1, has: b => b[3] & 0x04, options: enumOf(["XY", "MS"])},
    {id: "mono", label: "Stereo / mono", cmd: 0x28, lo: 1, bits: 1, has: b => b[5] & 0x04, options: enumOf(["stereo", "mono"])},
    {id: "polarity", label: "Polarity", cmd: 0x28, lo: 0, bits: 1, has: b => b[5] & 0x01, options: enumOf(["normal", "reversed"])},
    {id: "test", label: "Test signal", cmd: 0x08, lo: 2, bits: 2, has: b => b[4] & 0x10, options: enumOf(["off", "1", "2", "3"])},
    {id: "lights", label: "Lights", cmd: 0x08, lo: 0, bits: 2, has: b => b[4] & 0x0c,      // bit 3: light 1, bit 2: light 2
     options: b => enumOf(["off", "light 1", "light 2", "both"]).filter(([i]) => !(i & 1 && !(b[4] & 8)) && !(i & 2 && !(b[4] & 4)))},
  ];
  // Resets by command 4 (table A.14) and command 0 (table A.12). The CMD 42
  // (software 03.00) returns to its stored settings with the former, but ignores
  // both resets of command 0, although it lists them; storing works.
  const ACTIONS = [
    {label: "Reset", pair: [0x08, 0x20], has: b => b[4] & 0x40, resets: true,
     ask: "Reset the microphone to the settings it starts with?"},
    {label: "Reset", pair: [0x00, 0x01], has: b => b[12] & 2 && !(b[4] & 0x40), resets: true,
     ask: "Reset the microphone to its stored settings?"},
    {label: "AES42 defaults", pair: [0x00, 0x00], has: b => b[12] & 1, resets: true, done: b => !b[1] && !b[2],
     ask: "Reset all settings of the microphone to the AES42 defaults?"},
    {label: "Store settings", pair: [0x00, 0x02], has: b => b[12] & 2,
     ask: "Store the present settings in the microphone? It will start with them from now on; what is stored there now is lost."},
  ];
  const getField = (s, data) => data >> s.lo & ((1 << s.bits) - 1);
  const setField = (s, data, v) => (data & ~(((1 << s.bits) - 1) << s.lo) | v << s.lo) & 0xff;
  const optionsOf = (s, b) => typeof s.options === "function" ? s.options(b) : s.options;
  // the 8 bytes for the driver's control: up to 4 pairs of command and data byte
  const packet = pairs => pairs.flat().map(x => x.toString(16).padStart(2, "0")).join("").padEnd(16, "f");

  // SCHOEPS console mode supported (page 0)
  const hasConsole = b => !!(b[5] & 0x40);

  // mode 2 synchronization supported (page 0, table D.10)
  const hasSync = b => !!(b[4] & 0x01);

  // title and rows of a page, without the common flags
  function page(b) {
    const p = pageOf(b);
    return {title: PAGES[p], rows: [status, identification, revisions, reserved][p](b)};
  }

  return {pageOf, keyOf, common, page, SETTINGS, ACTIONS, getField, setField, optionsOf, packet, hasConsole, hasSync};
})();
