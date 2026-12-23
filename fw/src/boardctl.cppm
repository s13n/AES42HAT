/** @file
 * Board control, I2C target address 0x74.
 *
 * @addtogroup AES42HAT_host
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
#include <span>
export module boardctl;
import i2c_tgt_drv;
import channel;
import svcreq;
import phantom;
import remote;
import phase;
import pll;
import wclk;
import rclk;
import rclkmeter;

/** AES42HAT specific register set for the host.
 *
 * 256 registers. The first byte of a write transfer is the register address.
 * The address always increments after every data byte, in reads and writes,
 * and wraps from 0xFF to 0x00. Reading an unassigned register returns 0,
 * writing it has no effect.
 *
 * Register map (see the firmware Readme, "Address 0x74 (Board control)"):
 * 0x00..0x3F global registers:
 * - 0x01 Firmware version.
 * - 0x02 Transmit rate: bits 1..0 rate factor, 0 = WCLK off, 1 = single
 *   (32/44.1/48 kHz), 2 = double, 3 = quad rate; WCLK runs at the single
 *   rate. The factor also sets the clock dividers of the SRC4392 (MCLK / 512,
 *   256, 128; 0 as single rate). Takes effect at the end of the transfer,
 *   together with a value written to 0x14..0x17 before (see WordClock,
 *   Channel::setClock). Bit 6
 *   (read-only): the last setting of 0x02 or 0x14..0x17 was rejected, see
 *   there. Bit 7 (read-only): WCLK running.
 * - 0x03 RCLK source: bits 2..0 channel driving RCLK with its RXCKO, 0 =
 *   none, 1..4 = A..D (5..7 act as 0); bits 5..4 RXCKOD divider. Takes
 *   effect at the end of the transfer (see RclkSource). Bit 7 (read-only):
 *   in effect.
 * - 0x04..0x0B Service request mask, one byte per status byte (see
 *   ServiceRequest).
 * - 0x0C Console target: channel 0..3 that receives the console data from
 *   the host UART, any other value: none (reset value 0xFF).
 * - 0x10 Mode 2 PLL interval: bit periods between synchronization words
 *   (24..255), all channels; takes effect at the end of the transfer.
 * - 0x14..0x17 MCLK frequency in Hz, 32 bits little endian (reset value
 *   24576000), for PLL1 of the receivers (MCLK * J.D / P = 98.304 MHz).
 *   A value written takes effect together with the rate factor, at the end
 *   of the next transfer that writes 0x02, so the two are checked as one: a
 *   combination outside 10..27.7 MHz or above 216 kHz frame rate (MCLK
 *   divided by 512, 256 or 128) is rejected, both keep the values in effect
 *   and bit 6 of 0x02 is set. Reading gives the value in effect.
 * - 0x20 RCLK measurement (see RclkMeter): writing starts one at the end of
 *   the transfer, the value being the gate time in units of 10 ms; reading
 *   gives the status bits. 0x21 CLKOUT divider used, 0x22..0x23 reference
 *   blocks, 0x24..0x27 RCLK cycles, 0x28..0x2B FTM0 counts over them,
 *   0x2C..0x2F FTM0 counts over the reference blocks; read-only, little
 *   endian.
 *
 * 0x40 + 0x30 * n: block of channel n (A..D at 0x40, 0x70, 0xA0, 0xD0),
 * offsets:
 * - 0x00 Mode, see the Mode bits. Takes effect at the end of the transfer.
 * - 0x01 Channel status change detection mask.
 * - 0x02 User data change detection mask.
 * - 0x03 Phantom voltage in units of 0.1 V (read-only); reading it clears
 *   ServiceRequest::PHANTOM_FAULT of the channel.
 * - 0x04..0x07 Phase relative to the transmitted blocks, 32 bits signed,
 *   little endian, in units of 1/65536 frame (read-only, see PhaseMeter);
 *   0x80000000 when invalid.
 * - 0x08..0x09 Frequency deviation, 16 bits signed, little endian, in units
 *   of 0.01 ppm (read-only); 0x8000 when invalid.
 * - 0x0A Measurement count: windows evaluated by the PhaseMeter, modulo
 *   256, common to all channels (read-only).
 * - 0x0B Count of PLL updates, modulo 256, common to all channels
 *   (read-only).
 * - 0x0C..0x0F PLL status (read-only): word sent (13 bits), comparator
 *   output (signed, 1/4096 period), little endian.
 * - 0x10..0x1B Mode 2 PLL parameters of the channel (see Pll::Params); they
 *   take effect at the end of the transfer: 0x10 control bits, 0x12/0x13 Kp,
 *   0x14/0x15 Ki (1/s), 0x16/0x17 Kd (s), each unsigned Q8.8 little endian,
 *   0x18 Dmax (1..255), 0x1A/0x1B target phase, signed, 1/65536 period.
 * - 0x20 Receive path: bit 0 BYPASS, port A takes the receiver (DIR) output
 *   instead of the SRC output (Channel::setBypass), takes effect at the end
 *   of the transfer; bit 6 RXLOCK (read-only): at least PhaseMeter::minBlocks
 *   blocks received in the latest window, the latest without UNLOCK; bit 7
 *   (read-only): the bypass is in effect. Reading it clears
 *   ServiceRequest::RXLOCK_CHANGED of the channel.
 * - 0x21 Mute: bit 0 INPUT, port A output (what the Pi receives), bit 1
 *   OUTPUT, transmitted audio data (Channel::setMute); takes effect at the
 *   end of the transfer.
 * - 0x22..0x25 Processing by the SRC (Channel::setSrc): 0x22 as register
 *   0x2E, i.e. bit 5 AUTODEM, bits 4..3 DEM, bits 1..0 IGRP (bit 2, DDN, reads
 *   as 0); 0x23 bits 1..0 output word length (24, 20, 18, 16 bits), bit 7
 *   soft mute; 0x24,
 *   0x25 attenuation left and right in units of 0.5 dB. They take effect
 *   together at the end of the transfer.
 * - 0x26..0x2A Receive error counts, modulo 256 (read-only), see
 *   Channel::RxError: parity, coding, loss of lock, invalid samples, slips.
 * - 0x2B Automatic mute of the received signal, see Channel::AutoMute: bit 0
 *   on loss of lock, bit 1 if it isn't audio, bit 2 on invalid samples.
 * - 0x2C Reasons for which it is muted at the moment (read-only), same bits,
 *   bit 3 waiting for the first channel status.
 * 0x04..0x0F of all channels are latched at the start of a read transfer.
 */
export class BoardControl : public lpc865::I2cTarget::Callback, public PhaseMeter::Listener {
public:
    static constexpr uint8_t address = 0x74;
    static constexpr uint8_t firmwareVersion = 0x10;

    static constexpr uint32_t mclkDefault = 24576000;   //!< Hz, as in the SRC4392 initialization
    static constexpr uint32_t mclkMin = 10000000;       //!< Hz
    static constexpr uint32_t mclkMax = 27700000;       //!< Hz, SRC4392 limit
    static constexpr uint32_t frameRateMax = 216000;    //!< Hz, SRC4392 limit

    static constexpr unsigned channels = 4;

    /** Global registers. */
    enum Reg : uint8_t {
        VERSION = 0x01,
        RATE = 0x02,        //!< Transmit rate factor, bits 1..0
        RCLK = 0x03,        //!< RCLK source channel and RXCKO divider
        SRMASK = 0x04,      //!< 8 bytes, one per service request status byte
        CONSOLE = 0x0C,     //!< Console target channel (0..3), other values: none
        PLLINT = 0x10,      //!< PLL interval in bit periods
        MCLK = 0x14,        //!< MCLK frequency in Hz, 4 bytes
        RCLKMEAS = 0x20,    //!< RCLK measurement: start (gate time) / status
        RCLKRES = 0x21,     //!< RCLK measurement results, 15 bytes
        CHANNEL = 0x40,     //!< Start of the channel blocks
    };
    static constexpr unsigned channelSize = 0x30;   //!< Registers per channel block
    static_assert(CHANNEL + channels * channelSize == 0x100, "channel blocks must fill the register space");

    /** Registers in a channel block, offsets from its start. */
    enum ChanReg : uint8_t {
        MODE = 0x00,
        CSMASK = 0x01,      //!< Channel status change detection mask
        UMASK = 0x02,       //!< User data change detection mask
        VPHANTOM = 0x03,    //!< Phantom voltage, 0.1 V units, read-only
        PHASE = 0x04,       //!< Phase, 4 bytes, 1/65536 frame, read-only
        FREQ = 0x08,        //!< Frequency deviation, 2 bytes, 0.01 ppm, read-only
        MEASCOUNT = 0x0A,   //!< Measurement count, read-only
        PLLCOUNT = 0x0B,    //!< PLL update count, read-only
        PLLSTAT = 0x0C,     //!< PLL status, 4 bytes, read-only
        PLLPAR = 0x10,      //!< PLL parameters, 12 bytes
        RXPATH = 0x20,      //!< Receive path: SRC bypass, receiver lock
        MUTE = 0x21,        //!< Mute of the input and the output
        SRCSET = 0x22,      //!< Processing by the SRC, 4 bytes
        RXERR = 0x26,       //!< Receive error counts, 5 bytes, read-only
        AUTOMUTE = 0x2B,    //!< Reasons to mute the received signal automatically (Channel::AutoMute)
        AUTOMUTED = 0x2C,   //!< Those for which it is muted at the moment, read-only
    };

    /** Bits of the second SRC processing register. */
    enum SrcOutBits : uint8_t {
        SRC_OWL = 0x03,     //!< Output word length
        SRC_MUTE = 0x80,    //!< Soft mute of the SRC's output
    };

    /** Bits of the mute register. */
    enum MuteBits : uint8_t {
        MUTE_IN = 0x01,     //!< Port A output, i.e. what the Pi receives
        MUTE_OUT = 0x02,    //!< Transmitted audio data
    };

    /** Bits of the receive path register. */
    enum RxPathBits : uint8_t {
        BYPASS = 0x01,      //!< Port A takes the receiver (DIR) output instead of the SRC output
        RXLOCK = 0x40,      //!< Read-only: the receiver is locked
        BYPASSED = 0x80,    //!< Read-only: the bypass is in effect
    };

    /** Fields of the channel mode registers. */
    enum ModeBits : uint8_t {
        PASSTHRU = 0x01,    //!< SRC4392 control registers under host control
        EXTLOOP = 0x06,     //!< External loopback (2 bits): source of the transmitted signal
        INTLOOP = 0x08,     //!< Internal loopback: the Pi receives its own I2S output
        PHANTOM = 0x10,     //!< Phantom power on
        REMOTE = 0x20,      //!< Remote control: 0 = mode 2, 1 = mode 3
        REPEAT = 0x40,      //!< Remote command buffer sent periodically instead of once
        SYNC = 0x80,        //!< Mode 2 PLL (direct command 3), with PHANTOM and mode 2
        MODEMASK = 0xFF,
    };
    static constexpr unsigned EXTLOOP_SHIFT = 1;    //!< 0: Pi, 1: SRC, 2: receiver, 3: input

    bool select(uint8_t) override;
    void deselect() override;
    uint8_t getTxByte() override;
    void putRxByte(uint8_t) override;

    void measured() override;   //!< After each measurement window: receiver lock

    BoardControl(std::span<Channel> chans, ServiceRequest &sr, PhantomMonitor &phantom, RemoteControl &remote, PhaseMeter &phase, Pll &pll, WordClock &wclk, RclkSource &rclk, RclkMeter &rclkMeter);

private:
    uint8_t read(uint8_t reg);
    void write(uint8_t reg, uint8_t val);
    uint8_t readChannel(unsigned ch, unsigned off);
    void writeChannel(unsigned ch, unsigned off, uint8_t val);
    void storePllParams(unsigned ch);   //!< Copy the PLL parameters of ch into the registers
    void applyClock();          //!< Check and apply the rate factor and MCLK frequency written

    uint8_t addr_;          //!< Current register address
    bool expectReg_;        //!< True when expecting the register address byte
    uint8_t mode_[channels];    //!< Channel modes as in effect
    uint8_t newMode_[channels]; //!< Channel modes as written by the host
    uint8_t csMask_[channels];  //!< Channel status change detection masks
    uint8_t uMask_[channels];   //!< User data change detection masks
    int32_t phase_[channels];   //!< Phases latched at the start of a read transfer
    int16_t freq_[channels];    //!< Frequency deviations, likewise
    static constexpr unsigned pllParSize = 12;
    uint8_t rate_;              //!< Transmit rate factor in effect
    uint8_t newRate_;           //!< Transmit rate factor as written
    bool rateDirty_;            //!< Rate written in this transfer
    uint32_t mclk_;             //!< MCLK frequency in effect (Hz)
    uint32_t newMclk_;          //!< MCLK frequency as written
    bool mclkDirty_;            //!< MCLK frequency written since the last write of the rate
    bool clockRejected_;        //!< The last rate or MCLK setting was rejected
    uint8_t rclkReg_;           //!< RCLK source register as written
    bool rclkDirty_;            //!< RCLK source written in this transfer
    uint8_t measGate_;          //!< RCLK measurement gate time as written
    bool measStart_;            //!< RCLK measurement requested in this transfer
    uint8_t pllInterval_;       //!< PLL interval register
    bool pllIntDirty_;          //!< PLL interval written in this transfer
    uint8_t pllPar_[channels][pllParSize];  //!< PLL parameter registers per channel
    uint8_t pllDirty_;          //!< Channels whose PLL parameters were written in this transfer (bit mask)
    Pll::Status pllStat_[channels]; //!< PLL status, latched at the start of a read transfer
    uint8_t pllCount_;          //!< PLL update count, likewise
    uint8_t measCount_;         //!< Measurement count, likewise
    uint8_t rxPath_[channels];  //!< Receive path registers as written (BYPASS)
    uint8_t rxPathDirty_;       //!< Channels whose receive path was written in this transfer (bit mask)
    uint8_t mute_[channels];    //!< Mute registers as written
    uint8_t autoMute_[channels];    //!< Automatic mute registers as written
    uint8_t autoMuteDirty_;     //!< Channels whose automatic mute was written in this transfer (bit mask)
    static constexpr unsigned srcSetSize = 4;
    uint8_t srcSet_[channels][srcSetSize];  //!< SRC processing registers as written
    uint8_t srcSetDirty_;       //!< Channels whose SRC processing was written in this transfer (bit mask)
    uint8_t muteDirty_;         //!< Channels whose mute was written in this transfer (bit mask)
    bool volatile rxLock_[channels];    //!< Receiver lock, as of the latest measurement
    std::span<Channel> chans_;
    ServiceRequest &sr_;
    PhantomMonitor &phantom_;
    RemoteControl &remote_;
    PhaseMeter &phaseMeter_;
    Pll &pll_;
    WordClock &wclk_;
    RclkSource &rclk_;
    RclkMeter &rclkMeter_;
};

//!@}
