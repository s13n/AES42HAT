# AES42HAT web interface

A browser interface for the card's ALSA controls: clock source and rates,
the transmitted channel status, per channel the input state (signal,
deviation, frequency lock, SRC bypass, capture path), the AES42 microphone
functions (phantom power and voltage, remote control mode, mode 2 sync) and
the received channel status decoded, and a raw table of all control
elements.

The transmitted channel status is a collapsed panel below the clock. Its top
row shows what is common to all channels, which share the transmit clock:
sampling frequency and word length, both kept by the driver. Below it, each
channel has its own set of editable fields (format, data, emphasis, channel
mode, user bits, alignment, reference, channel number, origin, destination)
and shows whether the CRCC, entered by the controller, is right. Normally
both subchannels of a channel are linked and get the same channel status;
with "subchannels linked" switched off, there are two fields side by side for
each value, left and right. Values that differ are highlighted, and Apply
writes both sides. Linking them again copies left to right. The
panel's title only reports what is unusual (separate subchannels, consumer
format, all zero, wrong CRCC).

The received channel status is shown once while both subchannels agree, else
for left and right.

"AES42 status and settings" opens a window with the status that an AES42 microphone sends
in the user bits (AES42 annex D): current state (limiting, overload, mute, gain
reduction), settings, features, type, serial number and versions. The button is
active while a signal with user data is received. The microphone sends most
pages only once a second, in a single block, so the window samples the user
data in quick succession (`/api/sample`) and keeps the latest block of each
page; pages not received for 6 s are dimmed.

The same window sets what the microphone supports remote commands for (AES42
annex A), according to the features it reports. Changes are sent at once. The
settings of the direct commands (preattenuation, pattern, low-cut, gain, peak
limiter, mute) and the sampling rate are reported back, so the window shows the
microphone's actual state and tells if a value wasn't taken. The others show
"not reported" until set, then the last value set in this browser window; it is
forgotten when the signal goes away. Settings that share a data byte with one
being set (e.g. compressor attack and recovery) are sent along: with their last
value, or their default if unknown. Reset and storing the settings in the
microphone ask for confirmation. "Reset" uses command 4 where supported, as the
CMD 42 (software 03.00) ignores the resets of command 0.

The Pi side (`aes42hat-web`, Python standard library, ALSA through ctypes on
libasound) only serves ALSA's raw view; the presentation is the browser's
(`static/`, plain HTML/CSS/JavaScript without external resources):

| Request | Answer |
|---|---|
| `GET /api/controls` | card info, all control elements: numid, name, index, type, count, range or enum texts, access flags, value |
| `GET /api/values[?numid=1,2]` | values of all or the given elements |
| `GET /api/sample?numid=1[&ms=1000]` | reads one element in quick succession for the given time (at most 3 s), returns the distinct values |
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
