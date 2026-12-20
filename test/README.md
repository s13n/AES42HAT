# AES42HAT test tools

## aes42hat

Command line access to the AES42HAT control processor from the Pi, via I2C
(addresses 0x70..0x75, see `fw/Readme.md`, "I2C register maps"). Needs only
Python 3 and access to `/dev/i2c-1` (group `i2c`); no extra packages.

```
aes42hat [-b BUS] [-j] [-v] COMMAND ...
```

- `-b BUS`: I2C bus number, default 1.
- `-j`: JSON output, for scripts that want more than single values.
- `-v`: print the result after setting something (setting is silent otherwise).

Channels are `A`..`D`; where several are allowed, `A,C` or `all`. Exit status:
0 ok, 1 error (message on stderr), 2 timeout (`wait`).

| Command | Function |
|---------|----------|
| `version` | Firmware version |
| `status` | Service request status (0x75), decoded |
| `ack [ITEM...]` | Clear service request bits (default: all) |
| `mask [ITEM...] [--add\|--remove]` | Show or set the service request mask (REQ line) |
| `wait [-t SEC]` | Wait until a service request is pending (`status & mask`), print the status |
| `mode CH [FIELD[=VALUE]...]` | Show or set the channel mode |
| `cdmask CH [--cs MASK] [--u MASK]` | Show or set the change detection masks |
| `cs CH [--tx] [-l\|-r] [--raw] [-w BYTE... [-o OFFSET]]` | Read channel status (decoded, or hex with `--raw`), or write transmit channel status |
| `u CH [--tx] [-l\|-r] [-w BYTE... [-o OFFSET]]` | Read user data (hex), or write transmit user data |
| `reg CH REG [VALUE...] [-n COUNT] [-p PAGE]` | Read or write SRC4392 registers (passthrough) |

Service request items (`ack`, `mask`): `all`, `restarted`, a channel (all its
bits), `A:cs`, `B:cs,u`, or `BYTE=VALUE` with BYTE one of global, error,
reserved, controller, A..D.

Mode fields: `passthru=on|off`, `ext=pi|src|dir|input`, `int=on|off`,
`phantom=on|off`, `remote=mode2|mode3`. A field without value prints its bare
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

### Examples

```sh
aes42hat mode A phantom=on remote=mode2      # phantom power on channel A
aes42hat mode all ext=src                    # all transmitters send the SRC output
aes42hat mode A phantom                      # prints "on" or "off"
aes42hat cdmask A --cs L,R --u none          # report channel status changes
aes42hat mask --add A:cs                     # ... on the REQ line
aes42hat wait -t 5 && aes42hat cs A          # wait for a change, then read
aes42hat reg A 0x13 -n 3                     # receiver status registers
aes42hat cs A                                # decoded channel status
aes42hat cs A --raw                          # the same as hex
```

In a shell script:

```sh
#!/bin/sh
set -e
for ch in A B C D; do
    aes42hat mode $ch phantom=on
done
if [ "$(aes42hat mode A phantom)" = on ]; then echo "channel A powered"; fi
```
