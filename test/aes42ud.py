"""Decoding of AES42 microphone status data in the user bits (AES42-2019,
annex D).

The microphone sends 24-byte pages (byte values as in AES3: bit 0 first
transmitted, LSB). Byte 0 carries the page identifier; page 0 is sent
continuously, the other pages at least once per second, unless one is
requested by remote command. Page 1 has subpages, identified by byte 21
(meaning of bytes 13..20). A complete picture therefore needs a series of
blocks: Collector keeps the latest block of each page and subpage.

Value tables refer to annex A (tables A.3 ff.), as annex D does.
"""

PAGE_NAMES = {0: "status", 1: "identification", 2: "revision", 3: "reserved"}

# Table A.3 (bits 7..6 of page 0 byte 1)
PREATTENUATION = {0: "none", 1: "-6 dB", 2: "-12 dB", 3: "-18 dB"}
# Table A.5 (bits 1..0)
LOWCUT = {0: "off", 1: "40 Hz", 2: "80 Hz", 3: "160 Hz"}
# Table A.4 (bits 5..2)
PATTERN = {0: "manufacturer default", 1: "omni", 5: "sub-cardioid", 8: "cardioid",
           10: "supercardioid", 11: "hypercardioid", 15: "figure of eight"}
# Table D.13
BATTERY_TYPE = {0: "not indicated", 1: "primary cell", 2: "rechargeable", 3: "reserved"}
# Table D.14
FEC = {0: "0 %", 1: "20 %", 2: "40 %", 3: "60 %", 4: "80 %", 5: "100 %", 6: "overloaded",
       7: "reserved"}
CONCEALMENT = {0: "not in use", 1: "in use", 2: "reserved", 3: "reserved"}
# Table D.15, bit 0 first
FS_SUPPORTED = ["44.1", "48", "88.2", "96", "176.4", "192", "352.8", "384"]
# Table D.16
CALL_BUTTON = {0: "none", 1: "button 1", 2: "button 2", 3: "buttons 1 and 2"}
# Table D.25
COMPONENT = {0: "microphone model", 1: "microphone head", 2: "wireless transmitter",
             3: "wireless receiver", 4: "wireless channel number", 5: "wireless channel name"}
# Table A.11: commands addressable through the 5 extended address bits
COMMANDS = {0: "system command", 4: "page request / reset / ADC calibrate / test signal / light",
            5: "sampling frequency / dither and noise shaping", 6: "MS-XY select / balance width",
            7: "equalization curve", 8: "stereo / polarity", 9: "periodic transmission control",
            28: "peak limiter threshold", 29: "comp./lim. recovery / attack time",
            30: "comp./lim. side chain / ratio", 31: "comp./lim. enable / threshold",
            32: "light brightness", 33: "manufacturer-specific begin",
            34: "manufacturer-specific end"}

FEATURES_3 = ["EQ curve", "balance/width", "MS-XY", "peak limiter", "signal gain", "low-cut",
              "pattern", "preattenuation"]   # byte 3, bit 0 first (table D.9)
FEATURES_4 = ["mode 2 sync", "dither/noise shaping", None, None, "test signal", "ADC calibrate",
              "reset", "mute"]               # byte 4, bits 3..2 are the lights (table D.10)
FEATURES_5 = ["polarity", "comp./limiter", "stereo", "peak limiter threshold", None,
              "config status 3 feedback", "console mode (Schoeps)", "fast DPP remote data"]
# byte 5 (table D.11); bit 6 is reserved in AES42, Schoeps uses it to indicate
# console mode support


def page_of(block):
    return block[0] >> 6


def key_of(block):
    """Page, and for page 1 the subpage (device identification, byte 21)."""
    p = page_of(block)
    return (p, block[21]) if p == 1 else (p, None)


def _ascii(b):
    s = bytes(b).split(b"\0", 1)[0]
    return "".join(chr(c) if 0x20 <= c < 0x7F else f"\\x{c:02x}" for c in s)


def _bcd(b):
    hi, lo = b >> 4, b & 0x0F
    return hi * 10 + lo if hi < 10 and lo < 10 else None


def _bits_set(v, names):
    return [n for i, n in enumerate(names) if n and v & (1 << i)]


def _command_number(field):
    """Extended address bits 7..3 of the command byte (table A.10):
    0 = command 0, 1 = command 4, ... 31 = command 34."""
    return 0 if field == 0 else field + 3


def decode_common(b):
    """Byte 0 (table D.5) and byte 23 (table D.6), the same in every page."""
    d = {"page": page_of(b), "peak_limited": bool(b[0] & 0x20),
         "overload": bool(b[0] & 0x10), "muted": bool(b[0] & 0x08),
         "gain_reduction_db": b[23] * 0.25}
    if b[0] & 0x07:
        d["byte0_reserved"] = b[0] & 0x07
    return d


def decode_page0(b):
    d = {}
    d["preattenuation"] = PREATTENUATION[b[1] >> 6]
    pat = (b[1] >> 2) & 0x0F
    d["pattern"] = PATTERN.get(pat, f"directivity step {pat}")
    d["lowcut"] = LOWCUT[b[1] & 0x03]
    d["gain_db"] = b[2] >> 2
    # Table D.8 says 0 = on for bit 1, but refers to table A.7 (and the
    # status mirrors direct command 2), where 1 = enabled; A.7 is used here.
    d["peak_limiter"] = bool(b[2] & 0x02)
    d["mute"] = bool(b[2] & 0x01)
    lights = (b[4] >> 2) & 0x03
    feats = _bits_set(b[3], FEATURES_3) + _bits_set(b[4], FEATURES_4) + _bits_set(b[5], FEATURES_5)
    if lights:
        feats.append({1: "light 2", 2: "light 1", 3: "lights 1 and 2"}[lights])
    d["remote_features"] = feats
    if b[5] & 0x10:
        d["features_reserved"] = b[5] & 0x10
    d["wireless"] = {"low_battery": bool(b[6] & 0x80), "link_loss": bool(b[6] & 0x40),
                     "squelch": bool(b[6] & 0x20), "battery_type": BATTERY_TYPE[b[7] >> 6],
                     "battery_charge": (f"{100 - 10 * ((b[7] >> 2) & 0x0F)} %"
                                        if ((b[7] >> 2) & 0x0F) <= 10 else "reserved"),
                     "fec": FEC[b[8] >> 5], "concealment": CONCEALMENT[(b[8] >> 3) & 0x03]}
    d["fs_supported_khz"] = [f for i, f in enumerate(FS_SUPPORTED) if b[9] & (1 << i)]
    d["remote_off"] = bool(b[10] & 0x80)
    d["call_button"] = CALL_BUTTON[(b[10] >> 5) & 0x03]
    d["capsule_error"] = bool(b[11] & 0x01)
    if b[11] & 0xFE:
        d["error_reserved"] = b[11] & 0xFE
    d["reset_modes"] = [n for m, n in ((0x01, "AES42 default"), (0x02, "user defined")) if b[12] & m]
    # Mic configuration status 3 (tables D.20..D.22): echo of an extended command
    if b[21] & 0x01:
        d["config3"] = {"command": _command_number(b[21] >> 3), "ext_command": b[20], "data": b[22]}
    elif b[21] or b[22]:
        d["config3"] = {"command": _command_number(b[21] >> 3), "data": b[22]}
    return d


def decode_page1(b):
    comp = b[21]
    return {"manufacturer": _ascii(b[1:13]),
            "component": COMPONENT.get(comp, f"reserved ({comp})"),
            "device_info": _ascii(b[13:21])}


def decode_page2(b):
    def rev(i):
        a, c = _bcd(b[i]), _bcd(b[i + 1])
        return f"{a:02d}.{c:02d}" if a is not None and c is not None else f"invalid BCD {b[i]:02X} {b[i + 1]:02X}"
    digits = [_bcd(b[13 + i]) for i in range(3)]    # byte 13 is the least significant
    delay = (digits[0] + 100 * digits[1] + 10000 * digits[2]) if None not in digits else None
    return {"serial": _ascii(b[1:9]), "hardware": rev(9), "software": rev(11),
            "delay_samples": delay if delay is not None else f"invalid BCD {b[13]:02X} {b[14]:02X} {b[15]:02X}"}


def decode(block):
    """Decode one 24-byte page."""
    b = bytes(block)
    d = decode_common(b)
    p = d["page"]
    if p == 0:
        d.update(decode_page0(b))
    elif p == 1:
        d.update(decode_page1(b))
    elif p == 2:
        d.update(decode_page2(b))
    return d


class Collector:
    """Keeps the latest block of every page / subpage seen."""

    def __init__(self):
        self.blocks = {}
        self.count = 0

    def add(self, block):
        self.count += 1
        self.blocks[key_of(block)] = bytes(block)

    def keys(self):
        return sorted(self.blocks, key=lambda k: (k[0], -1 if k[1] is None else k[1]))


def _onoff(v):
    return "on" if v else "off"


def text(d):
    """Human readable lines for one decoded page."""
    p = d["page"]
    flags = [n for n in ("peak_limited", "overload", "muted") if d[n]]
    lines = [f"flags:            {', '.join(f.replace('_', ' ') for f in flags) or '-'}"
             + (f", gain reduction {d['gain_reduction_db']:g} dB" if d["gain_reduction_db"] else "")]
    if p == 0:
        w = d["wireless"]
        lines += [
            f"preattenuation:   {d['preattenuation']}",
            f"pattern:          {d['pattern']}",
            f"low-cut:          {d['lowcut']}",
            f"gain:             +{d['gain_db']} dB",
            f"peak limiter:     {_onoff(d['peak_limiter'])}",
            f"mute:             {_onoff(d['mute'])}",
            f"remote features:  {', '.join(d['remote_features']) or '-'}"
            + (f" (reserved bits 0x{d['features_reserved']:02X} set in byte 5)" if "features_reserved" in d else ""),
            f"sampling rates:   {', '.join(d['fs_supported_khz']) or '-'} kHz",
            f"reset modes:      {', '.join(d['reset_modes']) or '-'}",
            f"remote off:       {_onoff(d['remote_off'])}, call button: {d['call_button']}",
            f"capsule error:    {'YES' if d['capsule_error'] else 'no'}",
        ]
        if any((w["low_battery"], w["link_loss"], w["squelch"])) or w["battery_type"] != "not indicated":
            lines.append(f"wireless:         battery {w['battery_type']} {w['battery_charge']}"
                         + (", LOW" if w["low_battery"] else "")
                         + (", link loss" if w["link_loss"] else "")
                         + (", squelch" if w["squelch"] else "")
                         + f", FEC {w['fec']}, concealment {w['concealment']}")
        if "config3" in d:
            c = d["config3"]
            name = COMMANDS.get(c["command"], "reserved")
            lines.append(f"config status 3:  command {c['command']} ({name})"
                         + (f", ext. 0x{c['ext_command']:02X}" if "ext_command" in c else "")
                         + f", data 0x{c['data']:02X}")
    elif p == 1:
        lines += [f"manufacturer:     {d['manufacturer']}",
                  f"{d['component'] + ':':18}{d['device_info']}"]
    elif p == 2:
        lines += [f"serial number:    {d['serial']}",
                  f"hardware rev.:    {d['hardware']}",
                  f"software rev.:    {d['software']}",
                  f"delay:            {d['delay_samples']} samples"]
    return lines
