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

/** AES42HAT specific register set for the host.
 *
 * The first byte of a write transfer is the register address (7 bits, the
 * MSB is ignored). The address increments after every data byte, in reads
 * and writes, and wraps from 0x7F to 0x00. Reading an unassigned register
 * returns 0, writing it has no effect.
 *
 * Register map (see the firmware Readme, "Address 0x74 (Board control)"):
 * - 0x04..0x0B Service request mask, one byte per status byte (see
 *   ServiceRequest).
 * - 0x0C Console target: channel 0..3 that receives the console data from
 *   the host UART, any other value: none (reset value 0xFF).
 * - 0x10..0x13 Mode of channel A..D, see the Mode bits. Takes effect at the
 *   end of the transfer.
 * - 0x14..0x17 Channel status change detection mask of channel A..D.
 * - 0x18..0x1B User data change detection mask of channel A..D.
 * - 0x20..0x23 Phantom voltage of channel A..D in units of 0.1 V (read-only);
 *   reading it clears ServiceRequest::PHANTOM_FAULT of the channel.
 * - 0x30..0x3F Phase of channel A..D relative to BLS, 32 bits signed, little
 *   endian, in units of 1/65536 frame (read-only, see PhaseMeter); 0x80000000
 *   when invalid.
 * - 0x40..0x47 Frequency deviation of channel A..D, 16 bits signed, little
 *   endian, in units of 0.01 ppm (read-only); 0x8000 when invalid.
 *   Phase and frequency are latched at the start of a read transfer.
 * - 0x50..0x5B Mode 2 PLL parameters (see Pll::Params), all channels; they
 *   take effect at the end of the transfer: 0x50 interval in bit periods
 *   (24..255), 0x51 control bits, 0x52/0x53 Kp, 0x54/0x55 Ki (1/s),
 *   0x56/0x57 Kd (s), each unsigned Q8.8 little endian, 0x58 Dmax (1..255),
 *   0x5A/0x5B target phase, signed, 1/65536 period.
 * - 0x5F Count of PLL updates, modulo 256 (read-only).
 * - 0x60..0x6F PLL status of channel A..D, 4 bytes each (read-only): word
 *   sent (13 bits), comparator output (signed, 1/4096 period), little
 *   endian. 0x5F..0x6F are latched at the start of a read transfer.
 * - 0x7F Firmware version.
 */
export class BoardControl : public lpc865::I2cTarget::Callback {
public:
    static constexpr uint8_t address = 0x74;
    static constexpr uint8_t firmwareVersion = 0x01;

    static constexpr unsigned channels = 4;

    enum Reg : uint8_t {
        SRMASK = 0x04,      //!< 8 bytes, one per service request status byte
        CONSOLE = 0x0C,     //!< Console target channel (0..3), other values: none
        MODE = 0x10,        //!< One per channel
        CSMASK = 0x14,      //!< Channel status change detection mask, one per channel
        UMASK = 0x18,       //!< User data change detection mask, one per channel
        VPHANTOM = 0x20,    //!< Phantom voltage, one per channel, 0.1 V units, read-only
        PHASE = 0x30,       //!< Phase, 4 bytes per channel, 1/65536 frame, read-only
        FREQ = 0x40,        //!< Frequency deviation, 2 bytes per channel, 0.01 ppm, read-only
        PLLPAR = 0x50,      //!< PLL parameters, 12 bytes
        PLLCOUNT = 0x5F,    //!< PLL update count, read-only
        PLLSTAT = 0x60,     //!< PLL status, 4 bytes per channel, read-only
        VERSION = 0x7F,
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

    BoardControl(std::span<Channel> chans, ServiceRequest &sr, PhantomMonitor &phantom, RemoteControl &remote, PhaseMeter &phase, Pll &pll);

private:
    uint8_t read(uint8_t reg);
    void write(uint8_t reg, uint8_t val);
    void storePllParams();      //!< Copy the PLL parameters into the registers

    uint8_t addr_;          //!< Current register address
    bool expectReg_;        //!< True when expecting the register address byte
    uint8_t mode_[channels];    //!< Channel modes as in effect
    uint8_t newMode_[channels]; //!< Channel modes as written by the host
    uint8_t csMask_[channels];  //!< Channel status change detection masks
    uint8_t uMask_[channels];   //!< User data change detection masks
    int32_t phase_[channels];   //!< Phases latched at the start of a read transfer
    int16_t freq_[channels];    //!< Frequency deviations, likewise
    static constexpr unsigned pllParSize = 12;
    uint8_t pllPar_[pllParSize];    //!< PLL parameter registers
    bool pllDirty_;             //!< PLL parameters written in this transfer
    Pll::Status pllStat_[channels]; //!< PLL status, latched at the start of a read transfer
    uint8_t pllCount_;          //!< PLL update count, likewise
    std::span<Channel> chans_;
    ServiceRequest &sr_;
    PhantomMonitor &phantom_;
    RemoteControl &remote_;
    PhaseMeter &phaseMeter_;
    Pll &pll_;
};

//!@}
