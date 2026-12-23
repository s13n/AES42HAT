"""Decoding of AES3 channel status blocks (AES3-2-2009, clause 5).

A block is 24 bytes; byte values follow AES3: bit 0 is the first bit
transmitted and the least significant bit of numerical values. Note that the
SRC4392 buffers hold each byte bit-reversed (data sheet, tables 5..8), see
from_src4392().

Only the professional format (byte 0 bit 0 = 1) is decoded; for the consumer
format (IEC 60958-3) just that fact is reported.
"""

def reverse_bits(b):
    """Convert between SRC4392 buffer bytes and AES3 byte values."""
    return int(f"{b:08b}"[::-1], 2)


def from_src4392(buf):
    return bytes(reverse_bits(b) for b in buf)


def to_src4392(buf):
    return bytes(reverse_bits(b) for b in buf)


def crcc(block):
    """CRCC over bytes 0..22: G(x) = x^8 + x^4 + x^3 + x^2 + 1, initial state
    all ones, LSB first (AES3-2, 5.5.11 and annex C)."""
    c = 0xFF
    for b in block[:23]:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xB8 if c & 1 else c >> 1
    return c


def _bits(v, lo, n):
    return (v >> lo) & ((1 << n) - 1)


# Tables: field state (bits highest..lowest, as written in AES3-2) -> meaning
EMPHASIS = {"000": "not indicated", "001": "none", "011": "50/15 us",
            "111": "ITU-T J.17"}
FS0 = {"00": "not indicated", "10": "48 kHz", "01": "44.1 kHz", "11": "32 kHz"}
CHMODE = {"0000": "not indicated (two-channel)", "1000": "two-channel",
          "0100": "single-channel (mono)", "1100": "primary/secondary, subframe 1 primary",
          "0010": "stereo, channel 1 left", "1010": "user defined", "0110": "user defined",
          "1110": "single channel double sampling frequency",
          "0001": "single channel double sampling frequency, stereo left",
          "1001": "single channel double sampling frequency, stereo right",
          "1111": "multichannel"}
USERBITS = {"0000": "no user information", "1000": "192-bit block, user defined (e.g. AES42)",
            "0100": "AES18", "1100": "user defined", "0010": "IEC 60958-3 general format",
            "1010": "192-bit block, AES52", "0110": "IEC 62537"}
AUX = {"000": "max. 20 bits, aux use not defined", "100": "max. 24 bits",
       "010": "max. 20 bits, aux carries coordination signal", "110": "user defined"}
WL24 = {"000": None, "100": 23, "010": 22, "110": 21, "001": 20, "101": 24}
WL20 = {"000": None, "100": 19, "010": 18, "110": 17, "001": 16, "101": 20}
ALIGN = {"00": "not indicated", "10": "SMPTE RP155 (-20 dB)", "01": "EBU R68 (-18.06 dB)",
         "11": "reserved"}
MCMODE = {"000": "mode 0", "001": "mode 1", "010": "mode 2", "011": "mode 3",
          "111": "user defined"}
DARS = {"00": "no", "10": "grade 1", "01": "grade 2", "11": "reserved"}
FS4 = {"0000": None, "0001": 24000, "0010": 96000, "0011": 192000, "0100": 384000,
       "1001": 22050, "1010": 88200, "1011": 176400, "1100": 352800,
       "1000": "reserved for vectoring", "1111": "user defined"}
FS0_HZ = {"10": 48000, "01": 44100, "11": 32000}


def _field(v, lo, table):
    # the table keys are written highest bit first, which is the natural
    # binary representation of the field value
    n = len(next(iter(table)))
    key = format(_bits(v, lo, n), f"0{n}b")
    return table.get(key, f"reserved ({key})")


def _ascii(b):
    # 7-bit characters; some sources (e.g. the ATS-2) send odd parity in bit 7
    s = bytes(c & 0x7F for c in b).split(b"\0", 1)[0]
    return "".join(chr(c) if 0x20 <= c < 0x7F else f"\\x{c:02x}" for c in s)


def decode(block):
    """Decode a 24-byte channel status block into a dict."""
    b = bytes(block)
    if not any(b):
        return {"professional": False, "empty": True,
                "format": "no data (all zero; no signal received?)"}
    d = {"professional": bool(b[0] & 1)}
    if not d["professional"]:
        d["format"] = "consumer (IEC 60958-3), not decoded"
        return d
    d["audio"] = "non-PCM" if b[0] & 2 else "linear PCM"
    d["emphasis"] = _field(b[0], 2, EMPHASIS)
    d["lock"] = "source unlocked" if b[0] & 0x20 else "not indicated"
    d["fs_byte0"] = _field(b[0], 6, FS0)
    d["channel_mode"] = _field(b[1], 0, CHMODE)
    d["user_bits"] = _field(b[1], 4, USERBITS)
    aux = format(_bits(b[2], 0, 3), "03b")
    d["aux_bits"] = AUX.get(aux, f"reserved ({aux})")
    wl = format(_bits(b[2], 3, 3), "03b")
    table = WL24 if aux == "100" else WL20
    d["word_length"] = (table[wl] if wl in table else f"reserved ({wl})") or "not indicated"
    d["alignment"] = _field(b[2], 6, ALIGN)
    if b[3] & 0x80:
        d["multichannel"] = _field(b[3], 4, MCMODE)
        d["channel_number"] = _bits(b[3], 0, 4) + 1
    else:
        d["multichannel"] = "undefined"
        d["channel_number"] = _bits(b[3], 0, 7) + 1
    d["dars"] = _field(b[4], 0, DARS)
    d["hidden_info"] = bool(b[4] & 4)
    fs4 = FS4.get(format(_bits(b[4], 3, 4), "04b"), "reserved")
    d["fs_byte4"] = fs4 if fs4 is not None else "not indicated"
    d["fs_scaling_1001"] = bool(b[4] & 0x80)
    d["origin"] = _ascii(b[6:10])
    d["destination"] = _ascii(b[10:14])
    d["local_sample_address"] = int.from_bytes(b[14:18], "little")
    d["time_of_day_samples"] = int.from_bytes(b[18:22], "little")
    if b[5]:
        d["byte5_reserved"] = b[5]
    if b[22]:
        d["byte22_reserved"] = b[22]
    d["crcc"] = b[23]
    d["crcc_ok"] = crcc(b) == b[23]
    fs = fs4 if isinstance(fs4, int) else FS0_HZ.get(format(_bits(b[0], 6, 2), "02b"))
    if fs and d["fs_scaling_1001"]:
        fs = fs / 1.001
    d["fs"] = fs
    return d


def _tod(samples, fs):
    t = samples / fs
    h, r = divmod(t, 3600)
    m, s = divmod(r, 60)
    return f"{int(h):02d}:{int(m):02d}:{s:06.3f}"


def text(d, tx=False):
    """Human readable lines for a decoded block. With tx, the block is
    transmit data, whose CRCC the controller enters (firmware 7); before,
    nothing did."""
    if not d["professional"]:
        return [f"format:        {d['format']}"]
    fs = d["fs"]
    lines = [
        f"format:        professional, {d['audio']}",
        f"sampling freq: {fs / 1000:g} kHz" if fs else "sampling freq: not indicated",
        f"  byte 0:      {d['fs_byte0']}",
        f"  byte 4:      {d['fs_byte4'] if isinstance(d['fs_byte4'], str) else str(d['fs_byte4'] / 1000) + ' kHz'}"
        + (", x 1/1.001" if d["fs_scaling_1001"] else ""),
        f"word length:   {d['word_length']}" + ("" if isinstance(d["word_length"], str) else " bits")
        + f" ({d['aux_bits']})",
        f"channel mode:  {d['channel_mode']}",
        f"channel:       {d['channel_number']} (multichannel {d['multichannel']})",
        f"user bits:     {d['user_bits']}",
        f"emphasis:      {d['emphasis']}",
        f"lock:          {d['lock']}",
        f"alignment:     {d['alignment']}",
        f"reference:     {d['dars']}" + (", hidden information in LSBs" if d["hidden_info"] else ""),
        f"origin:        '{d['origin']}'",
        f"destination:   '{d['destination']}'",
        f"local address: {d['local_sample_address']}",
        f"time of day:   {d['time_of_day_samples']}"
        + (f" ({_tod(d['time_of_day_samples'], fs)})" if fs else ""),
    ]
    for k in ("byte5_reserved", "byte22_reserved"):
        if k in d:
            lines.append(f"{k.replace('_', ' ')}: 0x{d[k]:02X} (should be 0)")
    lines.append(f"CRCC:          0x{d['crcc']:02X} " + ("ok" if d["crcc_ok"] else "ERROR")
                 + (" (entered by the controller from firmware 7)" if tx and not d["crcc_ok"] else ""))
    return lines
