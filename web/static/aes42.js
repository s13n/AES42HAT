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
    const pat = b[1] >> 2 & 15, lights = b[4] >> 2 & 3;
    const feats = [...set(b[3], FEAT3), ...set(b[4], FEAT4), ...set(b[5], FEAT5)];
    if (lights) feats.push(["", "light 2", "light 1", "lights 1 and 2"][lights]);
    const r = [
      ["Preattenuation", PREATT[b[1] >> 6], ""],
      ["Pattern", PATTERN[pat] ?? `directivity step ${pat}`, ""],
      ["Low-cut", LOWCUT[b[1] & 3], ""],
      ["Gain", `+${b[2] >> 2} dB`, ""],
      ["Peak limiter", onoff(b[2] & 2), ""],
      ["Mute", onoff(b[2] & 1), ""],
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

  // title and rows of a page, without the common flags
  function page(b) {
    const p = pageOf(b);
    return {title: PAGES[p], rows: [status, identification, revisions, reserved][p](b)};
  }

  return {pageOf, keyOf, common, page};
})();
