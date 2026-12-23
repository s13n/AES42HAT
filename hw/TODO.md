# AES42HAT hardware: open points for the next revision

Open points and ideas for the next hardware revision, collected from bench
measurements on rev 0.2. Known errors of a released revision belong in
[ERRATA.md](ERRATA.md); this list holds what is still to be decided or tried.
State: 2026-12-23.

## Clock synthesizer

- **Configure once, steer through CLK_IN only.** Every change of the CS2000's
  effective ratio during operation sets Unlock and re-acquires lock (datasheet
  sections 4.2 and 5.6.2). Measured in synthesizer mode with steps of
  ±1 LSB (0.39 ppm):
  - Freeze bit and a 4-byte write: phase disturbance of 2..24 µs.
  - 4-byte write without Freeze: 0.4..28 µs. Atomicity of the write makes no
    difference.
  - Switching RSel to a prepared second ratio register: worst; 2 of 5
    switches gave jumps over 1 ms, and receiver A briefly lost lock.

  Fine steering therefore goes through the clock at CLK_IN (RCLK), with the
  synthesizer in hybrid mode. With the Pi's GPCLK2 on RCLK, changes of the
  GPCLK2 divider during operation were free of disturbance: no Unlock, no phase
  excursion. The design should not rely on rewriting ratio registers during
  operation.
- **CS2000 is obsolete; evaluate the CS2500 on one prototype** and compare:
  - ratio changes during operation (Unlock, phase disturbance);
  - phase exactness in hybrid mode with exact ratios, see "Phase drift in
    hybrid mode" below;
  - lower frequency limit of CLK_IN. CS2000: locks down to 16.6 Hz, not at
    15.6 Hz (datasheet: 50 Hz);
  - Unlock indicator when CLK_IN is missing or unsuitable. CS2000: still
    reports "locked" below its lower limit, and with CLK_IN missing while it
    falls back to the static ratio;
  - jitter and spectrum of MCLK, against the CS2000 and the Pi's audio PLL, see
    "Master clock from the Pi" below;
  - the external 10 MHz reference, see the next point.
- **TODO: external 10 MHz reference.** Only the synthesizer can use the 10 MHz input.
  Since the driver takes MCLK from the Pi with `Clock Source` = `Internal`, the
  input has no effect there by default, without any notice; it takes the module parameter
  `host_mclk=0`. Revisit this with a CS2500: whether the input is still needed, and if so,
  whether it becomes a clock source of its own (e.g. `10 MHz Reference`), which
  always uses the synthesizer.
- **TODO: phase drift in hybrid mode.** Repeat this with a CS2500 to see if the
  problem persists. Locked to an AES input (RXCKO of A, source ATS-2, 48 kHz), the
  CS2000's MCLK sometimes runs slightly faster than the exact ratio:

  | Measured | RXCKO divider | Drift of MCLK |
  |---|---|---|
  | 2026-12-21, morning | /8 | +0.27..+0.43 ppm |
  | 2026-12-21, afternoon | /8 | +0.0001 ±0.0002 ppm over 5 minutes, i.e. phase-locked |
  | 2026-12-21, afternoon | /1, /2, /4 | +0.015..+0.03 ppm |
  | 2026-12-23 | /1, /2, /4, /8 | mostly +0.1..+0.5 ppm, in irregular steps, always in the same direction |
  | 2026-12-23, evening, source CMD 42 at 192 kHz | /8 | +1.8..+2.2 ppm, with the driver before and after the change of the master clock |

  What makes the difference is unknown; on 2026-12-23, the ATS-2 marked its samples as
  invalid, with its jitter switched off. So first repeat the measurement of 2026-12-21
  with the CS2000, with and without that mark, then compare the CS2500 under the same conditions.
  - Effect at 0.3 ppm: one sample slips in about 70 s with the SRC bypassed
    (`Capture Path` = `Transparent`), and with `Auto`, frequency lock comes and goes.
    With the SRC in the path there is none.
  - Not the cause: the receiver (RXCKO matches the received frames within about
    0.1 ppm). No remedy: ClkIn_BW 1..128 Hz, 12.20 or 20.12 format, R-Mod, manual
    source selection.
  - The ratio can't be trimmed in hybrid mode either: every change, even by 1 LSB,
    unlocks for 2..5 ms and moves the phase by about 7.5 frames.
  - Avoided on the Pi 5 and CM5: MCLK comes from the Pi for AES sources, too, see "Following
    an AES input" below. It remains for other hosts and for the word clock input.
- **THAT7200** as a further option, if it is ever released.

### Master clock from the Pi

Measured on 2026-12-23 on a CM5, rev 0.2: MCLK 24.576 MHz from the RP1 through GPCLK0
(GPIO4), with CLK_OUT of the CS2000 off. Jitter of MCLK on the TDS7104, rms, from
records of 4 and 40 ms (period jitter: 100 µs), two each:

| MCLK from | 60..700 Hz | 0.7..10 kHz | 10..100 kHz | 0.1..1.4 MHz | period |
|---|---|---|---|---|---|
| CS2000, from the crystal | 16 ps | 12..13 ps | 71..80 ps | 181..186 ps | 195 ps |
| CS2000, locked to GPCLK2 (PTP) | 14..18 ps | 11..14 ps | 72..78 ps | 181..183 ps | 190 ps |
| audio PLL, VCO 1573 MHz | 3 ps | 3..8 ps | 17..26 ps | 34 ps | 215..224 ps |
| the same, steered to PTP | 3..4 ps | 3..7 ps | 15..25 ps | 34 ps | 222 ps |
| audio PLL, VCO 1622 MHz (used by the driver) | 4 ps | 3..9 ps | 22..33 ps | 40 ps | 223..228 ps |
| audio PLL, VCO 811 MHz (choice of the clock driver) | 5 ps | 8..12 ps | 29..38 ps | 79..81 ps | 173..177 ps |
| `pll_sys`, fractional divider 8.138 | 3 ps | 3..12 ps | 42..98 ps | 184 ps | 1510 ps |

The period jitter of about 200 ps is probably mostly noise of the scope, which may also
limit the other values of the PLL.

The spectrum matters more than the sum, since lines are more audible than noise. A clock
at the sampling rate takes every 512th edge, so lines above the audio band fold into it.
Levels are the sidebands of a full-scale tone of 20 kHz:

- **CS2000:** noise floor 150 fs/√Hz up to 24 kHz, about 1100 fs/√Hz when sampled at 48 kHz.
  Lines of 20..30 ps near 340 and 847 kHz, which move with the ratio (−116..−111 dB).
- **Audio PLL:** 72..84 fs/√Hz (1573 and 1622 MHz), 180..250 fs/√Hz when sampled at 48 kHz;
  no line of its own above −120 dB, also while it is steered.
- **Fractional divider:** a line of 1.1 ns at 3.39 MHz, which folds to about 16 kHz (−80 dB).
  Not suitable for audio.

Audio was bit-exact on 8 channels over the internal loopback at 44.1, 48, 96 and 192 kHz
(runs of 4..12 s), also during a step of 50 ppm and while steering to PTP. The phase error
against PTP is the same as with the CS2000 (284 ns rms in 60 s, against 242..312 ns), so
probably the timestamps of BLS limit it, not the clock.

Still open: jitter with CPU, network and I2S load, at 22.5792 and 16.384 MHz and on
the AES outputs; wander below 60 Hz; a second board; the same comparison for the
CS2500. For the next revision:

- **Series resistors** at CLK_OUT and GPIO4, or a multiplexer: today only the software
  keeps the two outputs from driving against each other.
- The synthesizer might be dispensable, see the next section.

#### Following an AES input

Measured on 2026-12-23 on the same board: `aes42hat-ptpd` steers the audio PLL by the phase of
an AES input, which the controller measures. Source: CMD 42 on input A, running freely, time
constant 5 s. Phase error as the servo sees it, with the prototype:

| Rate | rms | max | Duration | Drift of the phase |
|---|---|---|---|---|
| 48 kHz | 17 ns | 81 ns | 98 s | 0.000 ppm in 45 s (final version) |
| 96 kHz, 12 s of it with 4 busy loops on the 4 cores | 33 ns | 96 ns | 26 s | 0.008 ppm in 10 s |
| 192 kHz | 19 ns | 130 ns | 26 s | 0.000 ppm in 10 s |

With a time constant of 12 s: 31 ns rms at 48 kHz; with 2 s, the loop is unstable there, since the
measurement window alone takes 256 ms. The CS2000, locked to the same input at 48 kHz, drifted by
0.535 ppm in 15 s.

Jitter of MCLK at 48 kHz, rms, measured as above:

| MCLK from | 60..700 Hz | 0.7..10 kHz | 10..100 kHz | 0.1..1.4 MHz | Largest line up to 24 kHz |
|---|---|---|---|---|---|
| CS2000, locked to AES A | 18..35 ps | 11..14 ps | 72..78 ps | 179..183 ps | 15 ps at 310 Hz (−117 dB) |
| audio PLL, steered to AES A | 3..5 ps | 3..12 ps | 16..30 ps | 36..38 ps | 3.5 ps at 290 Hz (−130 dB) |

So the steering adds nothing visible to the jitter of the PLL. Still open: other sources, in
particular with jitter; offsets beyond about 40 ppm (simulated only, up to 250 ppm); long runs.

### Omitting the clock synthesizer (idea)

If the external 10 MHz reference isn't needed, a future version could do without the
synthesizer: the controller does all phase comparisons, and a program on the host
steers the audio PLL that makes MCLK, also when one of the AES inputs is the clock source.
On the Pi 5 and CM5, `aes42hat-ptpd` does this since 2026-12-23 for AES sources, see
"Following an AES input" above, and for PTP, except that the Pi takes the timestamps there.
Only the word clock input still needs the synthesizer on these hosts.

In favour:

- The controller already measures the phase of every AES input against the transmitted
  signal, relative to MCLK.
- The PLL has less jitter than the CS2000, and it can be steered during operation in
  steps of 0.002..0.004 ppm without a disturbance.
- The loop is under our control: bandwidth, holdover, and an exact ratio, i.e. no "Phase drift
  in hybrid mode" as long as the servo holds the phase.
- RXCKO → RCLK is no longer needed, nor is GPCLK2.

To be solved:

- **Word clock input:** the controller has to measure its phase, too. RCLK could go to
  `CLKIN` directly instead of through the synthesizer's AUX_OUT; this gives the
  frequency today, but no phase. See "PPS input for the controller" for a capture input on
  FTM0 CH1, which requires moving the transmit delay to an MRT channel.
- **ACLK:** it comes from AUX_OUT. To be checked: whether anything else needs it.
- **Jitter tolerance** of the servo with sources that have more jitter than the CMD 42.
- **Start:** without MCLK, the receivers have no reference. MCLK is only there once
  the driver runs; the servo pulls in from there. Without the servo, an AES source couldn't be
  followed at all, while today the CS2000 takes over.
- **Other hosts:** it takes a host with a finely adjustable, clean clock on GPIO4. The Pi 4
  and older are untested in this respect, and depend on the synthesizer today. So it has to stay
  as an option as long as they are to be supported.
- **Standalone operation without a Pi:** the configuration "power supply and
  synchronizer" (see below) needs a local clock. Without the synthesizer, at least an audio
  crystal oscillator would be needed for it.

The trial on rev 0.2 went well, so for the Pi 5 and CM5 the synthesizer can become an option that
is only fitted for the 10 MHz reference, the word clock input (until the controller measures
its phase) and other hosts.

## PPS input for the controller (not decided)

Goal: lock the transmit clock to a PPS from a GPS receiver or GPSDO, or from
the CM5 PHY's SYNC_OUT (PTP). Today the Pi compares the PPS with BLS through
GPIO timestamps and PTP clock reads. A test against SYNC_OUT on the scope
measured 250 ns rms, plus a constant offset of 41.6 µs that has to be
calibrated. A capture in the controller's FTM0 timebase, interpolated between
the neighbouring BLS captures, would bring this down to tens of ns.

Only FTM0 channel 1 can be made available: CH0 captures BLS, CH2..CH5 the INTx
signals, and FTM1 drives MODA..MODD. The firmware uses CH1 internally, without a
pin, see the next paragraph. As an input, CH1 can use pin P0_18 (MISO), P1_2 (~CSC) or P0_16
(MODB).

**Firmware change needed for CH1:** its compare function delays the transmit block
sequences by 70 µs after BLS (`Clkmgr`, see "SPI transfer scheduling" in
[fw/Readme.md](../fw/Readme.md)). When CH1 is used to measure the phase of an external word
clock input (or of a PPS), this delay has to move to a channel of the multi-rate timer
(MRT), which the firmware doesn't use yet. The MRT counts from its start, not from the
captured BLS edge, so the time elapsed since that edge has to be subtracted. Not tried
yet; check for overruns of the transmit blocks at 192 kHz afterwards.

Two options for the input:

- **Dedicated PPS input on FTM0 CH1** (proposal). Free one of the three pins by
  moving its function: MISO and ~CSC can be moved through the switch matrix,
  MODB can only move to P1_9. Input stage:
  - Schmitt trigger with hysteresis;
  - high impedance, with jumper-selectable termination (50/75 Ω), so that weak
    sources like SYNC_OUT are not loaded;
  - 5 V tolerant, threshold around 1.2..1.5 V. The GPSDO PPS at hand gives
    2.2 V high.

  Sources: a coax connector for GPS receivers and GPSDOs, and a header pin for
  the CM5 SYNC_OUT or a Pi GPIO. The controller measures; the Pi runs the loop
  and steers GPCLK2 → RCLK. RCLK and ACLK keep their present roles.
- **Swap TP9 (PIO0_9) and MISO (PIO0_18)**, so that FTM0 CH1 timestamps the
  divided ACLK (CLKOUT), and route a PPS through J94 → RCLK → CS2000 AUX_OUT →
  ACLK. Drawbacks:
  - RCLK is then occupied by the PPS and can't carry GPCLK2 as the actuator;
  - ACLK no longer carries the 10 MHz reference for the receivers;
  - the only free FTM0 channel is used up.

  The RCLK frequency measurement already works without CH1 (pin interrupt →
  DMA copies the FTM0 count).

### Pin plan for the dedicated PPS input

The PPS needs one of the FTM0 CH1 pins. Two of them carry SPI0 functions that
the switch matrix can move to any digital pin:

- P0_18: SPI0_MISO, the shared data line from the four SRC4392.
- P1_2: SPI0_SSEL2 (~CSC), the hardware chip select of transceiver C.

P0_16 carries MODB (FTM1 CH1), which can only move to P1_9.

Two digital pins can be recovered to take over MISO or ~CSC:

1. **PIO0_9 (TP9).** It only carries CLKOUT for the RCLK measurement. The pin
   interrupt sees CLKOUT just as well on the unbonded PIO1_11 (tested, see
   fw/Readme.md), so the measurement doesn't need the pin. This is the TP9 ↔
   MISO swap, but the freed P0_18 takes the PPS instead of the divided ACLK.
2. **PIO0_8.** It becomes free if the MCLK → XTALIN path (R92, R90, C90) is
   dropped. As a digital pin, PIO0_8 is 5 V tolerant with configurable
   hysteresis; it is not 5 V tolerant only in oscillator mode.

Proposal: move MISO to PIO0_9 and put the PPS on P0_18. Dropping the MCLK
path frees PIO0_8 as well, for example for selecting the PPS source. PIO0_8
and PIO0_9 carry oscillator circuitry in the pad; as digital pins the
datasheet doesn't restrict them, but check the layout for MISO, which comes
from four chips.

The MCLK → XTALIN path (MCLK → R92 3k9 → R90 3k9 to ground → C90 100 pF →
PIO0_8) does work: datasheet section 14.2.2, "target mode". Measured
2026-12-21:

| Setting | MCLK / frame rate (expected 512) |
|---|---|
| Oscillator on, BYPASS = 0, FREQRANGE = 15..25 MHz | 511.999991 (exact) |
| BYPASS = 1, as the firmware presets | 511.99967 (−0.64 ppm, edges missed) |

Notes on the path:

- The firmware doesn't use MCLK; the system oscillator is powered down.
- EXTCLKSEL can select either the system oscillator (MCLK) or CLKIN (ACLK),
  never both. So MCLK would only be usable at the expense of ACLK.
- If the path is kept: the divider gives about 1.65 V swing, above the
  recommended 0.28..1.4 V. With R90 = 2k7 it would be about 1.35 V.

## Wordclock input J94

- **Add hysteresis.** The SN74LV1T125 switches at about 1.1 V at J94 without
  noticeable hysteresis. Near the threshold, edges are counted twice (square
  wave 1.08..1.14 V, sine 1.2..1.32 V peak).
- **Bandwidth.** RCLK is detected up to 30 MHz but not at 40 or 50 MHz,
  probably because R94 (1k5) forms a low-pass with the input capacitance of D94
  and U6. This is enough for the CS2000 (CLK_IN up to 30 MHz); check it if a
  successor accepts higher CLK_IN rates.
- **Weak sources.** The CM5 SYNC_OUT can't drive the 75 Ω termination
  (R96 || R97).

## Standalone operation without a Pi (idea)

Goal: use the card as a power supply for up to 4 microphones, without a Pi. A
jumper on the SWD header J8 selects the configuration. Nothing of this is
implemented or tested yet, except where noted.

### Selection by jumper on J8

J8 has SWCLK on pin 1, ground on pin 2 and SWDIO on pin 3, so a jumper fits on
1-2 or 2-3: two configurations, plus "none".

- The CPU can read both pins while they keep their debug function (UM11607,
  section 13.5; checked on rev 0.2: PIN0 shows the level of SWCLK while the
  probe uses it). Without the jumper, debugging works as before.
- The firmware must enable the pull-ups: they are off after its start (IOCON
  of PIO0_2 and PIO0_3 reads 0xA0), although UM11607 calls the pins pulled up.
- Read the pins once after reset, and require a steady low (e.g. 100 ms). Never
  drive them or turn off the debug function.
- To be checked: whether an idle debug probe holds one of the lines low and
  looks like a jumper.
- With a Pi, the setting only applies until the driver writes its own.

### Configurations

1. **Power supply:** phantom power on and direct loopback from the line input
   (EXTLOOP = 3) on all channels. The signal passes unchanged, including
   channel status and user data; the microphones run on their own clocks. This
   should need neither MCLK nor I2C. To be checked: whether the SRC4392 accepts
   its settings through SPI without MCLK.
2. **Power supply and synchronizer:** phantom power on, loopback from after
   the SRC (EXTLOOP = 1) on all channels, with automatic bypass of the SRC, and
   mode 2 synchronization. The local clock follows the wordclock input, or is
   generated locally at 48 kHz if there is none. This needs in the firmware:
   - I2C controller mode, to configure the CS2000. Its automatic source
     selection changes between CLK_IN and a second, fixed ratio by itself.
   - Measuring the wordclock and setting the ratio for the rates other than
     48 kHz.
   - The decision when to bypass the SRC, which the Linux driver takes today,
     and only for the path to the Pi. For the output, the transmitter has to
     change between SRC and receiver (EXTLOOP 1 and 2).
   - Channel status for the output; the user data of the microphone is lost
     unless it is copied.

   Mode 2 synchronization only works for microphones set to the local rate;
   the others go through the SRC.

### Changes to the hardware

1. **U4 enable:** EN1 and EN2 are on +3.3VP, which comes from the Pi. Enable U4
   without the Pi, but without feeding 5 V into +3.3VP. The enable inputs
   themselves tolerate 5 V (PAM2306: up to VIN + 0.3 V).
2. **~RESET:** R5 pulls it low, so without a Pi the controller and the SRC4392
   stay in reset. Release it without the Pi, with a delay after power-up.
3. **SDA and SCL:** the board has no pull-ups and relies on those of the Pi.
   Add some to +3.3V, weak enough to work in parallel with the Pi's.
4. **~WIEN:** goes only to the Pi and floats without it. Add a pull-down, so
   that the wordclock input is enabled.
5. **J8:** label the two jumper positions.

Rev 0.2 could be tried with a plug on the Pi header: 5 V supply, +3.3VP
(pin 1) to 5 V, ~RESET (pin 32) through 2k2 to 5 V (about 3.2 V with R5; the
SRC4392 allows VIO + 0.3 V). Check first that U3 (AT24CS32), which is also on
+3.3VP, tolerates 5 V. **Never connect +3.3VP to 5 V with a Pi fitted: this
would put 5 V on its 3.3 V supply.** Configuration 2 additionally needs ~WIEN
(pin 29) to ground, and pull-ups from SDA and SCL to the board's own +3.3V, not
to +3.3VP.
