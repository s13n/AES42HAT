# AES42HAT Linux driver

ASoC codec driver for the AES42HAT octal/microphone variants on the Raspberry
Pi 5 / CM5: one ALSA card `AES42HAT` with a single PCM device
`hw:AES42HAT,0` (2..8 channels in and out, S16/S24/S32), clocking set up
through mixer controls, plus the user space servo `aes42hat-ptpd` for
locking the card to PTP or to an AES input.

| File | Content |
|------|---------|
| `snd-soc-aes42hat.c` | the driver (I2C client of the control processor at 0x74, CS2000 at 0x4f) |
| `aes42hat-ptpd`, `aes42hat-ptpd.service` | servo daemon for PTP and AES sources, and its systemd unit |
| `ptppp-start`, `ptppp.service` | start script and systemd unit for the PTP++ daemon, incl. the MAC timestamping setting |
| `../dts/AES42HAT.dtso` | device tree overlay: I2S1 as clock consumer, the driver, simple-audio-card |

The driver needs firmware version 5 or later on the control processor
(`fw/`). Its register interface is described in `fw/Readme.md`, "Address
0x74 (Board control)".

## Build and install

Kernel headers of the running kernel are needed (`linux-headers-$(uname -r)`).

```
make -C dts && sudo make -C dts install      # overlay, see dts/Makefile for the paths
make -C drv && sudo make -C drv install      # module into /lib/modules/<version>/updates
```

`config.txt` needs `dtoverlay=AES42HAT`. The module is built out of tree, so it
has to be rebuilt after a kernel update (no DKMS package yet). The overlay is
installed into `/etc/flash-kernel/dtbs/overlays` on Ubuntu, so it survives
kernel updates.

The overlay binds the driver with the compatible `ypsiphon,aes42hat` and
gives it:

- `reset-gpios` (GPIO12, active low): the control processor's reset, released
  at probe. While the driver holds it, ISP flashing through the UART needs the
  driver unbound first; SWD flashing is unaffected.
- `wien-gpios` (GPIO5, active low): enables the word clock input.
- `clocks`: `gpclk` (GPCLK2, drives RCLK for the PTP clock source if MCLK comes
  from the CS2000), and `mclk`, `mclk-i2s`, `mclk-pll` (GPCLK0, its parent
  `clk_i2s`, the VCO of the audio PLL) for MCLK from the Pi, see "Master clock".
- the pin states `rclk-in`, `rclk-gpclk` and `mclk-gpclk`, each for both GPIO6
  (RCLK) and GPIO4 (MCLK). They have their own names because ASoC selects a
  codec's `default` state whenever a stream opens.

## Sampling rates

The SRC4392 allows 32..216 kHz. The RP1 I2S driver offers only the standard
rates, so ALSA offers 32 .. 192 kHz. They are taken as nominal rates: the
actual rate follows the clock source, and the transmitted channel status
carries the nominal one. MCLK is 512, 256 or 128 times the rate (single,
double, quad speed); capture and playback always run at the same rate.

## Mixer controls

| Control | Function |
|---------|----------|
| `Clock Source` | `Internal`, `AES A`..`AES D`, `Word Clock`, `PTP`; can't change while a stream is open |
| `External Rate` | nominal rate of an AES or word clock source (`none` for Internal and PTP); streams open only at this rate (read only) |
| `Sample Rate` | nominal rate in effect (read only) |
| `Master Clock` | what drives MCLK: `Host` (the Pi's audio PLL) or `CS2000`, see "Master clock" (read only) |
| `Clock Locked` | the CS2000, or with `Master Clock` = `Host` the servo, is locked to the clock source; off in holdover, always on with `Host` and `Internal` or `PTP` (read only) |
| `AES x Phantom Power Switch` | AES42 phantom power of channel x; off after boot, see `AES x Phantom Restore Switch` |
| `AES x Phantom Restore Switch` | `alsactl` may restore phantom power of channel x at boot (default off), see "Phantom power at boot" |
| `AES x Remote Mode` | `Mode 2` / `Mode 3` remote control |
| `AES x Mic Sync Switch` | mode 2 synchronization of the microphone |
| `AES x Signal` | blocks are received, with or without errors (read only) |
| `AES x Receive Errors` | 5 counts since the driver was loaded: parity errors, coding errors, losses of receiver lock, invalid samples (validity bit), slips (firmware 14, read only, change notification); see "Receive errors" |
| `AES x Deviation` | received rate against the transmitted one, 0.01 ppm; -32768: no signal, or only blocks with errors (read only) |
| `AES x Phantom Voltage` | 0.1 V; reading it clears the channel's phantom fault service request |
| `AES x User Data` | user bits of the latest block received, 24 bytes of the left and 24 of the right subchannel; AES42 microphones send their status there in several pages, one per block (read only) |
| `AES x Remote Command` | sends up to 4 AES42 remote commands once: 8 bytes, pairs of command and data byte (AES42 annex A), unused pairs `0xff 0xff`; needs phantom power and `Mode 2`. Write only, so `alsactl` doesn't save and repeat them |
| `AES x Transmit Source` | what the output of channel x sends: `Playback` (default), or its own input as external loopback, taken at the `SRC Output`, the `Receiver Output` (clean only if the input is synchronous) or the `Line Input` (the received signal passed on as it is, with its own clock and channel status) |
| `AES x Internal Loopback Switch` | channel x captures its own playback signal instead of the input (default off); takes precedence over `AES x Capture Path` |
| `AES x Capture Switch` | off mutes the input: channel x records silence at once, whatever the capture path, also with the internal loopback (firmware 12) |
| `AES x Auto-Mute No Lock Switch`, `AES x Auto-Mute Non-Audio Switch`, `AES x Auto-Mute Invalid Switch` | mute the received signal while the receiver isn't locked (default on), while it carries data instead of audio (default on), while samples are marked as invalid (default off); see "Automatic mute" (firmware 16) |
| `AES x Auto-Muted` | whether it is muted at the moment: 4 values, for no lock, non-audio, invalid samples, and no channel status received yet (read only, change notification) |
| `AES x Playback Switch` | off mutes the output: silence is transmitted, channel status and user data go on; no effect while `AES x Transmit Source` is `Line Input` (firmware 12) |
| `Console Channel` | `Off`, `AES A`..`AES D`: the microphone whose console (SCHOEPS console mode) is on the UART (`/dev/ttyAMA0`); `Off` ends console mode |
| `IEC958 Capture Default` / `IEC958 Playback Default`, index 0..3 | received / transmitted channel status of A..D, see "Transmitted channel status" |
| `IEC958 Right Capture Default` / `IEC958 Right Playback Default`, index 0..3 | the same for the right subchannel |
| `IEC958 Subchannel Link Playback Switch`, index 0..3 | transmit the same channel status on both subchannels (default on) |
| `AES x Capture Path` | `SRC` (default): the input always through the SRC4392's sample rate converter; `Auto`: directly from the receiver while the input is synchronous; `Transparent`: always directly from the receiver, with slips while the input isn't synchronous (firmware 6) |
| `AES x SRC Capture Volume` | output level of the sample rate converter, left and right, 0..255 = -127.5..0 dB (firmware 13); see "SRC processing" |
| `AES x SRC Capture Switch` | off mutes the output of the sample rate converter softly: the level ramps down to silence, and back up to the volume set (firmware 13) |
| `AES x De-Emphasis` | of 50/15 µs pre-emphasis: `Off`, `Automatic` (by the received channel status), or fixed for an input at `32 kHz`, `44.1 kHz` or `48 kHz` |
| `AES x SRC Word Length` | output word length of the converter, `24 bit` .. `16 bit`, dithered |
| `AES x SRC Filter Delay` | samples pre-buffered by the converter, `64 samples` .. `8 samples` |
| `AES x SRC Input Rate` | rate of the input in Hz as the converter measures it, in steps of 1/2048 of `Sample Rate`; 0: no signal (read only) |
| `AES x Frequency Lock` | the input is synchronous to the local clock (read only, change notification) |
| `AES x SRC Bypass` | the SRC is bypassed (read only, change notification) |

`External Rate` and `Sample Rate` are enums with the unit in the text (`none`,
`32 kHz` ..
`192 kHz`, `other`), so that generic mixers show text rather than a slider
(until 2026-12-22 integers in Hz). `aes42hat-ptpd` reads `Sample Rate` and
understands both forms; an older `aes42hat-ptpd` must not run with the
current driver: it takes the item number for the rate and detunes the host
clock.

`Clock Source` can't change while a stream is open, so as not to disturb the
audio (`EBUSY`). PipeWire keeps the card open even when nothing is playing;
`systemctl --user stop wireplumber` releases it (and interrupts all audio),
the same with `start` brings it back.

`alsactl store` keeps the settings, including the loopbacks, and they are
restored at boot, except for phantom power.

### Phantom power at boot

The inputs also take ordinary AES3 signals, and an AES3 output without a
transformer may not tolerate the 10 V. As something else may be connected by
then, phantom power stays off after boot, even if `alsactl` has saved it as on. For a
fixed installation, switch `AES x Phantom Restore Switch` on: phantom power of
that channel is then restored to its saved state. `alsactl` saves the setting at
shutdown; if the power may simply be cut, run `sudo alsactl store` once.

The driver recognizes the restore by the process name `alsactl`, so an
`alsactl restore` by hand doesn't switch phantom power on either. Reloading the
module doesn't reset the controller: phantom power stays as it was.

## Transmitted channel status

The controller leaves the transmitted channel status at zero (consumer
format, nothing indicated); the driver sets it, so the signal shows whether
the driver is in control:

- At probe: AES3 professional format, linear PCM, no emphasis, two-channel
  mode, 24 bits; everything else not indicated.
- The driver keeps the sampling frequency up to date with the rate in effect
  (`hw_params`, clock source): 32, 44.1, 48 kHz in byte 0, 88.2, 96, 176.4,
  192 kHz in byte 4 (64 and 128 kHz: not indicated), and the word length
  (byte 2) with the sample width of the playback stream: 16 bits as 16 of
  20, 20 bits as 20 of 20, 24 and 32 bits as 24 of 24. In consumer format
  (byte 0 bit 0 clear) it keeps the sampling frequency in byte 3 instead.
- `IEC958 Playback Default` sets the other fields (e.g. `iecset -c
  AES42HAT -n 1 ...`); a sampling frequency or word length written there is
  replaced by the driver's. `IEC958 Playback Con Mask` and `Pro Mask`
  (read only) show which bits it sets.
- Subchannels: while `IEC958 Subchannel Link Playback Switch` is on (the
  default), `IEC958 Playback Default` sets both subchannels. Switched off,
  it sets the left one, and `IEC958 Right Playback Default` the right one,
  which starts as a copy of the left. While linked, the right control shows
  the left value and accepts only that (so `alsactl restore` passes;
  anything else is refused with EPERM); switching the link on again copies
  left to right. The link control comes before the right one, so `alsactl`
  restores it first. `IEC958 Right Capture Default` is the received channel
  status of the right subchannel. All with index 0..3 for A..D.
- The word length codes follow AES3-2-2009, not `asoundef.h`, whose
  `IEC958_AES2_PRO_WORDLEN_20_16` means 21/17 bits in the standard and
  `IEC958_AES2_PRO_SBITS_20` 20 bits plus coordination signal.
- The controller enters the CRCC (byte 23) in professional format
  (firmware 7).
- At unbind (module unload, `aes42hat flash`) the driver sets it back to
  zero.

`50-aes42hat.conf` defines the ALSA `iec958` device for the card:
`aplay -D iec958:CARD=AES42HAT,AES0=0x05,AES1=0x08,AES2=0x2c,AES3=0x00`
sets bytes 0..3 of all four outputs while the stream is open (ALSA's
`hooks`/`ctl_elems` mechanism, as the card configurations in
`/usr/share/alsa/cards` do it); without AESx arguments ALSA's consumer
defaults apply. ALSA finds it by the driver name, `simple-card`, so it
applies to every simple-audio-card. `make install` installs it to
`/etc/alsa/conf.d`, together with a WirePlumber rule
(`50-aes42hat-wireplumber.conf`, to `/etc/wireplumber/wireplumber.conf.d`)
that sets the card's profile to "Pro Audio" (all 8 channels of `hw:`).
Without the rule, PipeWire (ACP) would choose "Digital Stereo (IEC958)" as
soon as the `iec958` device exists: it holds `iec958` permanently with the
consumer defaults, locks the control and offers only two channels (seen
2026-12-22). A profile chosen by hand is remembered in
`~/.local/state/wireplumber/default-profile` and takes precedence over the
rule; delete the line `alsa_card.platform-aes42hat-sound=...` there to
return to it.

`alsactl restore` at card registration also restores the channel status
saved with `alsactl store`, so a state saved under an older driver (all
zero) replaces the professional format. Set it again and store it once, e.g.
with `alsactl -f FILE store AES42HAT`, the `IEC958 Playback Default` values
changed to start with `05082c00` (professional, no emphasis, two-channel
mode, 24 bits), `alsactl -f FILE restore AES42HAT`, `sudo alsactl store`.

## SRC bypass

A synchronous input doesn't need the sample rate converter, and is better
off without: the SRC isn't bit-transparent and adds its group delay. With
`AES x Capture Path` = `Auto`, the driver bypasses it while the channel has
frequency lock (`Transparent` bypasses it always, see below):

- the receiver is locked,
- the input has the card's sampling rate: the deviation is within its range
  (±327 ppm), and the receiver's estimate of the rate range (RXCKR, SRC4392
  register 0x13) fits `Sample Rate`. The phase alone would also be steady at
  half the rate, where the deviation reads 0 ppm,
- the phase within the frame (0 = received preambles aligned with the
  transmitted ones) is within ±25 % of a frame (AES11),
- and it moves by at most 1/32 frame from one measurement window to the
  next (excludes a source still pulling in),

for 4 successive windows (64 blocks, 256 ms at 48 kHz; a mode 2 microphone
ends them about every 96 ms). Frequency lock is lost, and the SRC takes over
again, at the first window without receiver lock, at another rate, with the
phase outside ±25 %, or with a phase step of more than 1/8 frame. The larger step allowed
once locked lets the source follow disturbances of the local clock, such as
the PTP servo's under CPU load, without switching. Each loss is logged in the
kernel log with its reason, phase and step. The driver polls the controller
every 50 ms. The channels are independent; a switch changes the delay of
the channel by the SRC's group delay (5 samples at 48 kHz) and is reported
by `AES x SRC Bypass`. The critical zone of the SRC4392, where samples slip,
is at +0.38..+0.45 frame (measured at 48, 96 and 192 kHz, see `fw/Readme.md`, "Receive
path and SRC bypass").

Tested with a CMD 42 in mode 2 at 48 kHz: frequency lock and bypass about
8 s after switching on the microphone's synchronization, then stable, with
one switch only; the bypassed signal is bit-clean (test signal within the
microphone's dither).

`Capture Path` = `Transparent` bypasses the SRC whatever the state of the
input, so the samples are never altered and the delay never changes. Whether the
input is synchronous is then up to the user: if it isn't, samples slip, i.e.
some are repeated or lost. `AES x Frequency Lock` still shows the state, and its
loss is logged. Measured with an input 15.6 ppm slow at 48 kHz: a slip of one
sample every 1.33 s, as expected from the rates, each with several disturbed
samples within about 2 ms. Inputs that never had a signal recorded digital
silence; the loss of a signal while recording wasn't tested.

## SRC processing

The sample rate converter also offers volume, soft mute, de-emphasis, word length reduction
and a choice of filter delay. They are part of the converter and gone when it is
bypassed. `AES x Capture Path` = `Auto` and `Transparent` ask for the unprocessed
input, so the driver keeps them neutral then (0 dB, not muted, no de-emphasis, 24 bit, 64 samples), whether
the converter is bypassed at the moment or not. The controls keep their
settings, can still be changed, and take effect with `Capture Path` = `SRC`. So
changing from `SRC` to another path can make the recording louder at once, and ends
the soft mute. `AES x Capture Switch` is a different mute, after the path selection:
it acts without a ramp, and in every path. With
`Transmit Source` = `SRC Output`, the processing also applies to the output; with
the internal loopback, the recording doesn't pass the converter.

Measured at 48 kHz with a 10 kHz tone (2026-12-23): the soft mute fades from -12
dBFS to digital silence in about 43 ms, and back as fast; the volume is exact to
0.001 dB. `De-Emphasis` = `Automatic` works with the professional and the consumer
format. It needs both 50/15 µs emphasis and the sampling rate (32, 44.1 or 48
kHz) indicated in the channel status: with the rate "not indicated", it does
nothing, and the fixed settings are the way out. A rate marked as x 1/1.001 (byte 4)
is recognized, too.

## Receive errors

`AES x Receive Errors` counts status readings of the receiver that report an
error, not single errors: the controller pauses for about a block after each, so
continuous errors at 48 kHz count about 150 times per second. A block with parity
or coding errors or a loss of lock isn't used for phase, deviation, channel status and
user data. While errors continue, there is no block left: `AES x Signal` stays on,
but the deviation is invalid, frequency lock is lost, `Capture Path` = `Auto`
takes the SRC, and the channel can't be selected as `Clock Source`. The audio is passed on
all the same (parity errors of an ATS-2, whose tone was recorded undisturbed).

Invalid samples and slips are only reported and don't affect the rest. Slips
occur with the SRC bypassed and an input that isn't synchronous: 6 slips found in a
recording of 15 s, 6 counted. The count can be too low with `Transparent`,
though: if the phase stays in the critical zone (+0.38..+0.45 frame), samples
are repeated and lost many times a second, but the SRC4392 only reports the slip
when the phase passes about ±0.5 frame. `Auto` uses the SRC long before. A wrong CRCC isn't counted, as some sources never
send a right one; the web page and `aes42hat cs` check it.

## Automatic mute

`AES x Auto-Mute ... Switch` choose the reasons to mute the received signal by itself: the
recording with every `Capture Path`, but not with the internal loopback, and the output with
`Transmit Source` = `SRC Output` or `Receiver Output`. `Line Input` isn't affected.

- No lock: with the SRC bypassed, the last signal would otherwise leave a level
  in the recording; the SRC fades out by itself.
- Non-audio: a data stream like Dolby E or AC-3 would be loud noise. It is known by the
  channel status, or if the receiver recognizes an IEC 61937 or DTS stream; a stream wrongly
  labelled as PCM may get through. So may up to two blocks (8 ms at 48 kHz) when audio changes to data.
  To record the data itself, switch this off and use `Transparent`, as the SRC would
  destroy it.
- Invalid samples: off by default, as some sources mark usable audio, too, which would
  be silent. Unmuted about 0.1 s after the last one. With the SRC in the path, the
  mute normally acts before the first invalid sample gets through; without it, some do.

## Clock sources

- **Internal**: the Pi's audio PLL makes MCLK, or else the CS2000 from its
  10 MHz reference (the crystal, or the 10 MHz input); the application chooses the
  rate. To use the 10 MHz input, set `host_mclk=0`, see "Master clock".
- **AES A..D**: `aes42hat-ptpd` steers the Pi's audio PLL by the phase of that
  input, see "Locking to an AES input". Without the daemon, or on other Pi models, the
  recovered clock of that receiver (RXCKO / 8) drives RCLK, and the CS2000 locks MCLK
  to it (hybrid mode). The rate is the nominal rate
  nearest to the received one (within 4 %). Without a signal: see "Holdover".
- **Word Clock**: the word clock input J94 drives RCLK, otherwise as AES.
- **PTP**: the Pi's audio PLL makes MCLK, or else GPCLK2 of the Pi drives RCLK at
  the sampling rate and the CS2000 locks to it; the application chooses the rate.
  `aes42hat-ptpd` steers the PLL or GPCLK2; without it, the rate is only as exact as
  the Pi's crystal (GPCLK2: see "Open points").

### Master clock

Except with `Word Clock`, a Pi 5 or CM5 makes MCLK itself: audio PLL → `clk_i2s` →
GPCLK0 (GPIO4), with integer dividers only. CLK_OUT of the CS2000 is off then; its
AUX_OUT (ACLK) stays on. This has less jitter than the CS2000, see "Master
clock from the Pi" in [hw/TODO.md](../hw/TODO.md). The PLL can't lock to RCLK, so
with `Word Clock`, MCLK comes from the CS2000, and with `AES A`..`AES D`, it takes the
servo.

The driver falls back to the CS2000, with a message in the kernel log if the clocks
exist but can't be used,

- if the overlay doesn't provide the clocks (an older overlay, other Pi models; the
  overlay in `dts/` itself is for the Pi 5 and CM5 only and doesn't load on others);
- with an AES source, if `aes42hat-ptpd` isn't running, or the source is more than 250 ppm
  off its nominal rate;
- if `clk_i2s` is in use, i.e. another I2S interface of the Pi is clock provider.
  The other way round, while the card uses the PLL, others can't change its rate;
- with the module parameter `host_mclk=0`. It can also be changed at run time in
  `/sys/module/snd_soc_aes42hat/parameters/host_mclk` and takes effect when `Clock
  Source` or the sampling rate changes next.

GPIO4 and CLK_OUT are connected without a series resistor, so only one of them may
drive: the driver switches CLK_OUT off and reads that back before it connects
GPIO4, and disconnects GPIO4 before it switches CLK_OUT on. **Don't
switch CLK_OUT on by other means (register 0x02 of the CS2000) while `Master Clock` is
`Host`.** When the driver is unbound, the CS2000 takes over MCLK. After a crash of
the Pi, CLK_OUT stays off until the driver loads again; an older version of
the driver doesn't switch it on, which takes a power cycle or
`i2cset -f -y 1 0x4f 0x02 0`.

### Holdover

If the signal of the AES input that is the clock source fails, the driver runs MCLK from
the internal reference at the same nominal rate (with `Master Clock` = `Host`: the PLL stays at
its last frequency while locked), also while streams are running, and locks
to the input again when its signal has been back for 4 measurement windows (about 1 s).
If that fails or the signal is lost again within 10 s, it waits twice as long, up to 64
windows. `Clock Source` stays as it is and `Clock Locked` is off meanwhile. If the
signal comes back at another nominal rate, the card only follows when no stream is
open. An input with nothing but errors (see "Receive errors") isn't locked to again, but doesn't
cause the holdover either.

The same happens if the CS2000 loses lock although the receiver doesn't: the receiver
follows much more jitter than the CS2000. While the CS2000 isn't locked, MCLK can be far
too slow, so an attempt to lock again ends after 100 ms, and after a failed one the driver
doesn't try again while a stream is open, unless the signal has been gone in between.

Without this, the clock would follow RXCKO, which runs free at a wrong frequency when the
signal is missing. As MCLK is the reference of the receivers, that can keep them from
locking again: seen on 2026-12-23 with a frame rate of 23.9 kHz instead of 48 kHz, until another
clock source was selected.

### Locking to an AES input

With `Clock Source` = `AES A`..`AES D` on a Pi 5 or CM5, `aes42hat-ptpd` steers the audio PLL
so that the phase of the input against the transmitted signal, which the controller
measures, stays at a whole number of frames. The phase then doesn't drift as it can
with the CS2000 (see "Open points"), so frequency lock lasts, and MCLK has less jitter; for the
measurements see "Following an AES input" in [hw/TODO.md](../hw/TODO.md). Install the daemon as
described under "Locking to PTP", step 3; neither a PTP daemon nor a network is needed.

- The daemon locks within 2..8 s, depending on the rate. Until then, `Clock Locked` is off.
- The driver only uses the PLL for an AES source while the daemon reports to it. It
  changes between PLL and CS2000 when no stream is open, since that interrupts MCLK briefly: 10 s
  after the daemon has gone, at once if it was stopped properly, and as soon as it is
  back. While a stream is open, the PLL keeps its last frequency, and `Clock
  Locked` is off.
- If the source changes its rate, the card follows when no stream is open, as with the CS2000.
- Don't use a microphone as the clock source while its `AES x Mic Sync Switch` is on: each
  would follow the other.
- Log: `journalctl -u aes42hat-ptpd`, with the phase error every 60 s. Time constant:
  `--aes-tau`, default 5 s; 2 s is unstable at 48 kHz.

The interface between the two is the attribute `servo` of the I2C device
(`/sys/bus/i2c/drivers/aes42hat/1-0074/servo`), described at the top of the driver's
source.

## Locking to PTP

The chain: a PTP daemon steers the PHC of the MAC, `aes42hat-ptpd`
timestamps the block start signal BLS (GPIO13, fs/192), relates the edges to
PHC time and steers the audio PLL (`Master Clock` = `Host`) or the GPCLK2 divider
(`CS2000`) so that the blocks line up with the PTP time grid. It writes their registers
through `/dev/mem`: when the clock framework sets the PLL's rate, it writes 0 to
the feedback divider in between, which would disturb MCLK. The daemon has
to match the driver: an older one steers GPCLK2 only. No sample rate converter is involved; the card's clock is PTP
time.

1. Hardware timestamping on the MAC (`/dev/ptp1`; the CM5's PHY clock
   `/dev/ptp0` doesn't work with PTP++). The setting goes back to the PHY at
   every boot:

   ```
   sudo ethtool --set-hwtimestamp-cfg eth0 index 1 qualifier precise
   ```

2. A PTP daemon that steers the PHC: PTP++ with `-s`, or ptp4l.

   For PTP++, `ptppp.service` does steps 1 and 2 at boot: copy `ptppp-start`
   to `/usr/local/sbin`, the unit to `/etc/systemd/system`, then `sudo
   systemctl enable --now ptppp`. It uses eth0 with its current IPv4 address,
   E2E delay measurement and an announce interval of 2 s; other networks need
   other options in `ptppp-start`. Log: `journalctl -u ptppp`.
3. `aes42hat-ptpd`: copy it to `/usr/local/sbin`, the unit to
   `/etc/systemd/system`, then `sudo systemctl enable --now aes42hat-ptpd`.
   It acts only while `Clock Source` is `PTP`, follows rate changes, and
   logs a status line every 60 s (`journalctl -u aes42hat-ptpd`).
4. `amixer -c AES42HAT cset name='Clock Source' PTP`

Measured on the CM5 (2026-12-21), PTP++ on the MAC: at 48 kHz, pull-in in
under 2 minutes, then a phase error of about 0.2 µs rms against PTP time (the
servo's own view). An earlier prototype locked to the PHY clock with ptp4l
showed 0.25 µs standard deviation between BLS and the PHY's PPS output on the
scope.

### Receiving AES67 with Streamer++

Streamer++ 1.9.8 plays a PTP-referenced AES67 stream to the card without a
sample rate converter: ALSA Play device `hw:AES42HAT,0` with
`refclock = ptp` and `estimateOffset = 1` ("syntonous" output). Tested at
48 kHz with an AES67 stream from a Merging Anubis. The ALSA Play plugin of
this version reinitializes its output twice per pass through the ring
buffer, unless the frames it writes per wake-up are whole periods. The
driver's position reporting is not involved: a test program with MMAP
measures it to within 0.3 frames rms against `CLOCK_MONOTONIC`. A fix
belongs in the plugin.

## Open points

- TODO: with an AES input as clock source and `Master Clock` = `CS2000`, MCLK can drift by about 0.3 ppm, so that
  frequency lock comes and goes and `Transparent` slips a sample in about 70 s. To be
  revisited with a CS2500, see "Phase drift in hybrid mode" in [hw/TODO.md](../hw/TODO.md).
- With `Master Clock` = `CS2000`, the PTP servo locks the frequency at 96 kHz but the
  phase error does not settle (30..50 µs rms). With `Host`, it does: 222 ns rms over
  220 s (2026-12-23), as at 48 kHz.
- CPU load on the Pi disturbs the PTP servo: about 200 ns rms phase error when
  idle, 900 to 3000 ns while compiling and testing (2026-12-22). A microphone
  in mode 2 follows these movements; frequency lock tolerates them since then.
- MCLK from the Pi (`Master Clock` = `Host`), tested on 2026-12-23: 32 .. 192 kHz bit-exact on 8
  channels over the internal loopback; the fallback to the CS2000 (`host_mclk=0`, `clk_i2s` in
  use); the change to `AES A` with a CMD 42 at 48 and 192 kHz and back, and holdover;
  unbinding and reloading; PTP at 48 and 96 kHz; a CMD 42 in mode 2 at 48 kHz (no drift
  in 20 s, SRC bypassed). Not tested: the word clock input with a signal, long runs.
- Locking to an AES input with `Master Clock` = `Host`, tested on 2026-12-23 with a CMD 42 on `AES A`:
  44.1 .. 192 kHz and changes between them; loss of the signal while recording; the daemon
  stopped, killed and started again, with and without a stream; `host_mclk=0`. Only simulated:
  offsets up to ±250 ppm and noisy sources. Not tested: other sources, the
  inputs B..D, 32 kHz, long runs, a Pi 4 or older.
- The clock framework sets GPCLK2 to 47 998 Hz for 48 kHz (apparently without
  the divider's fraction; 96 kHz comes out exact); without `aes42hat-ptpd` the PTP source is then 42 ppm off.
- The Word Clock source has not been tested with the driver yet.
- When the card registers again (module reload), `alsactl restore` sets
  the controls to the saved state (phantom power: see "Phantom power at boot").
- Reloading the module: never `modprobe -r` while the card is bound. The
  simple card keeps a pointer to the codec's DAI name, which lives in the
  module; after unloading it dangles. Loading the new module then failed to
  bring the card back (garbled "CODEC DAI ... not determined") or oopsed in
  `snd_soc_find_dai()`, which blocks ASoC until a reboot (both 2026-12-22).
  `sudo ./reload-module.sh` unbinds the card first and binds it again
  afterwards (used successfully
  2026-12-22). Close all programs that use the card first: the script waits for them,
  and the card is offline meanwhile. Phantom power stays as it was. Unbinding and binding the codec alone (as `aes42hat flash`
  does) is unaffected.
- The word length in the transmitted channel status for 16-bit playback is
  untested (PipeWire opens the device with 32 bits).
