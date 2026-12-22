# AES42HAT web interface

A browser interface for the card's ALSA controls: clock source and rates,
per channel the input state (signal, deviation, frequency lock, SRC bypass,
capture path), the AES42 microphone functions (phantom power and voltage,
remote control mode, mode 2 sync), the received and transmitted channel
status decoded, editing of the transmitted channel status, and a raw table
of all control elements.

The Pi side (`aes42hat-web`, Python standard library, ALSA through ctypes on
libasound) only serves ALSA's raw view; the presentation is the browser's
(`static/`, plain HTML/CSS/JavaScript without external resources):

| Request | Answer |
|---|---|
| `GET /api/controls` | card info, all control elements: numid, name, index, type, count, range or enum texts, access flags, value |
| `GET /api/values[?numid=1,2]` | values of all or the given elements |
| `PUT /api/controls/NUMID` with `{"value": ...}` | writes, returns the value read back |
| `GET /api/events` | server-sent events: `value` {numid, value} on ALSA change notifications, `reload` when elements change, `card` {present} |

Values: BOOLEAN list of true/false, INTEGER list of numbers, ENUMERATED list
of item numbers, BYTES and IEC958 hex strings (IEC958: the 24 channel status
bytes, ALSA bit order). Volatile elements (deviation, voltage, signal,
received channel status, rates) send no notifications; the browser polls
them once a second, and the channel status defaults, which the driver and
the controller change without notification.

Units and meanings known to the browser: deviation in 0.01 ppm (-32768: no
signal), phantom voltage in 0.1 V (checked against 10 V ± 0.5 V while phantom
power is on), rates as enum texts, channel status per AES3-2-2009 (as
`test/aes3cs.py`). Controls the page doesn't know appear in the raw table.

## Running

    ./aes42hat-web [--card AES42HAT] [--bind 0.0.0.0] [--port 8042] [--read-only] [-v]

then http://<Pi>:8042/. Needs access to `/dev/snd/controlC*` (group `audio`).

As a service: `sudo make install`, then `sudo systemctl enable --now
aes42hat-web` (runs as a dynamic user in group `audio`).

There is no authentication: whoever reaches the port can switch phantom
power and change the clocking. By default the server listens on all
interfaces; use `--bind 127.0.0.1` (and an SSH tunnel) or `--read-only`
where that matters.
