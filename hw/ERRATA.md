# AES42HAT hardware errata

Known problems of each hardware design revision, with workarounds and what to
change in the next revision. Revision = `rev` in the schematic title block.

## Rev 0.2 (schematic dated 2024-05-17)

### E1: Injection locking of the crystal oscillator to the 10 MHz reference is too weak

**Circuit:** The clock synthesizer's (CS2000) crystal Y1 (10 MHz) is
injection-locked to the external reference at J93 "Ref": J93 → C93 1n → node
with R93 51R and D93 (BAV99T, antiparallel clamp to GND) → C94 → XTI. Load
capacitors C91 and C92 are 10p each; C94 is 2p.

**Problem:** With the values as designed, Y1 runs +32.6 ppm fast when
free-running, and the coupling via C94 = 2p is too weak. Below about 0 dBm
there is no lock at all, and 0 dBm only locks within roughly −2..+4 ppm of the
free-running frequency. A reference at nominal 10 MHz therefore doesn't lock
reliably.

**Fix verified on one board (2026-12-21):** C92 removed, C91 = 30p, C94 = 30p,
D93 left fitted. Results:

- Y1 free-running at −9.4 ppm.
- At nominal 0 ppm, a GPSDO 10 MHz output connected straight to J93 locks
  within seconds.
- Measured with an HP 8663A, starting from free-running each time (RF off
  before each point, edges to 0.5 ppm; ppm from nominal 10 MHz):

  | Level | Lock range | Relative to free-running |
  |---|---|---|
  | −10 dBm | −11.3 .. −6.3 ppm | −1.9 / +3.1 |
  | −7 dBm | −11.9 .. −4.7 ppm | −2.5 / +4.7 |
  | −4 dBm | −12.8 .. −1.2 ppm | −3.4 / +8.2 |
  | −1 dBm | −13.8 .. +5.8 ppm | −4.4 / +15.2 |
  | +2 dBm | −15.0 .. +14.8 ppm | −5.6 / +24.2 |
  | +5 dBm | −16.9 .. +29.7 ppm | −7.5 / +39.1 |
  | +8 dBm | −19.4 .. > +40.6 ppm | −10.0 / > +50 |
  | +11 dBm | −21.6 .. > +40.6 ppm | −12.2 / > +50 |
  | +16 dBm | −23.5 .. > +40.6 ppm | −14.1 / > +50 |

**Remaining limitations:**

- The lock range is asymmetric even at low levels: much wider above the
  free-running frequency than below it.
- Below free-running, the range stops growing from about +11 dBm (−12..−14
  ppm), probably because of the D93 clamp.
- ±20 ppm around nominal needs about +9 dBm.

**For the next revision:**

- Fit the modified values: C92 not fitted, C91 = C94 ≈ 30p.
- Choose the load so that free-running sits somewhat below nominal. The lock
  range is wider upward, so this centres it better on nominal.
- Check whether D93 is needed or can be dimensioned for a higher clamp level.
- Specify the crystal's load capacitance (the Y1 type is not documented) and
  the required reference level.

### E2: Channels B and D lose a bit at quad rate (192 kHz) on the Raspberry Pi

**Circuit:** The I2S data from Port A of the SRC4392 for channels B and D
doesn't reach the Pi directly:

- SDI1 (GPIO22, net IN1): U20 SDOUTA → R25 1k5 → IN1, also to U20 pin 7 (RX4+).
- SDI3 (GPIO26, net IN3): U40 SDOUTA → R45 1k5 → IN3, also to U10 pin 7 (RX4+).

Channels A and C (SDI0, SDI2) come straight from SDOUTA of U10 and U30. The
resistors and the RX4+ connections are there for the BeagleY-AI, whose I2S
pins are assigned differently: there the host drives these header pins, and
SDOUTA can't be switched to high impedance (only forced low by AMUTE), so the
resistor limits the current of the two drivers against each other.

**Problem:** At quad rate the bit clock is 12.288 MHz (40 ns half period).
1.5 kΩ into the capacitance of the Pi pin, the trace and RX4+ delays the data
edge so much that, together with the SRC4392's output delay (up to 10 ns),
the Pi samples the bit too late. Measured 2026-12-21 with INTLOOP on all
channels (firmware 5, MCLK 24.576 MHz):

- 48 and 96 kHz: all 8 channels bit-exact.
- 192 kHz: A and C bit-exact; B and D arrive shifted right by one bit.

The direction (SRC → Pi) and the cause follow from the circuit; neither a
scope measurement of the edges nor a rework has confirmed them yet.

**Fix for boards used with the Raspberry Pi only (not yet verified):**
replace R25 and R45 with 0 Ω. On the Pi these header pins are inputs, so
SDOUTA doesn't drive against anything. This gives up the BeagleY-AI
compatibility of the board. A board for the BeagleY-AI keeps 1k5 and is
presumably limited to double rate on channels B and D as well (not tested).

How to resolve this in the next revision is still open.
