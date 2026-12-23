# AES42HAT test tools

## aes42hat

Command line access to the AES42HAT control processor from the Pi, via I2C
(addresses 0x70..0x75, see `fw/Readme.md`, "I2C register maps"). Needs only
Python 3 and access to `/dev/i2c-1` (group `i2c`); no extra packages. The
firmware update (`flash`) uses the UART and GPIOs instead, see below.

```
aes42hat [-b BUS] [-j] [-v] COMMAND ...
```

- `-b BUS`: I2C bus number, default 1.
- `-j`: JSON output, for scripts that want more than single values.
- `-v`: print the result after setting something (setting is silent otherwise).

Channels are `A`..`D`; where several are allowed, `A,C` or `all`. Exit status:
0 ok, 1 error (message on stderr), 2 timeout (`wait`).

With the kernel driver loaded (`drv/`), the driver owns the clocking: GPIO5
(`~WIEN`), GPIO12 (reset), the CS2000 and the rate registers. Commands that
change them (`rclk`, `lock`, `rate`) then work against the driver and leave
it with a wrong picture; use the ALSA controls instead (`drv/README.md`).
Reading commands (`phase`, `measure`, `reg`, `lock --status`, ...) are fine.

| Command | Function |
|---------|----------|
| `flash [ELF] [--verify] [--check] [--port PORT] [--baud BAUD] [--debug]` | Program the controller firmware through the UART ISP of the boot ROM, see below; `--verify` only compares the flash with the ELF file (CRC), `--check` only reads the part ID |
| `version` | Firmware version |
| `rate [FACTOR]` | Show or set the transmit rate factor: `0`/`off` (WCLK off), `1`/`single`, `2`/`double`, `3`/`quad`; WCLK runs at the base rate |
| `rclk [SOURCE] [-d DIV]` | Show or select the source of `RCLK`: `off`, `A`..`D` (`RXCKO` of the channel, divided by DIV = 1, 2, 4, 8) or `wck` (wordclock input, `~WIEN` on GPIO5 via `pinctrl`/sudo); switches in a safe order, see fw/Readme.md "RCLK source" |
| `measure [-g SEC] [--rclk] [--fs HZ]` | Measure the frequency at the controller's CLKIN (ACLK): in Hz with the FRO time base (+/-1 %) and as a multiple of the transmit frame rate (exact while MCLK comes from the reference); `--rclk` switches the CS2000 AUX_OUT to CLK_IN (RCLK) for the measurement; `--fs` gives the frame rate for a result in Hz |
| `lock [--ref HZ] [--fs HZ] [--tolerance PPM] [--bw HZ] [--verify] [-n] [--off] [--status]` | Lock the CS2000 (MCLK) to RCLK in hybrid PLL mode: with `--ref` (also a fraction such as `60000/1001`) at that nominal frequency, else measured and snapped to the nearest nominal frequency within `--tolerance` (default 300 ppm); MCLK from `--fs` or as it is; best ratio format and R-Mod; the static ratio remains as fallback without CLK_IN. `-n` only computes, `--off` returns to the 10 MHz reference, `--status` shows the state |
| `voltage [CH]` | Phantom voltages in V (bare value for a single channel); clears the phantom fault bit of the channels read |
| `errors [CH]` | Receive error counts, modulo 256: status readings with parity or coding errors, loss of lock, invalid samples, slips (firmware 14) |
| `src [CH] [deemph=off\|auto\|32\|44.1\|48] [delay=64\|32\|16\|8] [bits=24\|20\|18\|16] [vol=DB[,DB]] [mute=on\|off]` | Processing by the SRC (`mute` is its soft mute, unlike the command `mute`), and its ratio of input to output rate (firmware 13) |
| `mute [CH] [in=on\|off] [out=on\|off]` | Mutes of the input (what the Pi records) and the output (transmitted audio data) (firmware 12) |
| `bypass [CH] [on\|off]` | SRC bypass of the receive path (firmware 6): with on/off, port A takes the receiver (DIR) output instead of the SRC output; shows BYPASS, RXLOCK (receiver lock) and whether the bypass is in effect; reading clears RXLOCK_CHANGED |
| `phase [CH]` | Phase of the received block start relative to the transmitted blocks (calibrated) in frames, and frequency deviation in ppm, measured over 64 transmit blocks (or the PLL interval); `invalid` without a signal |
| `pll [CH] [NAME=VALUE...]` | Show or set the mode 2 PLL parameters of the channels (default all): `kp`, `ki`, `kd`, `dmax`, `offset` (periods), `structure=series\|parallel`, `bits=13\|8`; `interval` (bit periods) is common to all channels |
| `sync [CH] [-f [SEC]]` | Mode 2 PLL state: word sent, comparator output (periods), phase, ppm; `-f` prints every update (with `-j` as JSON lines) |
| `status` | Service request status (0x75), decoded |
| `remote CH [BYTE...] [--clear] [--repeat on\|off]` | Write the remote command buffer (command, data, ...) or show it |
| `console [CH\|off]` | Select the channel that receives console data from the host UART |
| `ack [ITEM...]` | Clear service request bits (default: all) |
| `mask [ITEM...] [--add\|--remove]` | Show or set the service request mask (REQ line) |
| `wait [-t SEC]` | Wait until a service request is pending (`status & mask`), print the status |
| `mode CH [FIELD[=VALUE]...]` | Show or set the channel mode |
| `cdmask CH [--cs MASK] [--u MASK]` | Show or set the change detection masks |
| `cs CH [--tx] [-l\|-r] [--raw] [-w BYTE... [-o OFFSET]]` | Read channel status (decoded, or hex with `--raw`), or write transmit channel status |
| `u CH [-t SEC] [--once] [-p PAGE] [--raw] [--tx] [-l\|-r] [-w BYTE... [-o OFFSET]]` | Read the AES42 status pages from the user data (decoded, or hex with `--raw`), or write transmit user data |
| `reg CH REG [VALUE...] [-n COUNT] [-p PAGE]` | Read or write SRC4392 registers (passthrough) |

### Firmware update (`flash`)

`aes42hat flash` programs the ELF file (default `fw/build/src/Release/aes42hat`)
without a debug probe, through the ROM bootloader of the LPC865 (UM11607
chapter 4; module `lpcisp.py`):

- If the kernel driver is bound (`/sys/bus/i2c/drivers/aes42hat/1-0074`), it
  is unbound first and bound again at the end, also after an error; this
  needs `sudo` without password prompt (`sudo -n`). The sound card goes away
  in the meantime.
- GPIO7 (ISP entry, open drain) and GPIO12 (reset) through the GPIO character
  device (group `plugdev`), the ISP dialogue on `/dev/ttyAMA0` (group
  `dialout`) at 115200 baud.
- Like J-Link, it takes the allocated sections with contents; gaps stay 0xFF.
  It enters the vector table checksum (word 7, without which the boot ROM
  doesn't start the code) and refuses images with a CRP or NO_ISP pattern at
  0x2FC.
- It erases the sectors covered by the image and programs them with sector 0
  last, so that an interrupted run leaves no image the boot ROM would start:
  the controller then stays in the bootloader, and `flash` can be repeated.
  Every sector is compared after programming, the whole image by CRC at the
  end. About 3.5 s for 29 KB.

Service request items (`ack`, `mask`): `all`, `restarted`, a channel (all its
bits), `A:cs`, `B:cs,u,phantom`, or `BYTE=VALUE` with BYTE one of global, error,
reserved, controller, A..D.

Mode fields: `passthru=on|off`, `ext=pi|src|dir|input`, `int=on|off`,
`phantom=on|off`, `remote=mode2|mode3`, `repeat=on|off`, `sync=on|off` (mode 2 PLL). A field without value prints its bare
value. Setting is read-modify-write: fields not mentioned stay as they are.

Change detection masks: `none`, `all`, a number, or a list of groups such as
`L0-5,R0-5` (channel status groups `0-5`, `6-13`, `14-21`; user data groups
`0`, `1-22`, `23`); `L` or `R` alone means all groups of that subchannel.

C and U data are read in a single I2C transfer, so they are consistent. Bytes
are shown and written as AES3 byte values: bit 0 is the first bit transmitted
and the LSB. (The SRC4392 holds them bit-reversed; `reg -p 1` shows the raw
buffer.) `--write` writes both subchannels unless `-l` or `-r` is given.

The channel status decoding (module `aes3cs.py`) follows AES3-2-2009, clause 5,
for the professional format, including a check of the CRCC in byte 23. Identical
subchannels are shown once. For transmit data, the CRCC is computed by the
SRC4392 transmitter and isn't checked.

The user data decoding (module `aes42ud.py`) follows AES42-2019, annex D. The
microphone sends its status in pages: page 0 continuously, pages 1..3 at least
once per second, interleaved. `u` therefore collects blocks for `-t` seconds
(default 1.5) and shows the latest block of every page, for page 1 of every
subpage (byte 21). `--once` decodes only the current block, `-p` selects a
page. The microphone only changes the subpage of page 1 (and page 0 bytes
20..22) after the receiver has allowed it with remote command 9 (table A.25),
so without remote commands only subpage 0 is seen.

Notes on the standard: for the peak limiter bit in page 0 byte 2, table D.8
says 0 = on, but it refers to table A.7, where 1 = enabled; A.7 is followed.
The bit order in table D.15 (supported sampling rates) is ambiguous; the value
column is followed (bit 0 = 44.1 kHz).

### Examples

```sh
aes42hat mode A phantom=on remote=mode2      # phantom power on channel A
aes42hat mode all ext=src                    # all transmitters send the SRC output
aes42hat mode A phantom                      # prints "on" or "off"
aes42hat voltage A                           # phantom voltage, e.g. 10.0
aes42hat -j phase A                          # {"A": {"phase": -40.12759, "ppm": -32.32}}
aes42hat mode A sync=on                      # mode 2 PLL on channel A
aes42hat pll kp=2 ki=0.5                     # change controller parameters
aes42hat -j sync A -f 60 > lock.jsonl        # record the lock-in for 60 s
aes42hat remote A 0x02 0x18                  # direct command 2: gain +6 dB, sent once
aes42hat cdmask A --cs L,R --u none          # report channel status changes
aes42hat mask --add A:cs                     # ... on the REQ line
aes42hat wait -t 5 && aes42hat cs A          # wait for a change, then read
aes42hat reg A 0x13 -n 3                     # receiver status registers
aes42hat cs A                                # decoded channel status
aes42hat cs A --raw                          # the same as hex
aes42hat u A                                 # AES42 microphone status pages
aes42hat u A -p 1 -j                         # identification page as JSON
```

Microphone console (Schoeps console mode): select the microphone with
`aes42hat console A`, then use a terminal program on the host UART, e.g.
`picocom -b 460800 /dev/ttyAMA0` (the firmware runs the UART at 468750 baud,
which 460800 matches within 2 %). For pasting text, set a character delay
(characters sent back to back may get lost), or use the console window of the
web interface. `aes42hat console off` ends console mode.

In a shell script:

```sh
#!/bin/sh
set -e
for ch in A B C D; do
    aes42hat mode $ch phantom=on
done
if [ "$(aes42hat mode A phantom)" = on ]; then echo "channel A powered"; fi
```

## phase7d20.py

Measures the frame phase of the received AES3 signal against LR or BLS with a
Tektronix 7D20 digitizer via GPIB (NI GPIB-USB-HS, Linux GPIB driver,
`python3-gpib`, instrument address 4): CH1 = LR or BLS, CH2 = AESOUT of a
channel. AESOUT shows the received signal because the SRC4392 configuration
selects the bypass multiplexer for it (AESMUX).

```
phase7d20.py [N [OUT.json]] [--ref lr|bls] [--fs RATE]
```

Takes N records (default 100) at 2 µs/div (25 ns per sample, 20.5 µs per
record). Each record is frozen with `AQR HOLD:ON` before both waveform
memories are read; otherwise they come from different sweeps. In each record,
the reference edges and the AES3 preambles (X, Y, Z, recognized by their run
lengths) are located by linear interpolation. The result is the time from the
reference edge to the X/Z preamble start, modulo one frame; Y preambles count
shifted by half a frame. The combinations are listed separately as a check;
the statistics are taken around the circular mean. Records are about 4 s
apart.

- `--ref lr` (default), trigger AUTO: reference = falling LR edge, the start
  of the left frame in I2S. Rising edges count shifted by half a frame (LR has
  50 % duty).
- `--ref bls`, trigger NORMAL on the rising edge: reference = rising BLS edge
  (once per block), as captured by the firmware's phase meter. With the 7D20 on
  the bench, `TRIGGER LEVEL:1.0,SLOPE:PLUS` worked; lower levels didn't
  trigger or triggered on the wrong edge. A record mostly holds a single
  preamble then, so the frame period is the nominal one (`--fs`, default
  48000).
