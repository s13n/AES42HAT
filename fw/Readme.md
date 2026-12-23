# AES42HAT firmware

The AES42HAT uses the LPC865M201 as a local control processor (U1). The firmware
for this MCU is contained in this folder here.

The control processor has a number of responsibilities on the AES42HAT:

- Initialize the board
- Collect the user bit and control/status bit data from the AES Receivers (U10,
  U20, U30, U40) via SPI, and present them to the Host processor via I2C.
- Receive the user bit and control/status bit data for the AES Transmitters (U10,
  U20, U30, U40) from the host via I2C, and set them via SPI.
- Measure the relative clock phases between the AES Transmitters, and each of
  the AES Receivers, to support AES42 Mode 2 synchronization.
- Manage phantom powering and remote control of an AES42 compatible source.

The details are described in the succeeding chapters here.

## General control processor operation

The control processor is mainly used for configuring the transceiver chips, and
for handling the channel status and user bits of the AES3 / AES42 signals. This
is important since AES42 makes full use of those bits, and it greatly helps a
host processor when this side-band information handling is offloaded into a
specialized processor.

### Handling of C and U bits

The transceiver chips U10, U20, U30 and U40 have a double-buffered memory for
the entire C and U bit information for both receiver and transmitter side. The
buffers can be accessed through the SPI control port. The speed of the SPI port
is sufficient for keeping up with the data rate of 4 transceivers operating in
parallel in both directions (using the I2C bus mode instead wouldn't provide
enough speed). The control processor is intended to read the incoming data on
all channels once for every block of 192 samples. Optionally, it should also be
able to write the outgoing data for all 4 channels for every block of 192
samples, too.

The transmitters are all synchronized to the same clock, therefore the data
blocks can be written in common. The trigger (interrupt) for writing new blocks
comes from the BLS signal. For each trigger, 192 * 8 * 2 bits = 3072 bits = 384
bytes must be written if all channels are to be covered. This is because there
are separate blocks of 192 bits for each of 8 subchannels' C and U bits.

The receivers are clocked individually, and each may operate at a different
frequency. Therefore the data transfer is triggered separately for each. With
each trigger, 768 bits = 96 bytes must be read. The trigger comes from the INT
signal of the respective transceiver, which must be programmed to fire once per
received block.

This means that 5 independent trigger sources compete for SPI bandwidth,
requiring arbitration. The worst case occurs at the highest sampling rates of
~200 kHz for both receivers and transmitters, which leads to a total net data
rate of 800 kByte/s, or 6.4 MBit/s. In practice, the clock rate of the SPI port
will therefore need to be 10 .. 30 MBit/s, which is within the capability of
both the control processor and the transceiver chips.

The SPI interface in the control processor supports DMA, which is useful in this
scenario, to relieve the CPU of handling the actual data transfer.

Note that all 5 trigger signals (BLS, INTA, INTB, INTC, INTD) are connected to
support time stamping with FTM0. This permits phase measurements (see below), as
well as frequency measurements. FTM0 has 6 channels, of which 5 are used for
this purpose, and channel 1 for delaying the transmit block sequences (see below).

#### SPI transfer scheduling

SPI0 is shared by all four SRC4392, so the transfers compete for it:

- **Transmit blocks** (trigger: BLS, delayed by 70 µs). For every block, the C and
  U data of all four channels are written, one chip after the other, whether
  they have changed or not. So the full load is the normal case, and a wrong
  byte in a chip is corrected with the next block. A channel is left out while
  the host accesses its data; the chip then repeats the last block.

  The delay (compare channel 1 of FTM0) keeps the writes away from the time at
  which the chips copy their UA to their TA buffers. That happens around the
  block start, which is 1.5 frames after the rising BLS edge (data sheet, figure
  66; see "Phase detection"): the TBTI interrupt came after 1.3 to 1.7 frames on
  all chips at 32 to 192 kHz, i.e. after 54 µs at most. It is a copy, not a swap
  of two buffers: data written once stays readable in the UA buffers. That transfer is also disabled during a
  write (TXBTD), so that no half written block is sent, should a write ever be
  late. Without the delay, this would block every transfer of channel A.
- **Receive blocks** (trigger: INT of the respective SRC4392). The receivers are
  independent, so there are four triggers that can occur at different times and
  rates. Each causes a read of the C and U data of that channel.
- **Register accesses** to any of the four chips, in between.

Each trigger schedules its transfer, which waits until SPI0 is free. A transfer
must complete before the next trigger of the same kind arrives, i.e. within one
block period (192 frames: 4 ms at 48 kHz, 1 ms at 192 kHz). This avoids having
to suspend the SRC4392's own buffer transfers on the receive side (RXBTD).

The unit of scheduling is a *sequence*, not a single SPI transaction. Each
SRC4392 has one page register (0x7F) for all purposes (page 0 control
registers, page 1 receiver C/U buffers, page 2 transmitter C/U buffers), so a
sequence comprises selecting the page, transferring the data and switching back
to page 0, and must not be interleaved with another sequence for the same chip.
Sequences for different chips have separate chip selects and page registers.

Every operation type (transmit block, receive block, register access) needs its
own queue entry per chip, so that one trigger cannot interfere with the pending
operation of another. If a trigger arrives while its previous operation is still
pending, it is not queued a second time; the condition is counted as an overrun.

#### DMA-driven SPI sequences

The per-transaction overhead of queueing each SPI transaction separately (about
45 µs in the Debug build, from enqueueing to the completion handler) would
exceed the budget at high sample rates: a transmit and a receive block for four
chips take some 30 transactions. Therefore each sequence runs entirely under DMA
control, using two chains of linked DMA descriptors, one for the SPI transmit
channel and one for the receive channel. The CPU only starts the chains, and
handles the completion interrupt.

Each SRC4392 transaction consists of a command byte (R/W bit and register
address), a don't-care byte, and the data bytes, with chip select held low
throughout (see the SRC4392 data sheet, figure 75). The transmit chain feeds the
SPI as follows:

- Frames that need control bits (chip select, frame length, RXIGNORE, EOT) are
  32-bit words written to TXDATCTL. This applies to the header bytes, and to the
  last data byte of each transaction, which carries EOT so that chip select is
  deasserted at the end of the transaction.
- A write to TXDATCTL also sets the control bits in TXCTL, which then apply to
  subsequent writes to TXDAT. Hence data bytes in between can be plain bytes
  written to TXDAT, taken directly from the SPI side buffer (see below).
- For reads, all data frames but the last are identical, so the chain can send
  the same TXDATCTL word repeatedly, without needing memory per byte.

The receive chain distributes the received bytes. RXIGNORE is set for header
frames, so only data bytes arrive. Each sequence ends with a one-byte read,
whose completion indicates that the SPI bus has really finished the sequence.

#### SPI speed of the SRC4392's transmit buffers

The SRC4392 is specified for SPI clocks up to 40 MHz, but its transmit C and U
buffers (page 2) are slower. Written too fast, single bytes take the value of
the following byte in the transfer. As left and right subchannel alternate in
the buffers, this doesn't show while both carry the same data.

The limit follows the frame rate: the chip apparently accesses these buffers in
time slots of 1/64 frame, i.e. one period of BCK. Bytes must not arrive faster
than that, and the chip select must stay asserted for up to one slot after the
last byte of a write, else that byte is lost. The time for which the chip select
is inactive between two transactions with the same chip doesn't matter. Measured
on all four chips (2026-12-22), writing known data and reading it back slowly
over SWD:

| Frame rate | 1/64 frame | Hold time after the last byte: errors / none | Time per byte: errors / none |
|---|---|---|---|
| 32 kHz | 0.49 µs | 0.40 / 0.47 µs | 0.40 / 0.53 µs |
| 48 kHz | 0.33 µs | 0.25 / 0.27 µs | 0.27 / 0.40 µs |
| 96 kHz | 0.16 µs | 0.07 / 0.13 µs | none at 0.27 µs |
| 192 kHz | 0.08 µs | none at 0.07 µs | none at 0.27 µs |

The firmware therefore writes page 2 at 10 MHz (0.8 µs per byte) at single rate
and at 15 MHz (0.53 µs) at double and quad rate, and holds the chip select for 15
SPI clocks (DLY.POST_DELAY) after the last byte.

The control registers and the receive buffers (page 1) are not affected. They are
accessed at 30 MHz. Verified for page 1 with a CMD 42 in pure mode at 44.1, 48,
88.2, 96, 176.4 and 192 kHz (command 5, local rate 48 kHz), and at 44.1 and
192 kHz also with local rates of 32 and 192 kHz: 250 blocks each, without errors
or missed blocks.

The firmware doesn't read page 2. Should that be needed: reads need nearly two
slots per byte, otherwise the previous byte is read again. The first byte is the
most critical one. Starting at 0x7F and discarding that byte helps, as the
address wraps to 0x00 (undocumented); about 1.6 slots per byte are enough then.

From the number of bytes, a transmit block takes about 0.1 ms per chip at single
rate and 0.08 ms above. A receive block takes 43 µs (measured). At 192 kHz with all
inputs at 216 kHz, receiving takes about 20 % of the time, and all four transmit
blocks fit into a block period in addition.

Properties of the LPC865 SPI and DMA, as determined on the target, that the
implementation relies on:

- The registers of all four SRC4392 can be accessed error-free up to SCK = 30 MHz
  (60 MHz FRO / 2); for the transmit C and U buffers see above.
  At 60 MHz reads fail (the SRC4392 is specified up to 40 MHz).
- A write to TXCTL also affects a frame still waiting in TXDAT. Control bits
  may thus only be changed through TXCTL after TXRDY indicates the previous frame
  has left TXDAT.
- EOT set through TXCTL after the last frame has been written comes too late
  when SCK is fast relative to the CPU. EOT must accompany the last frame in
  TXDATCTL.
- Without EOT, the master stalls with chip select asserted. STAT.ENDTRANSFER
  ends the transfer after any data still pending has been sent.
- DMA descriptors hold the address of the *last* element of a buffer, not the
  end address.
- A DMA write to TXCTL within a transmit chain prevents the following TXDAT
  requests from being served (cause unknown). Chains therefore write control
  bits only through TXDATCTL.

#### SPI side and host side buffers

For each channel there are separate buffers for the SPI side and the host side:

- The **SPI side buffer** is laid out to suit the DMA: received bytes as they
  arrive, data to be transmitted as plain bytes, plus the TXDATCTL words for the
  headers and the last data byte.
- The **host side buffer** holds only the C and U data, and is accessed by the
  host via I2C.

In the receive direction, the CPU copies the data from the SPI side buffer to
the host side buffer in the completion interrupt of each receive sequence, and
compares it in the process. This is the basis for change detection: a change in
the received C or U data from one block to the next can be signalled to the host
by an interrupt (a later development step). Some channel status bytes may change
with every block, depending on the source (CRC, local sample address, time of
day), so the comparison needs a mask of the bytes that count. Since the copy
happens before the next sequence starts, one or two SPI side receive buffers can
serve all four channels.

In the transmit direction, the CPU copies data from the host side buffer to the
SPI side buffer when the host has changed it, and builds the TXDATCTL word for
the last data byte in the process.

While the host accesses a channel's host side buffer, copying for that channel
is suspended, similar to RXBTD/TXBTD in the SRC4392. The SPI side continues to
transfer every block. When the host is done, copying resumes, and the first
comparison detects all changes accumulated in the meantime (a change that was
reverted in the meantime is not seen). Suspension may be explicit (a hold bit
per channel, set and cleared by the host, which allows consistent reads across
several I2C transactions) or implicit (for the duration of an I2C transaction to
the channel's address). Implicit suspension was chosen: a consistent set of C
and U data is read in a single I2C transaction.

The implementation is in module `srcbus`, used by `Channel` and `Clkmgr`.

Each receive sequence starts by reading the receiver status registers
0x12..0x15, then the SRC's ratio 0x32..0x33 (input to output rate, 5.11 bits,
firmware 13); the host reads both through the register passthrough. The former
also clears the receive interrupt (RBTI, configured level
active, and the errors, see "Receive errors"): the INT pin is released, so the level sensitive pin interrupt, which is
disabled while the sequence runs and re-enabled at its completion, fires once per
block (verified on the target: 250 receive sequences per second at 48 kHz).

### Receive errors

The SRC4392 sets a receiver status bit only if it is enabled as an interrupt
source. The data sheet is ambiguous about it; verified for PARITY with an ATS-2 sending
parity errors: 0x14 bit 6 stayed 0 with 0x16 = 0x01, and was set with 0x16 = 0x41.
So up to firmware 13, UNLOCK was evaluated, but never set. Firmware 14 enables PARITY, BPERR,
UNLOCK, VBIT (0x16 = 0x75) and OSLIP (0x17 = 0x01), which then share the INT pin
with the block start. The status read first in the receive sequence tells what
caused the interrupt (`Channel::rxStatus()`):

- PARITY, BPERR, UNLOCK: the reception is faulty. The block's phase, channel status
  and user data are discarded.
- VBIT, OSLIP: only counted. Channel status and user data are used, but not the
  phase of this block, since the edge captured may not be that of the block start.
- After any of them, the pin interrupt stays off for 1..2 transmit blocks:
  errors in every subframe would else cause interrupts at that rate, at the expense of
  the other channels. The first capture afterwards may be old and isn't used.
- A source may mark all its samples as invalid. VBIT is therefore masked for 250
  blocks after each report, so it costs a few blocks per second at most.
- Without a signal, i.e. after UNLOCK until the next block, nothing is counted: a
  change of MCLK also makes the receiver report BPERR and UNLOCK.

Tested with an ATS-2 (2026-12-23): continuous parity errors make phase and deviation
invalid, and both return by themselves when the errors end; samples marked as invalid are
reported about once per second, with the phase staying valid. Unplugged or
interrupted: one BPERR and UNLOCK.

Firmware 14 got the deviation wrong, at its limit of +327.67 ppm, in each window with
such a pause: 3 or 4 blocks aren't measured then, longer than the 8.7 ms after which the
FTM wraps, so the gap passed for 1 or 2 blocks about 10 % too short. Firmware 15 times
the blocks with a 32 bit count, extended by the reference periods, and bridges the pause.
Leaving it out made these windows read 3 to 5 ppm too low, presumably as the drift of the
FTM clock cancels only if receiver and reference cover the same time.
Tested with samples marked as invalid: 43 pauses in 40 s, deviation +7.3..+10.4 ppm throughout.

### Automatic mute

Firmware 16 can mute the received signal while it isn't usable audio, for each reason
in the channel's register 0x2B; 0x2C tells which are in effect:

- No lock: the chip does it (RXAMLL, 0x0E bit 3), and only for this reason. It
  zeroes the output of the DIR.
- Non-audio: channel status byte 0 bit 1 of either subchannel, or register 0x12, where the
  chip reports IEC 61937 and DTS streams it recognizes. Unmuted after 2 good blocks of
  audio. After a loss of lock, the signal stays muted for as long, as the chip
  unmutes before the first channel status (reported as "waiting"). With the no lock mute
  off, that only starts with the first block.
- Invalid samples: VBIT. While muted, VBIT is masked for 20 blocks only (at single
  rate, more at higher rates) instead of 250; without another report within 6
  blocks after that, the signal is unmuted, about 0.1 s after the last one.

The latter two use AMUTE and TXMUTE, like the mute at 0x21: port A, unless it outputs its own
input, and the transmitter with EXTLOOP = 1 or 2. The GPO pins can signal
non-audio and non-valid data, but aren't wired to the MUTE pins on the board.

Tested with an ATS-2 (2026-12-23), 48 kHz, tone at -12 dBFS: 157 us from the interrupt by an
invalid sample to the end of the register write that mutes, against 139 samples (2.9 ms)
of delay in the SRC. With another error just before, the interrupt pause adds
up to 2 blocks. Loss of signal: the SRC fades out by itself; with the SRC bypassed, port A
stays at the level of the tone without RXAMLL, and is zero with it. Not tested: a real
data stream, and the detection by register 0x12.

CSCRC isn't enabled: some sources never send a right CRCC, and the host can check
it from the data.

Open points:

- Whether the DMA could be triggered directly by the block triggers. This would
  conflict with the arbitration, so for now the CPU starts each sequence.
- RAM: 8 kB in total. Descriptor chains can be shared between chips and patched
  (chip select bits) before starting a sequence, to save memory.

### Transceiver configuration

The control processor configures the transceiver chips according to the desired
operation mode. This is determined by the host processor, which uses the I2C
interface to set the operation mode by writing control data to the control
processor. The control processor then configures the transceivers accordingly
via SPI0.

### Other functions

The control processor monitors the phantom voltage of all 4 channels using its
ADC (inputs ADC_0 .. ADC_3). It can report the values to the host via the I2C
interface. A significant deviation from the nominal values of 10V or 12V
indicates a hardware problem.

The phantom voltage at the centre tap of each output transformer reaches the
ADC through a divider of 48.7 kΩ and 12 kΩ (PVA..PVD), i.e. 12 V become
2.37 V, and the range ends at about 16.7 V with VREFP = 3.3 V as reference.
The wake-up timer, clocked from the low power oscillator, triggers a
measurement about once per second (measured: every 1.06 s); a handler in
thread context converts all four channels in one software triggered sequence.
The results are available in board control registers (channel block offset 0x03) as 8-bit values
in units of 0.1 V. Their accuracy depends on VREFP and the resistor tolerances,
which is good enough to detect faults (measured: 10.0..10.1 V on all channels
with phantom power on).

Where the controller has phantom power switched on (PHANTOM set, PASSTHRU not
set), each measurement is checked against 10 V ± 0.5 V, the value AES42
specifies at the source. A deviation sets PHANTOM_FAULT in the channel's
service request detail byte (see 0x75). The first two measurements after
switching on are skipped, so the rising voltage doesn't cause a false alarm.
Under host control (PASSTHRU), the firmware doesn't know whether phantom power
is on, so there is no check. The bit is latched, so that a short fault isn't
lost. A channel is only measured while no remote control pulses are being sent
(the current and the previous bit period are a break); otherwise its previous
value is kept and the measurement is repeated after about 2 ms.

CMPVREF is not enabled in the switch matrix, as it would
share PIO0_6 with ADC_1 (PVB).

Host communication, microphone synchronization and remote control are described
below in their respective chapters.

### Control processor clock setup

Most of the functions of the control processor don't need to be synchronized
with the audio clock. An internal free running oscillator can clock the chip at
60 MHz, and generate most of the required clocks, including the CPU clock.

For additional flexibility, both MCLK and ACLK signals are routed to the control
processor where they can be used for further clocking related tasks. Either one
or the other can be used to supply the internal `external_clk` signal, which can
serve as the reference for a PLL to generate arbitrary frequencies.

## Mode 2 clock synchronization

When AES42 was developed, one of the problems to solve was how to synchronize
the microphone to a common wordclock, given that the audio signal runs in the
"wrong" direction from the microphone to the controller, where the synchronizing
wordclock needs to go the other way. The solution devised was to establish a
distributed PLL using the remote control facility, which allows low-speed
control signals to be sent by the controller to the microphone via a modulation
scheme of the phantom power. A periodic control word generated by the controller
transmits the phase error to the microphone, where it tunes the clock generator
to produce the correct frequency.

The modulation scheme requires the phantom power of nominally 10 V to be raised
to 12 V in pulses that contain the information. On the AES42HAT, this is done by
switching a boost switchmode regulator between 10 and 12 V, and shaping the
transitions with a pulse driver. This avoids the power dissipation losses of a
linear regulator that is commonly used for this function.

### Controlling pulse timing

The pulse timing is controlled by the control processor, taking advantage of its
FTM1 timer module in conjunction with firmware. In mode 2, the pulses needn't be
synchronous with the wordclock, so the only requirement is to produce the
correct pulse widths according to the AES42 specification. This allows FTM1
to be clocked internally. FTM1 has 4 channels which are used to control the 4
AES42 channels, so communication can proceed on all channels simultaneously.
Each of the timer channels controls one MODx signal.

The basic idea is to program FTM1 such that its counter produces one TOF
event per bit that is sent as the remote control signal. Each bit is represented
by a signal that is initially low, and changes to high during the bit period.
For a 0 bit the transition to high happens late during the bit period, while for
a 1 bit it happens early.  This can be generated by using the PWM capability of
FTM1. During the bit period the counter counts up from its initial value in
CNTIN to its final value in MOD, thereby defining the time for an entire bit.
Somewhere in between, an output transition happens as a consequence of a compare
event. This is what is described as "Edge-Aligned PWM" in the reference manual
of the control processor.

It is possible to trigger a DMA channel on the reloading of the counter (see bit
INITTRIGEN), and have it rewrite the compare registers. This can be used to
reduce the interrupt load by precomputing a list of transition points and
placing it in memory. Alternatively, an interrupt can be generated and the
interrupt service routine takes care of setting the compare registers once for
each bit period.

Firmware bears the responsibility to convert the data to be sent into the
appropriate timing values to use by the FTM1 channel for each bit.

Implementation (module `remote`, standard mode): FTM1 runs at 30 MHz with
MOD = 39999, i.e. T = 1.333 ms (48 kHz / 64), the channels in low-true
edge-aligned PWM. A bit period starts at 10 V; from the match value CnV on, the
MODx output raises the phantom voltage to 12 V: CnV = 5000 for a 1 (pulse of
7/8 T), CnV = 35000 for a 0 (1/8 T), CnV > MOD for no pulse. A block (command
byte, data byte, MSB first) takes 16 T and is followed by a break of 8 T. The
counter overflow interrupt writes the match values for the next period. With
FTMEN = 1, written CnV values are only loaded by PWM synchronization (UM11607,
table 427): SYNCEN is set for the channel pairs, the enhanced synchronization
is triggered by software (SYNCONF.SYNCMODE, SWWRBUF; SYNC.SWSYNC) and loads at
the counter maximum, i.e. exactly at the period boundary. Without this, CnV
writes have no effect.

Verified with a CMD 42: direct command 2 (gain, mute) is accepted, sent once or
periodically from the command buffer. The phantom voltage measurement only samples a channel in
a break (see "Other functions"), so the 12 V pulses don't cause a false
PHANTOM_FAULT.

### Phase detection

The control processor implements the phase detection part of the distributed
PLL. It consists of comparing the phase of the incoming AES42 signal with the
local wordclock signal. One phase measurement is needed for each time a control
word is sent to the microphone, which is nominally 6 times per second. Therefore
it is acceptable, and even advantageous, to use the block start signal instead
of the wordclock, to take a phase measurement. This allows aligning the block
start in addition to the wordclock.

The action of the PLL is supposed to minimize the phase error by steering the
clock generator in the microphone. To achieve this, the measured phase error is
filtered and converted into a 13-bit data word which is sent to the microphone 6
times per second. The microphone uses the data word to set the frequency of the
clock generator within a narrow band centered around the nominal frequency.
Traditionally this was done by having a D/A converter control a voltage
controlled crystal oscillator. Other arrangements that produce a similar effect
are also possible, however.

The phase detection is done with the help of FTM0 in capture mode. Its channel 0
captures the edges of the BLS signal, which is the block start signal derived
from the local wordclock. This serves as the reference against which the phase
of the incoming signal from the microphones is measured. The 4 AES42 inputs use
channels 2..5 of FTM0, so their phases can be measured simultaneously.
The phase difference is the capture value of the microphone channel minus the
capture value of the reference channel.

The counter of FTM0 is free running, and clocked internally from a clock source
that is unrelated to the audio clocks. This effectively dithers the measurement
results and avoids systematic quantization errors. Additionally, since block
starts are much more frequent than control word transmissions, measurements can
be averaged or smoothed to increase resolution even further.

Implementing phase detection in this way depends on each transceiver chip (U10,
U20, U30, U40) generating an interrupt signal when there is a block start of the
incoming audio signal. This also signals that a complete block of channel status
and user bits has been received and should be fetched using the SPI interface,
so the interrupt signal should not merely cause a capture in FTM0, but the
interrupt service routine should also schedule the data transfer using the SPI
interface.

Implementation (module `phase`, class `PhaseMeter`): as wired, FTM0 channel 0
captures the rising edge of BLS and channels 2..5 the falling edges of INTA..INTD
(see "FTM0 operation"). The SRC4392 assert
INT for the receiver buffer transfer (RBTI), once per received block. FTM0 runs
from the system clock divided by 8, i.e. 7.5 MHz (133 ns per count); the 16-bit
counter wraps after 8.7 ms, longer than a block at 32 kHz. The BLS pin interrupt
(Clkmgr) and the INTx pin interrupts (Channel) pass the captures on:

- The phase of a received block is its capture minus the latest BLS capture,
  reduced to ± half a reference block, using the latest BLS period.
- All phases of a window are averaged, none is dropped. Each sample is
  unwrapped against the previous one, so a phase drifting across ± half a
  block still averages correctly. The mode 2 PLL ends the window (`close()`)
  whenever it sends a synchronization word, so each word is based on all
  blocks since the previous one (about 6 per second, i.e. some 40 blocks at
  48 kHz). Without that, a window ends after 64 BLS periods (256 ms at 48 kHz).
- The frequency deviation is the ratio of the mean BLS period to the mean
  received block period over the window. The FTM clock (FRO) cancels out. A
  missing interrupt is recognized from the period and counted as two blocks.
- At the end of the window the sums go to the thread, which converts the phase
  to units of 1/65536 frame (± 96 frames; finer than the 13-bit control word,
  whose LSB is 1/4096 frame) and the deviation to units of 0.01 ppm. Board
  control registers (channel block offsets 0x04..0x09) hold the results, invalid for a channel with
  fewer than 4 blocks in the window.

Measured with a CMD 42 in mode 1 (free running) on channel A, windows of 64
blocks: the deviation read −31.7 ppm (standard deviation 1.1 ppm per window),
and the phase drifted by 0.390 frames per window, which corresponds to the
same −31.7 ppm. The noise of the phase was about 12 ns per value (from the
variation of the drift between windows), close to what the quantization of
133 ns per count, averaged over 64 blocks, allows. The LSB of the control word
is 163 ns with 8 bits and 5.1 ns with 13 bits (AES42 Annex C); the remaining
noise is smoothed further by the controller and by the microphone's control
voltage filter.

Calibration: the phase is corrected so that 0 means that the received
preambles coincide with the transmitted ones (apart from logic delays). Two
constant delays separate the captured edges from the block starts:

- The DIT block start is not at the rising BLS edge. As figure 66 of the
  SRC4392 data sheet shows, the BLS output rises at a falling edge of the
  DIT's internal SYNC clock (whose rising edges start the frames), lasts one
  frame, and the block starts at the next rising SYNC edge, i.e. 1.5 frames
  after the rising BLS edge. (Figure 71 concerns the receiver's BLS and SYNC on
  the GPO pins, not these.) SYNC (pin 36) isn't wired, but it is LRCK inverted:
  the rising BLS edge coincides with the rising LR edge within 3 ns.
- INT (RBTI) follows the start of the received block by 0.099 frame (2.06 us).
  This was only measured at 48 kHz; it is assumed to scale with the frame.

`PhaseMeter` subtracts 1.599 frames from the measured phase. The block phase
itself has no meaning for the mode 2 PLL, which only acts on the phase within
a frame: after switching phantom power off and on, the CMD 42 locked at a
different block phase each time (-89, +65, -23 frames), with the same phase
within the frame.

Measured with a Tektronix 7D20 (`test/phase7d20.py`, 25 ns per sample, edges
interpolated) on AESOUT of channel A, which outputs the received signal
(AESMUX = bypass), against LR and BLS, CMD 42 locked at 48 kHz:

- Before the calibration, with target phase -0.401 frame: the X/Z preamble
  started 1.6 ns ± 2.0 ns before the falling LR edge (the start of the left
  frame in I2S, i.e. the DIT frame start), and 10415.5 ns ± 2.0 ns
  (0.49994 frame) before the rising BLS edge.
- The own transmitter (AESMUX temporarily set to the encoder): its Z preamble
  starts 1.5041 frames after the rising BLS edge, with 86 ns of output delay;
  standard deviation 5 ns, which shows the resolution of the measurement.
- The phase of the CMD 42 varies by 24..26 ns rms from one frame to the next
  (records about 4 s apart, uncorrelated), much more than the measurement's
  5 ns, so this is the actual wander and jitter of the microphone.

### Mode 2 PLL

Module `pll`, class `Pll`: phase frequency comparator and loop controller of
AES42 annex C, per channel, enabled by SYNC in the channel mode (with phantom
power and REMOTE = 0). The interval is common to all channels (board control
0x10), as one call ends the measurement windows of all channels; the other
parameters are set per channel (channel block offsets 0x10..0x1B), as gains,
word size and target phase depend on the microphone. The defaults follow
AES42 C.2.3 and figure C.2.

Timing: every `interval` bit periods (default 72 T = 96 ms, i.e. every third
remote control frame, as AES42 recommends), RemoteControl calls the PLL, which
ends the phase measurement window. So each synchronization word is based on
the mean of all received blocks since the previous one. While the PLL runs,
the windows don't end by themselves after 64 blocks. The PLL then computes the
words of all enabled channels and queues them; RemoteControl sends each one
as the next frame of its channel.

Phase frequency comparator (zero degree, i.e. a phase frequency detector):

- The phase is taken in periods of the wordclock at the base rate. At 2x and 4x
  sampling rates the measured phase is divided by 2 or 4 (the note in C.2.3);
  the factor follows from the BLS period. ±2π maps to the full range of the
  word, so 1 LSB of the 13-bit word is 1/4096 period (163 ns at 48 kHz, 177 ns
  at 44.1 kHz).
- Only the phase within a period counts, the block start is not aligned.
- The comparator state follows the changes of the measured phase. These are
  unwrapped with the block phase (± 96 frames), so even large frequency
  offsets are tracked correctly between two words.
- It is linear within ± 1 period. Beyond, like a tri-state phase frequency
  detector, it stays on the same side, at the phase modulo one period; while
  the frequencies differ it averages to about ± 1/2 period.
- The target phase (channel block offset 0x1A) is subtracted first. The
  measured phase is already calibrated (see "Phase detection"), so the
  default 0 aligns the received frames with the transmitted ones; the target
  phase is for deliberate offsets.

Loop controller, in LSB of the 13-bit word: B = Kp·x + D(s)·x, with
D(s) = Kd·s / (1 + s·Kd/Dmax); output B·(1 + Ki/s) (series, as in figure C.2)
or B + Ki/s·x (parallel, as the table in C.2.3 reads). With the defaults
(Kp = 1, Ki = 1/s, Kd = 1 s, Dmax = 8) the series structure is exactly figure
C.2, except for its averaging filter, whose job the measurement window does.
Note that in the series structure the cross term D(s)/s adds a gain of 1 below
about 1 Hz, so the proportional gain is effectively 2 there. D and the
integrator are discretized with the bilinear transform at the interval; the
integrator holds while the word is at its limit (anti-windup). The arithmetic
is in single precision floating point (software, about 10 updates per second).

The 13-bit word, centred on 0x1000, goes out as direct command 3: the upper 8
bits as data byte, the lower 5 bits in the extended address bits 7..3 of the
command byte (A.1.2). With PLL control bit 1 only 8 bits are sent. Enabling
starts from the centre word with an empty integrator. While a channel has no
valid phase (no signal), no word is sent, so the microphone keeps the last
one.

Board control 0x5F..0x6F show the update count, the word sent and the
comparator output, latched together; `aes42hat sync -f` records them with the
phase at every update.

Measured with a CMD 42 on channel A, defaults (2026-12-20): starting from mode
1 at −31 ppm, the microphone first went to about −200 ppm and the word hit its
limits repeatedly during the first 5 s; from 9.3 s on the comparator output
stayed within ± 0.01 period. In lock the phase error averaged 0 with a standard
deviation of 31 ns, and the word varied by 36 LSB (13 bits; about 1 LSB of 8
bits), mostly from the differential gain acting on the measurement noise.

Further measurements with the CMD 42 (software 03.00), in lock:

- It evaluates only 8 bits of the word: in open loop, raising the data byte by
  4 changed the frequency by +6.2 ppm (1.55 ppm per 8-bit LSB, i.e. ±198 ppm
  over the range), while raising the lower 5 bits from 0 to 31 had no effect
  (below 0.05 ppm). Accordingly, sending 8-bit words gave the same result as
  13-bit words (32 against 35 ns).
- The differential part is essential: with Kd = 0 or Dmax = 2 the loop
  oscillated and slipped cycles. It amplifies the measurement noise into the
  word (about ±1.5 LSB of 8 bits, i.e. ±2 ppm, at a few Hz), but the
  microphone's control voltage filter passes only 1/16 of that, which moves
  the phase by well below 1 ns. The 31..35 ns of measured phase error are
  therefore mostly measurement noise (about 20 ns expected for windows of
  96 ms) and possibly wander of the microphone's clock. The oscilloscope
  measurement (see "Phase detection") showed about 25 ns rms of actual phase
  variation from frame to frame, though, so a good part is the microphone's.

### Fast mode

The AES42 standard supports two different communication speeds for the remote
control signal, standard mode and fast mode, with support for the latter being
optional for both the microphone and the controller. The implementation
described above for the AES42HAT can support either, but all four channels must
operate in the same mode, because of the usage of a common timer for generating
the timing.

In practice, fast mode would therefore be useable only if all connected
microphones support it. It shouldn't be selected otherwise.

## Mode 3 clock synchronization

As mode 2 synchronization has some disadvantages, SCHOEPS devised an additional
mode 3 as a different way of remote controlling and synchronizing the
microphone. In mode 3, the synchronization doesn't use the remote control
facility, it is the other way around. The remote control commands get sent
using the synchronization signal as a carrier.

Synchronization is achieved by modulating a low level sinewave onto the phantom
power, with the wordclock frequency as the carrier frequency. On the microphone
side, a narrow band circuit can retrieve this carrier despite its low level. The
advantage is that the chance of interference with the audio signal in the
microphone is greatly reduced, as is the potential radiation from the cable.
Furthermore, it is not necessary to support remote control just for
synchronization. If synchronization is all that's needed, it suffices to just
send the carrier.

The controller needs to be able to generate a sinewave to be superimposed on the
phantom power, and the phase of this sinewave should be directly related to the
local wordclock. This is achieved by bandpass filtering the WCLK signal to
remove harmonics and approximate a sine wave.

The WCLK signal is always at the base frequency, even for double or quadruple
sampling rates, so in practice it is at 44.1 or 48 kHz. This means that there
must be a separate divider to generate it. The firmware uses SPI1 for this (see
"WCLK generation").

The remote control signal must be synchronous to the carrier, as each bit that
is sent modulates the amplitude of one full sine wave period. This is achieved
by clocking UART2 with the wordclock signal and using the UART transmit signal
as the modulating signal. Only one microphone can be talked to at any one time
in this way, but since synchronization in mode 3 does not depend on remote
control communication, this isn't a serious drawback.

## Console mode

As an extension to AES42, SCHOEPS has defined a console mode that uses the user
bit of the right subchannel for a console channel that transmits arbitrary data
in UART format for supporting a textual console connection with the microphone
that can be used during normal operation. Together with an extension of the
remote control command set, this allows bidirectional communication with the
microphone for arbitrary purposes, including an extended command set that
supports functionality beyond what AES42 provides.

Standard AES42 assumes that the user bit of both subchannels contains the same
data, and typically a controller receiving the signal would only look at the
left subchannel. Using the right subchannel therefore doesn't usually impair
normal operation, and the full information AES42 sends in the user bit is still
available.

Console mode is not normally necessary with multiple microphones concurrently.
Therefore the AES42HAT supports using console mode with one microphone at a
time. Multiple microphones can be in console mode concurrently, but only one can
send data at a time, as the AES42HAT can only communicate with one of them.

Towards the host processor, i.e. the Raspberry Pi, the console data is forwarded
from/to its UART interface on Hat pins 8&10, using UART0 of the control
processor. The I2C interface is used to select the microphone to communicate
with.

To support console mode, channel status and user bits must be treated separately
for each of the two subchannels. The AES42HAT is capable of doing this. Incoming
console data in the user bit of the right subchannel can be treated in two
different ways:

### Console mode through SPI0

Here, the data for both user bits and channel status bits for both subchannels
is read by the control processor via SPI0 once for each channel status block
(i.e. once every 192 samples). This is usually done anyway, hence no additional
communication is needed.

The data is decoded in software using the CPU, hence this method causes a
significant CPU load. The problem is mainly to find start bits, which can occur
anywhere in the U-bit stream, and extract the following 8 bits as a data byte.
This bit banging is CPU intensive.

### Console mode through UART1

By using GPO3 and GPO4 of each transceiver chip for the receiver wordclock and
the U-bit, respectively, a situation is created where UART1 can be directly used
to receive the signal in synchronous mode. This saves considerable CPU power by
using the UART hardware intelligently.

This is the method implemented (module `console`). GPO3 outputs the receiver's
internal sync clock (frame rate), GPO4 the user data bit of both subchannels
alternately, one per half of the clock period (SRC4392 data sheet, figure 71).
USART1 runs as synchronous slave, clocked by UCKx and sampling UBTx on the
falling edge, which yields the right subchannel (the rising edge yields the
left one, contrary to what the figure suggests). The receive data is inverted
(RXPOL), as IEC 62537 sends the asynchronous data inverted (rest 0, start bit 1,
stop bit 0). The switch matrix connects U1_SCLK and U1_RXD to UCKx and UBTx of
the console target channel (board control 0x0C).

Received bytes go to the host UART, but only while the target's right
subchannel indicates console mode in its channel status (user bits management
IEC 62537): otherwise it carries normal AES42 user data, which would arrive as
garbage. The host UART transmits from a buffer of 128 bytes, by interrupt.

Verified with a CMD 42: the peLua shell's banner and prompt arrive, commands
typed on the host are executed and their output is returned.

## Host communication

The host processor controls the operation of the AES42HAT, i.e. its control
processor, via I2C on pins 3&5 of the Hat connector. The control processor is
the target, and the host processor is the controller. This makes the AES42HAT
appear to the Host processor as a peripheral in much the same way as an audio
codec would be. Configuration is done by writing to registers, and status is
monitored via reading of registers, using the I2C protocol in the usual way.

When the AES42HAT requests the attention of the host processor, it pulls the
REQ/ISP signal low until the host processor services the request. The host
processor would typically react by reading the service request status via
I2C, which allows it to identify the nature of the request, and service it
accordingly.

The UART interface between host and control processor on pins 8&10 of the Hat
connector is used for console mode. It can also be used for updating the control
processor firmware. Remote control commands go through I2C (see "Address 0x76
(Remote command buffer)").

### I2C communication

The I2C target of the control processor reacts to a range of I2C 7-bit addresses
like detailed in the following table:

| Addr | Function                        |
|------|---------------------------------|
| 0x70 | U10 passthrough                 |
| 0x71 | U20 passthrough                 |
| 0x72 | U30 passthrough                 |
| 0x73 | U40 passthrough                 |
| 0x74 | board control                   |
| 0x75 | service request status          |
| 0x76 | Remote command buffer           |

The passthrough mode allows the host to access the transceiver chips as if they
were connected directly to the I2C bus. This is intended to help driver software
that was written for a direct connection of the SRC4392 to the I2C bus. The
target addresses are chosen to be compatible with the I2C mode of the SRC4392.
The control processor arbitrates between its own accesses to the transceiver
chips, and those by the host processor.

The I2C target answers the whole range 0x70..0x77 with one address comparator
in range mode. Addresses without a function (currently 0x77) are NACKed.

#### Interleaving with the SPI traffic

The I2C side never starts an SPI transfer itself, and never waits for one. It
only works on the host side images (see "SPI side and host side buffers"), and
requests SPI sequences from the bus arbitration:

- Reads are always served from the host side image. Fetching a value via SPI
  while the host waits would mean stretching the I2C clock for up to the
  duration of the pending SPI sequences (0.1 .. 0.6 ms). The I2C controller of the
  Pi 5 (in the RP1) handles clock stretching properly, but the BCM2835
  controller of older models doesn't. A partly populated board with one stereo
  channel may well be used with older models, so long clock stretching is
  avoided.
- Writes change the host side image. At the end of the I2C transfer, a register
  write sequence is requested for the chip. Several transfers in a row coalesce,
  since a pending request isn't queued twice.

The I2C block of the LPC865 has no automatic acknowledge: after every byte it
holds SCL low until the interrupt service routine has dealt with the byte. A
short clock stretch per byte is therefore unavoidable. Keeping the latency of
the I2C interrupt low limits it. Should this cause trouble with the BCM2835,
the bit-banged `i2c-gpio` driver of Linux, which supports clock stretching, is
the remedy.

The I2C controller of the Pi 5 (RP1, DesignWare) changes SDA only about 5 ns
after the falling edge of SCL (measured with the 7D20: both edges fall within
the same 25 ns sample). The I2C specification allows this, but expects a
receiver to provide an internal SDA hold time of 300 ns. The I2C block of the
LPC865 doesn't: it reads the following bit, so every 1 followed by a 0 is
received as 0, and the target never recognizes its address. The firmware
therefore delays SDA (PIO0_11) with the IOCON input filter: 3 cycles of a 10 MHz
filter clock (IOCONCLKDIV0), i.e. about 300 ns. This works up to 400 kHz. The
alternative on the host side would be the device tree property
`i2c-sda-hold-time-ns`, but the board should work with any host as it is.

#### Who controls the SRC4392

A passthrough flag in the mode register of each channel (board control 0x74,
channel block offset 0x00) decides whether the control registers (page 0) of the
channel's SRC4392 are under control of the host or of the controller:

- **Controller** (default): host writes to page 0 are ignored. The controller
  configures the chips according to the operating mode set via board control.
- **Host**: host writes to page 0 go to the chips unchanged, without any
  attempt to merge them with the controller's configuration. It is up to the
  host (e.g. the device tree for the Linux driver) to set up a sensible
  configuration. This includes the interrupt configuration the controller
  relies on for fetching the received C and U data. When control is handed
  back to the controller, it restores its own configuration.

Exceptions in either mode: the RESET bit of register 0x01 is never passed on to
the chip, since the control processor writes all page 0 registers in one
sequence, and a reset in the middle of it would leave the chip and the image
out of step. Writes to page 2 (transmit C and U data) are always accepted,
writes to page 1 (receive C and U data) never. Reads are possible in either
mode.

The transmitted channel status is the host's business: the controller leaves
it at zero (consumer format, nothing indicated) until the host writes it, so
that the signal shows whether a host (the driver) has taken care of it. The
only thing the controller adds is the CRCC (byte 23) of a subchannel in
professional format (byte 0 bit 0 set), firmware 7 onwards: whenever the host
has changed page 2, the controller computes it over bytes 0..22 (AES3-2,
5.5.11) and enters it in the image as well, so that it reads back as sent.
The SRC4392 data sheet doesn't say that its transmitter computes it, and the
LPC865's CRC engine only has fixed 16- and 32-bit polynomials, so this is
done in software (a 256-byte table).
In consumer format, byte 23 is left as written.

The Linux driver (`sound/soc/codecs/src4xxx*.c`) uses page 0 only (regmap with
`max_register = 0x33`) and accesses single registers. It hardly reads back,
since it caches the non-volatile registers, assuming reset defaults for those
it hasn't written.

#### Consistency

The host suspends the copying between SPI side and host side buffers of a
channel implicitly, for the duration of an I2C transfer to the channel's
address. A consistent set of C and U data is therefore obtained by reading it
in a single I2C transfer (page 1, auto-increment).

### UART communication

The UART interface is used for console mode. One of the microphones is selected
via I2C as the peer to communicate with (console target, board control 0x0C).
While no microphone is selected, data from the host is ignored (a console of the
control processor itself would be possible, but isn't implemented).

A baud rate of 230400 bits/s is used with no parity and 1 stop bit. This is
faster than the microphone side, so the possibility exists that the host
overruns the buffering of the AES42HAT, which is handled by XON/XOFF signaling
by the control processor to the host. There is no need for that in the other
direction, as the host should always be quick enough to receive data.

The control processor sends the data it receives from the host processor to the
microphone as console sequences of remote control commands (see "Address 0x76
(Remote command buffer)"). Its input buffer holds 64 bytes; XOFF is sent 16
bytes before it is full.

The control processor forwards console data it receives from the microphone to
the host processor.

## Control processor pin functions

The LPC865 has great flexibility in assigning peripheral functions to pins. We
try to make the best use of this in order to allow some different options for
firmware to take advantage of. However, some functions assignments are
predefined by the chip's architecture, and those restrict the overall pin
function assignments. Other pin assignments not described here are completely
flexible through the switch matrix.

The pin assignments are done such that a 2-channel hardware design can easily be
derived as a spinoff design, using the 32-pin package (HVQFN32) of the LPC865.
That package brings out exactly `PIO0_0` .. `PIO0_28`. All signals of channels
C and D are on pins from `PIO0_29` onwards, except `PVC` and `PVD` (`PIO0_14`,
`PIO0_23`), which need ADC inputs, and none of the pins from `PIO0_29` onwards
has one.

The common signals `WCLK` (`PIO0_29`) and `BCK` (`PIO0_30`) are needed
regardless of the number of channels (see "WCLK generation"). In the 2-channel
variant they move to the pins freed by `PVC` and `PVD`: `BCK` to `PIO0_14`,
`WCLK` to `PIO0_23`. The WCLK generation only uses movable functions (SPI1_SCK,
SPI1_MISO) and the GPIO function, so any pin works. The variant thus differs
from the 4-channel board as follows:

- The firmware detects the package from DEVICE_ID in SYSCON (0xnnnn8654 for
  HVQFN32, 0xnnnn8652 for HVQFN48, UM11607 table 86). It then assigns SPI1_SCK
  and SPI1_MISO to `PIO0_14` and `PIO0_23`, enables only `ADC_0` and `ADC_1` in
  PINENABLE0, and serves channels A and B only.
- The FTM0 and FTM1 external clock inputs from `BCK` and `WCLK` aren't
  available (only `PIO0_30` and `PIO0_29` offer them, see "FTM0 operation" and
  "FTM1 operation"). The firmware clocks both timers internally anyway.
- All pins of the package are taken, so the `LED` (`PIO1_7`) has none.
- SSEL1 of SPI1 relies on the pull resistor of `PIO1_10`, which isn't bonded
  out in either package. This is verified with the HVQFN48 only.
- The HVQFN32 has no `VDDA` and `VSSA` pins. The ADC reference, `VREFP` and
  `VREFN` (see "Analog input"), is available as in the HVQFN48.

The variant is therefore practical, provided that the loss of the LED isn't
considered serious.

Here's the rationale behind the pin assignment:

### Reset, boot and firmware update

The controller runs from an internal boot ROM after reset, and depending on the
state of the `PIO0_12` pin it starts the user program in flash, or it waits for
a firmware image to be provided to UART0 for in-system programming of the flash.
Pulling the pin high, or leaving it getting pulled up by a resistor, results in
the user program to be invoked, which is the normal operating case. Pulling it
low upon reset invokes the ISP handler that sets up UART0 on `PIO0_24` and
`PIO0_25` for receiving commands from the host computer, using the UART ISP
protocol described in the user manual of the LPC865.

Of course, this requires external control of the reset pin `PIO0_5`. This fixes
the function of the four pins mentioned.

### Clocking

Besides the crystal oscillator on `PIO0_8` and `PIO0_9`, the `CLKIN` function is
also fixed to a single pin, `PIO0_1`. So we use the pins for those functions.

We only need the `XTALIN` function, leaving the `XTALOUT` function free, but we
play it safe and use the latter only as a test point.

The `ACLK` signal on `CLKIN` comes from the clock synthesizer chip, which allows
some flexibility regarding what's fed to the `ACLK` signal. It can be the 10 MHz
reference, or the `RCLK` signal that's routed through, or even the PLL lock
status. Note that it is the host processor that has control over the clock
synthesizer chip, so the controller works with whatever is being presented to
it.

### Build

All configurations are optimized for size (`-Os`, set in
`arm-none-eabi.toolchain.cmake`); Debug adds `-g`, Release `-DNDEBUG`. The CPU
load is low, and `-O3` made the code 45 % larger (35.2 KB against 24.3 KB).
After changing compiler flags, a configuration needs a clean build: the
precompiled header units no longer match ("CRC mismatch").

The DMA descriptor table must be aligned to 512 bytes. It has its own section,
`.bss.dma_descs`, which the linker script places first in RAM, so the
alignment costs no padding in the rest of `.bss`. RAM use (2026-12-20): 5.1 KB
of static data, which leaves 2.9 KB for the stack.

### Debug

Two signals are required for SWD debugging, using pins `PIO0_2` and `PIO0_3`.
They are 3.3V logic compliant, so if you are using a debug probe that needs a
sense voltage to determine the logic levels it should use, like many probes by
Segger, you need to provide a 3.3V voltage.

Two probes have been used: a SEGGER J-Link, and a Raspberry Pi Debug Probe
(CMSIS-DAP) with OpenOCD and `openocd.cfg` (2026-12-22: flashing, breakpoints,
watchpoints and single steps with `gdb-multiarch`, SWD at 5 MHz). `J8` has
SWCLK on pin 1, ground on pin 2 and SWDIO on pin 3; if the probe finds no
target, SWCLK and SWDIO may be swapped. While the controller is halted, it
doesn't answer on I2C and may block the bus, so unbind the kernel driver first
(`echo 1-0074 | sudo tee /sys/bus/i2c/drivers/aes42hat/unbind`) and bind it
again afterwards.

The debug probe doesn't control the RESET signal. The SWD debug port of the
LPC865 is disabled while the chip is in reset. If debugging is to work, the
Raspberry PI first needs to release the RESET signal connected to its `GPIO12`.
One of the ways to do this is via the `gpioset` utility, as is done in
`release-reset.sh`. Note that `gpioset` keeps the GPIO signal in the selected
state until the process is terminated.

One further pitfall to consider is the CRP (Code Read Protection) of the LPC865.
It relies on a particular bit pattern in location 0x02FC in Flash, which is in
the first Flash sector. To avoid trouble, the simplest measure is to make sure
that user code, except the vector table, starts in sector two, and the free
space in sector one is filled with 0xFF. If this isn't heeded, programming the
Flash may fail.

Of course, the space in the first sector, after the vector table, could be used
for some purpose, for example secondary bootloader, provided that the crucial 4
bytes at 0x02FC are spared, and left at 0xFFFFFFFF.

### I2C communication

Two pins, `PIO0_10` and `PIO0_11`, are specially equipped for I2C usage in their
driving capability, so we use them for that purpose.

The I2C bus is used in target mode, for the Raspberry PI in the controller role.

### UART communication with the host

We already have assigned UART0 on pins `PIO0_24` and `PIO0_25` for firmware
download, so we keep that for host communication.

### Analog input

The four analog signals `PVA` .. `PVD` need to be connected to one of the inputs
of the controller's ADC. It makes most sense to use `ADC_0` .. `ADC_3`, and thus
pins `PIO0_7`, `PIO0_6`, `PIO0_14` and `PIO0_23`.

The ADC measurement is based on the external reference on pins `VREFP` and
`VREFN`, which are connected to +3.3 V and ground. Its accuracy depends on the
switchmode regulator, i.e. it is not very accurate. It is only suitable for determining whether the phantom voltages are
approximately within the desired range. This is adequate for diagnosing faults.

### FTM0 operation

Pin connectivity of FTM0 is somewhat limited, with only 2 or 3 choices for each
function. We try to allow as much flexibility as possible for firmware to use
FTM0 in controlling the clocking and making phase measurements.

Five of the six available timer channels are needed to measure the wordclock
phases of the 4 inputs against the output wordclock. This is needed for the
implementation of mode 2 synchronization of AES42 sources, but can also be used
in other modes for phase measurements. This functionality is based on the block
synchronization signals that occur once every 192 sample periods. It uses the
input capture mode of the timer channels.

There are two different methods that can be employed for this measurement. The
synchronous mode and the asynchronous mode. The distinction is whether the
counter is clocked with a clock source that is synchronous with the phase
reference, or whether the clock is independent and asynchrous. There is
something to be said in favor of the asynchronous mode, because the
asynchronicity provides a form of dithering that can help avoiding systematic
effects due to quantization on the time axis. But either mode should be usable
for the task.

The synchronous mode requires the counter to be clocked by a source that is
associated with the local wordclock, i.e. it must ultimately be derived from
`MCLK`. There are two alternatives for arranging this:

- The `MCLK` signal can be used as the "external_clk" signal that can be used
  either directly as the main_clk, or as the reference for the Main PLL inside
  the controller. Either way the resulting clock for the FTM0 will be shared
  with the CPU, which makes the CPU run synchronously with the audio clock, too.
  This may or may not be what is desired for the firmware. Furthermore, it makes
  the `ACLK` signal almost unusable, because it can't feed the "external_clk"
  signal.
- The `BCK` signal can be used to clock the FTM0 counter through `PIO0_30`.
  This is the bit clock at 64* the wordclock frequency. It supports phase
  measurements with the resolution of one bit position in the serial data
  stream. Note that this is not supported with the 32-pin package.

The asynchronous mode clocks the FTM0 counter from an internal clock source,
most likely the FRO, which would also clock the CPU. The asynchronicity will add
a randomness to the sampling point with respect to the wordclock, so that
greater accuracy can be achieved by averaging successive measurements. The PLL
action inherent in the AES42 mode 2 does this anyway.

The block synchronization signal for the transmitting side is `BLS`, which is
generated by channel A and used by the other channels to align their transmitter
phase. It is obtained in U10 by dividing down MCLK. It serves as the reference
against which the phase of the 4 input channels can be measured.

The block synchronization signals for the 4 receivers are independent. Each
channels has two alternatives:

- The `INTx` signal, which must be programmed in each transceiver chip to
  produce an impulse for each received block start. (preferred)
- The `GPO3` output of each transceiver, i.e. the `UCKx` signals. This pin must
  be programmed to produce a pulse for each received block ("Receiver Block
  Start Clock"). This precludes using the pin to clock a UART for doing console
  mode with the help of a UART, i.e. console mode support must be implemented in
  firmware only. On the positive side, the `INTx` signal is free for other use.

The controller is wired up to support either of those alternatives, given the
pin assignment restrictions for FTM0. The `BLS` signal uses `PIO0_17` of timer
channel 0. The four transceivers' interrupt outputs `INTx` use timer channels
2..5 on pins `PIO0_19`, `PIO0_20`, `PIO1_5` and `PIO1_6`. Alternatively, the
`UCKx` signals can be used on pins `PIO0_22`, `PIO0_21`, `PIO1_4` and `PIO1_3`.

Channel 1 of FTM0 delays the transmit block sequences (see "SPI transfer
scheduling"). It has no pin, as its alternatives are taken by other functions
(see "RCLK measurement"). `WCLK` is generated with SPI1 instead (see
"WCLK generation").

### FTM1 operation

Pin connectivity of FTM1 only supports two pin alternatives for each function,
so pin assignments must try to make good use of that. To make matters worse,
some alternatives overlap with FTM0. We try to support the role of FTM1 in
generating the remote control modulation signals in AES42 mode 2 as flexibly as
possible.

The 4 modulation signals are controlled by one of the FTM1 channels each, thus
making full use of the FTM1 capabilities.

The remote control pulses used in mode 2 may or may not be synchronized with the
wordclock. AES42 is not specific about that, however the pulse timing is
described with reference to the "basic sampling frequencies". This suggests that
it would be prudent to be able to synchronize the pulses to the wordclock signal
`WCLK`. Clocking the FTM1 counter from `WCLK` achieves this, which happens
through `PIO0_29`. Again, this is not supported with the 32-pin package.

Alternatively, the counter can be clocked from an internal, asynchronous clock
signal, which results in the remote control pulses running asynchronously from
the wordclock.

The counter channels are operated in output compare mode, with each `MODx` pin
being controlled by one of the FTM1 channels. The pins are assigned accordingly,
to `PIO0_15`, `PIO0_16`, `PIO0_31` and `PIO1_0`.

Note that the `UBTx` signals, which come from the transceivers, use the FTM1
alternative pin assignments `PIO0_27`, `PIO0_26`, `PIO1_9` and `PIO1_8`. This
can be used to support other kinds of measurement functions in conjunction with
whatever signals can be routed to the `GPO4` transceiver outputs.

### WCLK generation

The `WCLK` signal must operate at the basic sampling frequency, hence it can't
be the same as the `LR` signal that can also be at double or quadruple this
frequency, depending on the sampling rate chosen for the transmit side. It is
also desirable for the `WCLK` signal to be controllable in phase. Unfortunately,
no hardware is available inside the controller that fulfills all those demands
directly and simply. There are workarounds, however.

A relatively simple way is to use the `CLKOUT` function on `PIO0_29`, which
requires the Main PLL to be employed. It is not easy to control the phase of the
signal with this method, however.

Better flexibility, including control of the phase, is achievable by employing
SPI1, and this is what the firmware does (module `wclk`, class `WordClock`):

- SPI1 runs in slave mode (mode 0), clocked by `BCK` on `PIO0_30`. `BCK` runs
  at 64 times the transmit frame rate, so one WCLK period has 64, 128 or 256
  bits at single, double and quad rate.
- MISO1 is the `WCLK` signal on `PIO0_29`. A DMA channel (9, SPI1_TX) feeds a
  pattern of 4, 8 or 16 16-bit words cyclically, with a descriptor linked to
  itself. TXCTL sets 16-bit frames and RXIGNORE.
- The pattern defines the shape, so the phase and even the duty cycle could
  be changed by the firmware with a resolution of one `BCK` period. At
  present it is a square wave whose rising edge is at the DIT block start.

The phase comes from the start-up. In slave mode, SPI1 only shifts while an
SSEL input that is assigned to a pin is asserted:

- SSEL0 is `BLS` (`PIO0_17`, active high), so shifting starts exactly with a
  rising `BLS` edge.
- SSEL1 keeps SPI1 selected from then on. It is assigned to `PIO1_10`, a pin
  of the die that is only bonded out in the 64-pin package. Its level is set
  with the IOCON pull resistor (pull-down: deasserted, pull-up: asserted). The
  GPIO output driver doesn't work for this: once the switch matrix assigns the
  SSEL function to the pin, the SPI owns its output enable, which is off in
  slave mode. The pull-up works although IOCON documents the register as
  reserved for the HVQFN48 package (reset value 0xA0, no pull).
- Sequence: wait for the end of a `BLS` pulse (SSD interrupt), so that the next
  rising edge is about one block away; then restart SPI1 with the DMA running
  and MISO assigned to the pin, and wait for the rising `BLS` edge (SSA
  interrupt); then assert SSEL1 while the `BLS` pulse (one frame) lasts. If
  `BLS` has dropped already, the start is repeated. While WCLK is off, MISO is
  unassigned and `PIO0_29` is a GPIO output driving low.

As the DIT block starts 1.5 frames (96 `BCK` periods) after the rising `BLS`
edge (see "Phase detection"), the rising WCLK edge is put there; at single
rate WCLK is LRCK inverted, its rising edge being the start of the left frame.

The host sets the rate factor in board control 0x02 (0 switches WCLK off);
the controller doesn't monitor the clocks.

Measured with the 7D20 at 48 kHz: WCLK falls 21.5 ns after the rising `BLS`
edge and rises half a frame plus 24 ns later, 50 % duty cycle, with about
10 ns rms jitter (SPI1 synchronizes `BCK` to its 60 MHz clock from the FRO;
the 7D20's 25 ns samples contribute as well). 20 restarts all gave the same
edge (spread 26 ns, i.e. no ambiguity of one `BCK` period). The patterns for
factors 2 and 3 were checked at 48 kHz `BCK` (WCLK then at 24 and 12 kHz);
whether SPI1 handles `BCK` at 12.288 MHz (quad rate) is still to be tested.

### Transmit rate and MCLK

The transmit frame rate is MCLK divided by 512, 256 or 128 at single, double
and quad rate. The rate factor in board control 0x02 sets the dividers of the
SRC4392 accordingly: ADIV (0x04 bits 1:0) for Port A of channel A, the master
of the I2S bus to the Pi, and TXDIV (0x07 bits 6:5) of all four transmitters
(module `boardctl`, `Channel::setClock`).

The receivers take MCLK as the reference of PLL1 (RXCLK = 1 in 0x0D), which
must satisfy MCLK * J.D / P = 98.304 MHz (data sheet, registers 0x0F..0x11).
The host tells the controller the MCLK frequency in board control 0x14..0x17;
the controller computes P, J and D: P = 1 up to 20 MHz, else 2, which keeps
MCLK / P within 10..20 MHz and J within 4..11 as required with D != 0 (e.g.
24.576 MHz: P = 2, J = 8, D = 0; 22.5792 MHz: P = 2, J = 8, D = 7075).

The MCLK frequency takes effect together with the rate factor, at the end of
the next transfer that writes 0x02, so that both are checked as one. The
controller rejects MCLK outside 10..27.7 MHz (the SRC4392 accepts up to
27.7 MHz) and frame rates above 216 kHz; then both keep the values in effect
and bit 6 of 0x02 is set. The clock synthesizer itself is the host's business:
it has to produce the MCLK frequency announced. Under host control
(PASSTHRU) the registers concerned are left alone, as with the mode.

Verified 2026-12-21 with MCLK 24.576 MHz: BLS period 4, 2 and 1 ms at single,
double and quad rate; the 8 channels loop back bit-exact through the Pi
(INTLOOP) at 48 and 96 kHz. At 192 kHz, channels B and D come back shifted by
one bit (bit clock 12.288 MHz), while A and C are correct. The cause is two
series resistors on the board, see erratum E2 in `hw/ERRATA.md`.

### RCLK source

`RCLK` is the reference input of the clock synthesizer (CLK_IN). Three kinds
of drivers share it, of which at most one may be active:

- The `RXCKO` output (pin 12) of one of the SRC4392: the clock recovered from
  its received signal (PLL2, 128, 256 or 512 fs by the detected rate, see
  RXCKR in register 0x13), divided by 1, 2, 4 or 8 (RXCKOD, register 0x0E bits
  2:1). The output is enabled with RXCKOE (0x0E bit 0), else high impedance.
  The data sheet specifies 3.5 to 27.7 MHz. Without lock, the clock stops
  (LOL = 0, register 0x0E bit 4), unless LOL is set: then PLL2 free runs.
  The controller sets LOL together with RXCKOE. Otherwise locking the clock
  synthesizer to `RXCKO` deadlocks: the DIR takes MCLK as reference, MCLK
  wavers while the synthesizer acquires lock, the DIR loses lock, `RXCKO`
  stops and the synthesizer loses its input (observed with the CMD 42; with
  LOL set, it locks).
- The external wordclock input J94, through buffer U6, enabled by `~WIEN`
  (active low) from the Pi's GPIO5 (HAT pin 29).
- The Pi itself, with GPCLK2 on GPIO6 (HAT pin 31).

The controller sees neither `RCLK` nor `~WIEN`; it only controls the `RXCKO`
outputs. Board control register 0x03 selects at most one channel to drive
`RCLK` (module `rclk`, class `RclkSource`). For the controller, the
wordclock input and the Pi's own clock are the same case: no channel drives
`RCLK`. Enabling either is up to the host.

On a change, the controller disables `RXCKO` of all other channels first, and
only enables it on the selected channel when those register writes have
completed (the SPI bus reports the completion of each register write
sequence). Bit 7 of register 0x03 then shows that the selection is in effect.
Like the mode, the setting only acts on channels under controller control;
the host is trusted not to enable `RXCKO` itself while in passthrough.

The host therefore switches in this order:

1. Disable its own drivers: `~WIEN` high, GPCLK2 off.
2. Write register 0x03 and wait until bit 7 is set.
3. Only for the wordclock input (or GPCLK2), with 0 selected: enable it.

`aes42hat rclk` does this; it switches `~WIEN` with `pinctrl`, which keeps the
pin state after exiting (unlike `gpioset`). Later, the device tree is to take
over `~WIEN`. Until GPIO5 is driven, its pull-up keeps the wordclock input
disabled.

The Pi can measure the frequency of `RCLK` on GPIO6, the controller as
described in the next section.

### RCLK measurement

The controller doesn't see `RCLK`, but the clock synthesizer can route its
CLK_IN to AUX_OUT, i.e. `ACLK` (CS2000 register 0x03, AuxOutSrc = 01), which
arrives at `CLKIN` (`PIO0_1`). Nothing else uses `ACLK` at present: the
SRC4392 take MCLK as reference for the DIR and the SRC, and in the controller
`CLKIN` only feeds the system PLL, which only drives `CLKOUT` (TP9).

The FTM0 channels can't be used: their pins are fixed (UM11607 table 389), and
those of channel 1 are taken (`MISO`, `CSC`, `MODB`). Instead, the
firmware (module `rclkmeter`, class `RclkMeter`) lets a DMA channel count:

- On request of the host (board control 0x20), `CLKOUT` is switched to the
  external clock, divided by `CLKOUTDIV` (1..255). Pin interrupt 5 watches
  the `CLKOUT` pin (TP9, `PIO0_9`) in high level mode, so its request follows
  `CLKOUT`; it is not enabled in the NVIC, but triggers DMA channel 14 (no
  peripheral request, `DMA_ITRIG_INMUX14` = GPIO_INT5) at every rising edge,
  one transfer per trigger (TRIGBURST, burst size 1). Each transfer copies the
  FTM0 counter to memory. So the DMA counts the edges and keeps the time
  stamps without the CPU; interrupt latencies (`SrcBus::request()` keeps
  interrupts disabled for about 14 us at every `BLS`) don't matter.
- Descriptor chain: the channel descriptor takes one transfer to a dummy
  word, the next descriptor one to the first time stamp, the last one, linked
  to itself, 1024 transfers each to the latest time stamp, with an interrupt
  at each reload that counts the reloads. The edge count is the number of
  transfers of the last descriptor. The two reload descriptors are constant
  and live in flash (`constinit`); the DMA reads them from there without
  problems. RAM cost of the whole measurement: about 130 bytes.
- The dummy is needed because enabling the channel while the trigger is high
  may count as a trigger. Before that, the pin interrupt is set up, including
  clearing its status: a stale status from the previous run produced a second
  spurious trigger that went into the first time stamp, which made results
  sporadically up to one edge period too high.
- Each measurement consists of runs that start and stop in the SysTick
  interrupt (10 ms ticks): a probe of 10 ms with `CLKOUTDIV` = 255 (or of
  100 ms with 1 for slow signals), then the gate with `CLKOUTDIV` chosen for
  about 5 kHz of edges (at most 255). The tick count gives the duration of a
  run coarsely, which resolves the wraps of the 16-bit counter. The first
  and last edge must lie within one wrap (8.7 ms) of the start and stop, so
  `CLKOUT` must be faster than about 300 Hz. Afterwards, `CLKOUT` returns to
  the system PLL divided by 10. A pin interrupt on the unbonded `PIO1_11`
  also sees `CLKOUT` (tested), should TP9 be needed otherwise.
- The result is the number of `RCLK` cycles between the first and last edge
  (edges times divider) and their duration in FTM0 counts, whose clock is
  the FRO (7.5 MHz nominal, +/-1 %). The transmit blocks (`BLS`) completed
  during the gate, with their FTM0 counts, relate it to the transmit frame
  rate; this is exact while MCLK comes from the 10 MHz reference.

Results (December 2026, `aes42hat measure`, 1 s gate, 6 measurements each):

| Signal | Result |
|---|---|
| `ACLK` = 10 MHz reference | 208.3333 x fs, -0.2 .. +0.4 ppm from the expected value |
| `RXCKO` A / 8 (CMD 42 locked, 3.07 MHz) | -31.5 .. -33.1 ppm from 64 x fs (12 measurements), the phase meter reports -32.3 ppm |
| `RXCKO` A / 2 (12.3 MHz) | -31.9 .. -32.2 ppm from 256 x fs |
| `RXCKO` A / 1 (24.6 MHz) | -31.6 .. -32.6 ppm from 512 x fs |
| `RXCKO` A / 8, 0.1 s gate | -26.8 .. -34.7 ppm |

An earlier version counted the edges with an interrupt, which lost edges at
high rates through the interrupt latency; the DMA has no such problem, and
any `RXCKO` divider works, even at 24.6 MHz on `CLKIN` (specified up to
25 MHz).

### Receive path and SRC bypass

Implemented in firmware version 6 (2026-12-22).

Port A of each SRC4392 normally outputs the SRC output (AOUTS = 3 in register
0x03), so any input, synchronous or not, reaches the host at the local rate. A
source that is synchronous to the local clock doesn't need the SRC, and it is
better off without: the SRC isn't bit-transparent and adds its group delay.
With BYPASS (board control, channel block offset 0x20, bit 0), port A outputs
the receiver (DIR) output instead (AOUTS = 2). The SRC keeps tracking its
input meanwhile, so switching back to it is quick.

Two kinds of lock are told apart:

- **Receiver lock**: the DIR decodes the incoming signal. It says nothing
  about the relation to the local clock. The controller doesn't see the LOCK
  output (it only drives the LED), and the INT line carries only the buffer
  transfer interrupt, whose edge is also the phase capture. So RXLOCK (offset
  0x20, bit 6) is derived from the received blocks: at least 4 in the latest
  measurement window (the phase is valid), and no UNLOCK in the receiver
  status of the latest one. It is updated after every window, i.e. it follows
  the receiver with a delay of up to one window (256 ms at 48 kHz). A change
  sets the service request RXLOCK_CHANGED.
- **Frequency lock**: the incoming signal is synchronous to the local clock,
  with its frames close enough to the local ones for the DIR output to be
  taken over without slips. It is judged from the phase measurement
  (offsets 0x04..0x0A).

The firmware provides the mechanism only: it switches AOUTS as BYPASS says,
whatever the state of the input, and reports the measurements. The decision
when to bypass the SRC is the host's. The intended policy (Linux driver, `Capture
Path` = `Auto`; `SRC` and `Transparent` clear or set BYPASS permanently):

- Frequency lock when RXLOCK is set, the input has the local sampling rate
  (the deviation is valid and not at its limits, and RXCKR in register 0x13
  fits the local rate: at half the rate, the deviation reads 0 because every
  other block counts as missed), the phase is valid, its fractional
  part (the phase within a frame, 0 meaning the received preambles coincide
  with the transmitted ones) is within +/-25 % of a frame (AES11), and the
  phase moved by at most 1/32 frame since the previous window, for N = 4
  successive measurement windows. Without the last condition, a source
  still pulling in (a microphone in mode 2) passes through the range slowly
  enough to meet it for a few windows, and the bypass flapped.
- It is lost at an invalid phase, when RXLOCK goes away, at another sampling
  rate, or at the first window
  with the phase outside +/-25 % of a frame or moved by more than 1/8 frame.
  (With the limit of 1/32 frame kept while locked, a disturbance of the local
  clock could cause needless switching.)
- BYPASS only while frequency lock holds.
- Switched at any time, also while the host's PCM stream runs (with the
  HAT as clock provider it runs continuously anyway), and for each channel on
  its own: the channels' receive paths are independent. A switch changes the
  delay of that channel by the SRC's group delay; the host reports it.
  Measured at 48 kHz (CMD 42 test signal, register 0x03 switched during a
  recording): no muting, only the samples around the switch are disturbed,
  and the bypassed path is 5 samples earlier than the SRC path.

The measurement count (offset 0x0A) advances with every completed window, so
the host can tell new measurements from ones already seen. It is latched with
the phase and the deviation (offsets 0x04..0x0F are latched at the start of a
read transfer).

Where within a frame the SRC4392 takes the DIR output over into port A isn't
given in the data sheet. Measured on 2026-12-21 at 48 kHz with a CMD 42
locked in mode 2 on channel A, bypass set by hand (PASSTHRU, register 0x03 =
0x29): the microphone's test signal 1 (1 kHz sine at -12 dBFS, dithered,
+/-3 LSB from one period to the next) was recorded through the bypassed path
while the PLL target phase (offset 0x1A) moved the microphone through the
frame, 5 s per step (`~/bench/slipsweep.py`):

- Slips, i.e. the delay switching between 0 and 1 sample back and forth (tens
  to thousands of times in 5 s), only with the phase within the frame between
  +0.378 and +0.445 frame (about 1.4 us wide, far more than the microphone's
  25 ns rms jitter).
- No slip anywhere else, from +0.45 through +/-0.5 to +0.375.

Measured again on 2026-12-23 at 48, 96 and 192 kHz (`~/bench/slipflag.py`),
with a CMD 42 in pure mode. It has no test signal there, so repeated samples
were counted in its noise, amplified by 40 dB, while the phase moved once
through the whole frame in 40 s:

| Rate | Zone with many repeated samples | Distance from +0.25 frame |
|---|---|---|
| 48 kHz | +0.38..+0.42 frame | 0.13 frame, 2.7 us |
| 96 kHz | +0.40..+0.42 frame | 0.15 frame, 1.6 us |
| 192 kHz (both directions) | +0.40..+0.44 frame | 0.15 frame, 0.8 us |

The resolution is 0.02 frame, and single repeated samples go unnoticed in the
noise. The zone is thus fixed in frames, not in time, and the AES11 window of
+/-25 % around 0 keeps a margin of at least 0.13 frame to it at all rates. The
SRC4392 doesn't report these slips: its OSLIP flag only comes when the phase
passes about +/-0.5 frame (+0.48 to -0.50).

## I2C register maps

### Addresses 0x70 .. 0x73 (SRC4392 passthrough)

The register model is that of the SRC4392 in I2C mode: the first byte of a
write transfer is the register address, with the MSB as auto-increment (INC)
bit. Register 0x7F selects the page (0: control registers 0x01..0x33, 1: receive
C and U data, 2: transmit C and U data). See "Who controls the SRC4392" for
which writes take effect.

### Address 0x74 (Board control)

Board control functions are serviced by the control processor, independently of
the SRC4392 chips. The host processor will normally only need to access this,
and leave SRC4392 handling to the control processor.

The register space has 256 addresses. The first byte of a write transfer is
the register address. The address always increments after each data byte, in
reads and writes, and wraps from 0xFF to 0x00. Unassigned registers read as 0,
writes to them are ignored. The register set is developed incrementally.

The first 64 addresses hold the global functions, followed by a block of 48
addresses per channel, so that all registers of a channel can be read or
written in one transfer.

| Addr | Register description |
|------|----------------------|
| 0x00 | Reset, Initialization (not yet assigned) |
| 0x01 | Firmware version (read-only) |
| 0x02 | Transmit rate: bits 1..0 rate factor, 0 = WCLK off (reset value), 1 = single (32/44.1/48 kHz), 2 = double, 3 = quad rate. The factor also sets the SRC4392 clock dividers (MCLK / 512, 256, 128; 0 as single), see "Transmit rate and MCLK". Takes effect at the end of the transfer, together with a value written to 0x14..0x17 before, and restarts WCLK at the next `BLS` pulse, see "WCLK generation". Bit 6 (read-only): the last setting was rejected. Bit 7 (read-only): WCLK running |
| 0x03 | RCLK source: bits 2..0 channel driving `RCLK` with its `RXCKO` output: 0 = none (reset value), 1..4 = channel A..D, 5..7 act as 0; bits 5..4 RXCKOD divider (1, 2, 4, 8); takes effect at the end of the transfer, see "RCLK source". Bit 7 (read-only): selection in effect |
| 0x04..0x0B | Service request mask, one byte per service request status byte (see 0x75); reset value 0x01 in byte 0, else 0 |
| 0x0C | Console target: channel 0..3 that receives console data from the host UART; other values: none (reset value 0xFF) |
| 0x10 | PLL interval: bit periods (1.333 ms) between synchronization words, 24..255 (default 72 = 96 ms), common to all channels, see "Mode 2 PLL"; takes effect at the end of the transfer |
| 0x14..0x17 | MCLK frequency in Hz, 32 bits little endian (reset value 24576000), for PLL1 of the receivers. Takes effect with the next write of 0x02; reading gives the value in effect. See "Transmit rate and MCLK" |
| 0x20 | RCLK measurement: writing starts one at the end of the transfer, the value being the gate time in units of 10 ms (0 counts as 1); ignored while one is in progress. Read: bit 7 busy, bit 6 result valid, bit 5 no signal, bit 4 signal too slow. See "RCLK measurement" |
| 0x21 | CLKOUT divider used (read-only) |
| 0x22..0x23 | Transmit blocks during the gate, 0 if none (read-only) |
| 0x24..0x27 | RCLK cycles counted (read-only) |
| 0x28..0x2B | FTM0 counts over these cycles (7.5 MHz nominal, read-only) |
| 0x2C..0x2F | FTM0 counts over the transmit blocks (read-only) |
| 0x40..0x6F | Channel A |
| 0x70..0x9F | Channel B |
| 0xA0..0xCF | Channel C |
| 0xD0..0xFF | Channel D |

Registers of a channel block, by offset from its start:

| Offset | Register description |
|--------|----------------------|
| 0x00 | Mode, see below; takes effect at the end of the transfer |
| 0x01 | Channel status change detection mask, see below |
| 0x02 | User data change detection mask, see below |
| 0x03 | Phantom voltage, in units of 0.1 V (read-only), see "Other functions"; reading it clears PHANTOM_FAULT of the channel |
| 0x04..0x07 | Phase relative to the transmitted blocks (calibrated), signed, little endian, in units of 1/65536 frame (read-only), see "Phase detection"; 0x80000000: invalid |
| 0x08..0x09 | Frequency deviation, signed, little endian, in units of 0.01 ppm (read-only); 0x8000: invalid |
| 0x0A | Measurement count: phase measurement windows completed, modulo 256, common to all channels (read-only), see "Receive path and SRC bypass" |
| 0x0B | PLL update count, modulo 256, common to all channels (read-only) |
| 0x0C..0x0F | PLL status (read-only): word sent (13 bits), comparator output (signed, 1/4096 period), little endian |
| 0x10 | PLL control: bit 0 parallel instead of series controller structure, bit 1 send 8-bit words (default 0) |
| 0x12..0x13 | PLL Kp, unsigned Q8.8, little endian (default 1.0) |
| 0x14..0x15 | PLL Ki in 1/s, unsigned Q8.8 (default 1.0) |
| 0x16..0x17 | PLL Kd in s, unsigned Q8.8 (default 1.0) |
| 0x18 | PLL Dmax, maximum differential gain, 1..255 (default 8) |
| 0x1A..0x1B | PLL target phase, signed, in units of 1/65536 period (default 0) |
| 0x20 | Receive path: bit 0 BYPASS (1: port A takes the receiver (DIR) output instead of the SRC output); read-only: bit 6 RXLOCK (receiver lock), bit 7 bypass in effect (BYPASS, controller in control, no internal loopback); takes effect at the end of the transfer; reading it clears RXLOCK_CHANGED of the channel; see "Receive path and SRC bypass" |
| 0x21 | Mute (firmware 12): bit 0 INPUT, port A output (AMUTE, 0x03 bit 6), i.e. what the Pi receives, whatever its source; bit 1 OUTPUT, the transmitted audio data (TXMUTE, 0x08 bit 1), while channel status and user data go on; no effect with EXTLOOP = 3, which bypasses the transmitter. Both mute at once, without a ramp; not under host control (PASSTHRU); takes effect at the end of the transfer; reset value 0 |
| 0x22 | SRC processing (firmware 13), as register 0x2E: bit 5 AUTODEM (de-emphasis by the received channel status), bits 4..3 DEM (de-emphasis off, 48, 44.1, 32 kHz), bits 1..0 IGRP (64, 32, 16, 8 samples pre-buffered). DDN (bit 2) can't be set, as it causes aliasing unless the output rate is higher than the input rate |
| 0x23 | SRC output: bits 1..0 word length (0x2F bits 7..6): 0..3 = 24, 20, 18, 16 bits, dithered; bit 7 soft mute (0x2D bit 4), which ramps the attenuation down to silence and back. It is independent of the mute at 0x21 |
| 0x24, 0x25 | SRC output attenuation left and right (0x30, 0x31) in units of 0.5 dB |
| 0x26..0x2A | Receive error counts (firmware 14, read-only), modulo 256: status readings with PARITY, BPERR, UNLOCK, VBIT, OSLIP; see "Receive errors" |
| 0x2B | Automatic mute of the received signal (firmware 16), see "Automatic mute": bit 0 on loss of lock, bit 1 if it isn't audio, bit 2 on samples marked as invalid; not under host control (PASSTHRU), except bit 0, which stays as it was; takes effect at the end of the transfer; reset value 0 |
| 0x2C | Reasons for which it is muted at the moment (read-only): same bits; bit 3 no channel status yet |

0x22..0x25 take effect together at the end of the transfer; reset value 0. They
act on the output of the SRC, i.e. not on port A with the SRC bypassed or with
internal loopback, but also on the transmitted signal with EXTLOOP = 1.

The PLL parameters of a channel (0x10..0x1B) take effect at the end of the
transfer.

Offsets 0x04..0x0F of all channels are latched at the start of a read
transfer, so phase, frequency, update count and PLL status read in one
transfer belong together.

Channel mode register bits. They only act while the controller is in control;
under host control (PASSTHRU) the registers concerned are up to the host. After
reset, all bits are 0: no loopback, phantom power off, mode 2.

| Bit | Name | Meaning |
|-----|------|---------|
| 0 | PASSTHRU | 1: SRC4392 control registers under host control |
| 2:1 | EXTLOOP | Source of the transmitted signal: 0 = the Pi (Port A, no loopback), 1 = SRC output, 2 = receiver (DIR) output, 3 = input: the line receiver selected by the input multiplexer, routed to the line driver via the bypass multiplexer |
| 3 | INTLOOP | 1: Port A outputs its own input, i.e. the Pi receives its own I2S output |
| 4 | PHANTOM | 1: Phantom power on (ENx, GPO1 high) |
| 5 | REMOTE | Remote control in mode 2 (0) or mode 3 (1) (M3x, GPO2); only relevant with phantom power on |
| 6 | REPEAT | Remote command buffer (0x76) sent periodically instead of once per write |
| 7 | SYNC | Mode 2 PLL: synchronization words (direct command 3); only with PHANTOM and REMOTE = 0 |

The SRC4392 register fields concerned: TXIS (0x07 bits 4:3) for EXTLOOP 0..2;
LDMUX (0x08 bit 4) and BYPMUX (0x08 bits 7:6, set equal to RXMUX in 0x0D) for
EXTLOOP 3; AOUTS (0x03 bits 5:4) for INTLOOP; GPO1/GPO2 (0x1B/0x1C) for PHANTOM
and REMOTE. Without INTLOOP, AOUTS is as in the controller's configuration (SRC).
Receiver loopback (2) only gives a clean signal when the input is synchronous
to the local clock.

Change detection masks: a set bit enables change detection for a group of
bytes of the received data; a change in an enabled byte from one block to the
next sets CS_CHANGED or U_CHANGED in the channel's service request detail byte
(see 0x75). Reset value 0. Reserved bits read as 0.

| Bit | Channel status mask (offset 0x01) | User data mask (offset 0x02) |
|-----|------------------------------------|-------------------------------|
| 0 | Bytes 0..5, left subchannel | Byte 0, left subchannel |
| 1 | Bytes 6..13, left subchannel | Bytes 1..22, left subchannel |
| 2 | Bytes 14..21, left subchannel | Byte 23, left subchannel |
| 3 | Reserved | Reserved |
| 4..6 | Same as 0..2, right subchannel | Same as 0..2, right subchannel |
| 7 | Reserved | Reserved |

Channel status bytes 22 and 23 aren't subject to change detection. The user
data mask only makes sense when the user data is block structured as well, as
with AES42.

### Address 0x75 (Service request status)

This address needs no register address to be sent. The service request status
consists of 8 bytes, read in a simple read transfer. Every transfer starts at
byte 0, and the host reads only as many bytes as it is interested in. Bytes
beyond the eighth read as 0; it is always up to the host to end the transfer,
the target doesn't terminate it. The bytes are a snapshot taken when the address
byte arrives.

Byte 0 holds the global status bits:

| Bit | Name | Meaning |
|-----|------|---------|
| 0 | RESTARTED | The firmware was restarted since the last reading of byte 0 |
| 1 | ERROR | Error detected |
| 2 | — | Reserved |
| 3 | CONTROLLER | Controller request |
| 4..7 | CHANNEL A..D | Channel A..D request |

The following bytes each correspond to a bit in byte 0, in the same order, and
give details about the source(s) of the request: byte 1 error, byte 2 reserved,
byte 3 controller, bytes 4..7 channel A..D. RESTARTED has no detail byte. A
detail byte of 0 means "no request" or "no error". Bits 1..7 of byte 0 are set
exactly when the corresponding detail byte is non-zero, so the two are always
consistent.

Bits are cleared implicitly: RESTARTED when byte 0 is read, detail bits when
the host services the corresponding function. They can also be cleared
explicitly by a write transfer to 0x75 (again without register address): each
bit written as 1 is cleared, the bytes in the same order. Bits 1..7 of byte 0
can't be cleared on their own, as they follow the detail bytes.

The REQ/ISP line is pulled low while any status bit is set whose bit in the
service request mask (board control 0x04..0x0B, same layout) is set, and
released otherwise; it is never driven high, as it doubles as ISP entry input.
In mask byte 0, only bit 0 (RESTARTED) counts. After reset, only RESTARTED is
unmasked.

Detail bits defined so far:

| Byte | Bit | Meaning | Implicitly cleared by |
|------|-----|---------|-----------------------|
| 4..7 | 0 | CS_CHANGED: received channel status data of the channel changed | Reading channel status data of that channel (page 1, 0x00..0x2F) |
| 4..7 | 1 | U_CHANGED: received user data of the channel changed | Reading user data of that channel (page 1, 0x40..0x6F) |
| 4..7 | 2 | PHANTOM_FAULT: phantom voltage outside 10 V ± 0.5 V (AES42), while the controller has phantom power switched on | Reading the phantom voltage of that channel (board control, channel block offset 0x03); set again at the next measurement if the fault persists |
| 4..7 | 3 | RXLOCK_CHANGED: RXLOCK of the channel changed | Reading the receive path register of that channel (board control, channel block offset 0x20) |

Which bytes count for CS_CHANGED and U_CHANGED is set by the change detection
masks in board control (see there). After reset, the masks are 0, so no
changes are reported.

### Address 0x76 (Remote command buffer)

Each channel has a buffer of 64 bytes for AES42 remote control commands: 32
slots of two bytes, command byte and data byte (annex A). A slot with both bytes
0xFF is unused and sends nothing (it is not the "no operation" system command);
this is also the reset value. The first byte of a write transfer is the address:
bits 7..6 select the channel, bits 5..0 the byte offset. The address
increments after every byte, in reads and writes, so the buffers of all four
channels form one 256-byte address space.

The REPEAT bit in the channel's mode register (board control, channel block offset 0x00)
selects how the buffer is sent:

- REPEAT = 0: the host writes the buffer in one transfer; at the end of the
  transfer, one pass through the buffer is sent to the microphone. Every write
  transfer to the channel starts a new pass.
- REPEAT = 1: the buffer is sent periodically, so that settings made at the
  microphone in other ways (e.g. acoustically) are overridden.

Commands are only sent while the channel has phantom power on in mode 2. A pass
requested while this isn't the case is dropped.

The firmware multiplexes the remote control channel between these sources, in
order of priority: the synchronization commands of the mode 2 PLL (direct
command 3, inserted automatically with SYNC set), a pass through
the buffer (REPEAT = 0), console data, and the periodic buffer (REPEAT = 1),
which pauses while there is anything else to send.

Console data (SCHOEPS console mode) comes from the host UART: bytes received
there go to the microphone selected as console target (board control 0x0C), as
console sequences: command 33 followed by data bytes back to back, then a
break. When the target changes, the previous one gets command 34 with
data byte 0, which ends console mode. The command bytes used are 0x33 and 0x34:
that is what the CMD 42 (software 03.00) expects, while AES42 table A.10 would
give 0xF0 and 0xF8 (command number - 3 in the extended address bits 7..3),
which the CMD 42 ignores. Verified with a CMD 42: console mode is entered (the
right subchannel's channel status then indicates IEC 62537 user data) and
ended again, without affecting the microphone settings.

A synchronization command has the lower 5 bits of its word in bits 7..3 of the
command byte, so with the value 6 it is 0x34 as well, and ended console mode in
the middle of a session (one in 32 commands). Since firmware 11, the value 7 is
sent instead, a difference of one LSB of 13 bits. Verified with a CMD 42, SYNC
set: 780 characters without a loss or restart.

Characters that arrive back to back from the host are occasionally lost (4 of
300 with a CMD 42; none when they were sent singly with pauses, or through the
remote command buffer), cause not examined. A host program should pause after
each character, as `web/aes42hat-web` does (10 ms).

Each console sequence currently carries a single data byte, i.e. some 31
characters per second. With longer sequences, the CMD 42 receives the bytes
after the 16th bit of the frame (command byte and first data byte) wrongly:
zeros turn into ones, depending on the bit pattern. Frames of 16 bits, as for
normal commands, are always received correctly. The bit rate makes no
difference (also tried at 689 bit/s); a look at the phantom voltage waveform
during a longer sequence should show whether the cause is the pulse shape or
the microphone's decoder.

The firmware sends XOFF to the host when its console input buffer (64 bytes) is
nearly full, and XON when it has drained. Console output from the microphone (in
the right subchannel's user bits, IEC 62537 format) is forwarded to the host
UART, see "Console mode through UART1".

### Address 0x77 (reserved)

No function is assigned yet for this address.
