# AES42HAT web interface

A browser interface for the card's ALSA controls: clock source and rates,
the transmitted channel status, per channel the input state (signal,
deviation, frequency lock, SRC bypass, capture path), the loopbacks, the AES42 microphone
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

The driver refuses to change the clock source while an audio stream is open.
The page then tells which program has the card open and how to release it;
PipeWire keeps it open even when nothing is playing.

The collapsed panel "Sample rate converter" holds the functions of the
SRC4392's converter: volume (left and right, linked or not), soft mute, de-emphasis, word
length, filter delay, and the input's rate as the converter measures it. It is
only available with "Capture path" = SRC. Auto and Transparent ask for the unprocessed input;
the driver then keeps these functions neutral, bypassed or not, and applies the
settings again with SRC. They need firmware 13 and its driver.

If the input's channel status indicates a pre-emphasis, the title of "Received
channel status" warns, or tells that the converter removes it. The latter is
derived from the settings, not measured.

"Capture path" = Transparent always bypasses the converter. If the input has a signal
but no frequency lock, "SRC bypassed" warns of slips.

"Signal" is the one indicator for the state of an input: green for a good signal that the
card can synchronize to and measures the phase of, or one at another sampling rate
if that is fine (see below); red with "no sync possible" if the
receiver loses lock or no block without parity or coding errors gets through; amber for
anything else, which may be usable: occasional errors, invalid samples, slips, or another
sampling rate than the card's where it matters. The problem is named beside it, and errors that are over stay noted
below with their time. While no good block gets through, the received channel status is
marked as the last good one, and "Mic sync" isn't offered. A wrong CRCC doesn't count
here; it is shown with the channel status. The errors need firmware 14 and a driver with
the control `AES x Receive Errors`.

Another sampling rate is fine with "Capture path" = SRC, as the converter handles it, unless
something needs the input to be synchronous: "Mic sync" is on, the input is the card's
clock source, or the output sends the receiver output. "Signal" then shows green with the rate.
With Auto and Transparent it stays amber.

"Mute automatically" mutes the received signal without lock, on data instead of audio, or on
invalid samples; "Signal" then says "(muted)" with the reason. "non-audio" is also shown
without the mute. This needs firmware 16 and a driver with the controls `AES x
Auto-Mute ... Switch`; see "Automatic mute" in the driver's README.

Input and output of each channel have a mute, which acts at once and, for the input,
in every capture path. The converter's soft mute is a separate switch among its
functions, as it behaves differently: it fades. The input's records silence, the
output's transmits silence with the channel status and user data unchanged; it
doesn't reach a line input that is passed on ("Output sends"), which the page
points out. They need firmware 12 and a driver with the controls `AES x Capture
Switch` and `AES x Playback Switch`, which are off when muted.

Tooltips explain what isn't obvious from the name of a value or control.

Each channel has two loopbacks. "Output sends" chooses what the output
transmits: the playback stream (no loopback), or the channel's input, taken
after the SRC, after the receiver (clean only if the input is synchronous) or
straight from the line input. The line input is passed on as it is, so the
settings of the transmitted channel status have no effect on it. "Capture
playback" (internal loopback) records the channel's own playback signal instead of its
input. Both can be switched while audio is running. They need a driver with the
controls `AES x Transmit Source` and `AES x Internal Loopback Switch`.

"Mic sync" is only offered if the microphone advertises mode 2 synchronization
in its AES42 status and runs at the card's sampling rate, as it can't be
synchronized otherwise. The rate doesn't fit if the one in the received channel
status differs from `Sample Rate`, or if the deviation is at the limit of its
range (±327.67 ppm) or invalid despite a signal. The switch is then disabled,
also while there is no signal or no status yet, and the reason is shown next to
it. If synchronization is on already, it can still be switched off, with an amber
warning if it can't work; the page doesn't switch it off by itself, as the card's
rate can change with every stream.

"Remote control" doesn't offer mode 3: no microphone advertises it yet, and the
controller's firmware doesn't support it. If it was set by other means, it is
shown and can be left.

The received channel status and the AES42 status and settings are collapsed
panels in each channel. The channel status is shown once while both subchannels
agree, else for left and right; the title only reports what is unusual (no
signal, consumer format, wrong CRCC, emphasis, subchannels differ).

"AES42 status and settings" shows the status that an AES42 microphone sends
in the user bits (AES42 annex D): current state (limiting, overload, mute, gain
reduction), settings, features, type, serial number and versions. The
microphone sends most pages only once a second, in a single block, so the page
samples the user data in quick succession (`/api/sample`) and keeps the latest
block of each page; pages not received for 6 s are dimmed. While the panel is
collapsed, it only samples until it has the status page, which tells what the
microphone supports.

The same panel sets what the microphone supports remote commands for (AES42
annex A), according to the features it reports. Changes are sent at once. The
settings of the direct commands (preattenuation, pattern, low-cut, gain, peak
limiter, mute) and the sampling rate are reported back, so the panel shows the
microphone's actual state and tells if a value wasn't taken. The others show
"not reported" (switches: middle position) until set, then the last value set in this browser window; it is
forgotten when the signal goes away. Settings that share a data byte with one
being set (e.g. compressor attack and recovery) are sent along: with their last
value, or their default if unknown. Reset and storing the settings in the
microphone ask for confirmation. "Reset" uses command 4 where supported, as the
CMD 42 (software 03.00) ignores the resets of command 0.

If the microphone reports support for the SCHOEPS console mode, "Console …" in
that panel opens its console in a browser window of its own, a terminal
(`static/console.html`). It needs phantom power and remote control mode 2.
Copy with Ctrl+C (with text selected), Ctrl+Shift+C or the context menu; paste
with Ctrl+V or the context menu. Without a selection, Ctrl+C only stops text
still being sent: the characters ^C and ^\ are never passed to the microphone.
The microphone takes about 31 characters per second, so longer text takes a
while; the title bar shows what is left, and "Stop" drops it. There is one
console at a time, because the controller has one path for it; a second window
can take it over. Closing the window ends console mode.

The Pi side (`aes42hat-web`, Python standard library, ALSA through ctypes on
libasound) only serves ALSA's raw view; the presentation is the browser's
(`static/`, plain HTML/CSS/JavaScript; nothing is loaded from elsewhere). The
terminal is xterm.js 5.5.0 with addon-fit 0.10.0 (MIT license, `static/xterm/`,
from the npm packages, without the source map references):

| Request | Answer |
|---|---|
| `GET /api/controls` | card info, all control elements: numid, name, index, type, count, range or enum texts, access flags, value |
| `GET /api/values[?numid=1,2]` | values of all or the given elements |
| `GET /api/sample?numid=1[&ms=1000]` | reads one element in quick succession for the given time (at most 3 s), returns the distinct values |
| `PUT /api/controls/NUMID` with `{"value": ...}` | writes, returns the value read back; if busy (409), `streams` lists the open PCM streams and the programs using them |
| `PUT /api/console` with `{"channel": 0, "takeover": false}` | opens the microphone's console; the answer stays open, one JSON object per line: `session` first, then `data` (base64), `pending` (bytes waiting), `closed` (reason); ends when the request is closed |
| `PUT /api/console/input` with `{"session": ..., "data": base64, "clear": false}` | sends to the microphone; `clear` first drops what is waiting |
| `GET /api/events` | server-sent events: `value` {numid, value} on ALSA change notifications, `reload` when elements change, `card` {present} |

Values: BOOLEAN list of true/false, INTEGER list of numbers, ENUMERATED list
of item numbers, BYTES and IEC958 hex strings (IEC958: the 24 channel status
bytes, ALSA bit order). Volatile elements (deviation, voltage, signal,
received channel status, rates) send no notifications; the browser polls
them once a second, and the channel status defaults, which the driver and
the controller change without notification.

Units and meanings known to the browser: deviation in 0.01 ppm (-32768: no
signal; the channel panels show the average of the last 10 polls, the raw table
single values), phantom voltage in 0.1 V (checked against 10 V ± 0.5 V while phantom
power is on), rates as enum texts, channel status per AES3-2-2009 (as
`test/aes3cs.py`). Controls the page doesn't know appear in the raw table.

## Running

    ./aes42hat-web [--card AES42HAT] [--bind 0.0.0.0] [--port 8042] [--read-only] [-v]

then http://<Pi>:8042/. Needs access to `/dev/snd/controlC*` (group `audio`),
and for the console to `/dev/ttyAMA0` (group `dialout`, option `--tty`).

As a service: `sudo make install`, then `sudo systemctl enable --now
aes42hat-web` (runs as a dynamic user in groups `audio` and `dialout`).

There is no authentication: whoever reaches the port can switch phantom
power, change the clocking and, through the console, delete files in the
microphone or format its file system. By default the server listens on all
interfaces; use `--bind 127.0.0.1` (and an SSH tunnel) or `--read-only`
where that matters.
