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
    falls back to the static ratio.
- **TODO: phase drift in hybrid mode.** Repeat this with a CS2500 to see if the
  problem persists. Locked to an AES input (RXCKO of A, source ATS-2, 48 kHz), the
  CS2000's MCLK sometimes runs slightly faster than the exact ratio:

  | Measured | RXCKO divider | Drift of MCLK |
  |---|---|---|
  | 2026-12-21, morning | /8 | +0.27..+0.43 ppm |
  | 2026-12-21, afternoon | /8 | +0.0001 ±0.0002 ppm over 5 minutes, i.e. phase-locked |
  | 2026-12-21, afternoon | /1, /2, /4 | +0.015..+0.03 ppm |
  | 2026-12-23 | /1, /2, /4, /8 | mostly +0.1..+0.5 ppm, in irregular steps, always in the same direction |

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
  - If it persists: put GPCLK2 on RCLK also for AES sources, and steer it by the
    phase of the AES input, as `aes42hat-ptpd` does for PTP.
- **THAT7200** as a further option, if it is ever released.

## PPS input for the controller (not decided)

Goal: lock the transmit clock to a PPS from a GPS receiver or GPSDO, or from
the CM5 PHY's SYNC_OUT (PTP). Today the Pi compares the PPS with BLS through
GPIO timestamps and PTP clock reads. A test against SYNC_OUT on the scope
measured 250 ns rms, plus a constant offset of 41.6 µs that has to be
calibrated. A capture in the controller's FTM0 timebase, interpolated between
the neighbouring BLS captures, would bring this down to tens of ns.

Only FTM0 channel 1 is free: CH0 captures BLS, CH2..CH5 the INTx signals, and
FTM1 drives MODA..MODD. CH1 can use pin P0_18 (MISO), P1_2 (~CSC) or P0_16
(MODB). Two options:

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
