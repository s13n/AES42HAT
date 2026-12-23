/** @file
 * object representing a channel with one SRC4392
 *
 * @addtogroup Channel
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstddef>
#include <cstdint>
#include <initializer_list>
export module channel;
import i2c_tgt_drv;
import nvic_drv;
import src4392_drv;
import ti.SRC4392;
import ftm_drv;
import pint_drv;
import srcbus;
import handler;
import svcreq;
import phase;

/** Object representing an AES42 channel.
 *
 * The channel object represents an SRC4392 with its associated circuitry.
 * It processes the interrupt coming from the interrupt pin of the SRC4392,
 * which is received as a pin interrupt, but also triggers a capture event
 * on FTM0. The capture event doesn't cause an interrupt, even though it
 * could, because pin interrupts are more direct and efficient. The interrupt
 * passes the capture, and that of the reference channel (BLS), to the phase
 * meter.
 *
 * In normal operation, the interrupt is set up to fire once for each block
 * received on the DIR of the channel. This signals that
 * - A phase measurement was taken by FTM0
 * - A new block of channel status and user data has been received
 *
 * The interrupt requests a receive sequence from the SrcBus. When it has
 * completed, the received status, channel status and user data are compared
 * with, and copied to, the host side image in src_, unless the host is
 * accessing it at the moment.
 *
 * The channel is also attached to the I2C target interface, so that the
 * host can set and get register settings of the SRC4392. The host has
 * the impression of talking directly to an SRC4392 in this way. While the
 * host accesses the channel, copying from and to the SPI side is suspended.
 *
 * Host writes to the page 0 control registers only take effect while the
 * SRC4392 is under host control (passthrough flag in board control); they
 * are ignored otherwise. The RESET bit of register 0x01 is never passed on.
 * Writes to page 2 (transmit C/U data) are always accepted, writes to page 1
 * (receive C/U data) never. Reads are possible in either case.
 */
export class Channel : public lpc865::I2cTarget::Callback, public arm::Interrupt, public SrcBus::Client {
public:
    struct Integration {
        ti::SRC4392::Intgr in;
        uint16_t irq:3;     //!< PINT channel for this channel
        uint16_t tch:3;     //!< Timer channel associated with this channel
        uint16_t rch:3;     //!< Reference channel in timer to compare timestamps with
        std::initializer_list<std::byte> init;  //!< Initialization data for SRC registers
    };

    bool select(uint8_t) override;
    void deselect() override;
    uint8_t getTxByte() override;
    void putRxByte(uint8_t) override;

    void isr() override;

    void rxDone(SrcBus::RxBlock const &) override;
    bool txPrepare(SrcBus::TxBlock &) override;
    void regPrepare(SrcBus::RegBlock &) override;
    void regDone() override;

    /** Source of the transmitted signal (external loopback). */
    enum class TxSource : uint8_t {
        pi,         //!< Port A, i.e. the Pi's I2S output (no loopback)
        src,        //!< Output of the SRC
        dir,        //!< Output of the receiver (DIR)
        input,      //!< Line receiver selected by the input multiplexer, via the bypass multiplexer
    };

    /** Channel mode, as set via board control. */
    struct Mode {
        bool host = false;      //!< Control registers under host control (passthrough)
        TxSource tx = TxSource::pi;
        bool intloop = false;   //!< Port A outputs its own input: the Pi receives its own output
        bool phantom = false;   //!< Phantom power on (ENx, driven by GPO1)
        bool mode3 = false;     //!< Remote control in mode 3 instead of mode 2 (M3x, driven by GPO2)
        bool operator==(Mode const &) const = default;
    };

    /** Apply the channel mode from board control.
     *
     * Handing the control registers back from the host restores the
     * controller's configuration. All other mode settings only act while the
     * controller is in control; under host control, the registers concerned
     * are the host's business.
     */
    void setMode(Mode const &mode);

    /** Set the change detection masks from board control.
     * @param cs Channel status mask byte: bits 0..2 enable change detection
     *           for bytes 0..5, 6..13, 14..21 of the left subchannel, bits
     *           4..6 the same for the right subchannel.
     * @param u  User data mask byte: bits 0..2 enable change detection for
     *           byte 0, bytes 1..22, byte 23 of the left subchannel, bits
     *           4..6 the same for the right subchannel.
     */
    void setChangeMask(uint8_t cs, uint8_t u);

    /** Write the cached register data to the SRC chip */
    void updateSrcCtrl() { requestRegs(); }

    /** Set the recovered clock output RXCKO, which drives RCLK (see RclkSource).
     * With the output enabled, PLL2 also free runs on loss of lock (LOL).
     * Like the mode, this only acts while the controller is in control.
     * @param on  RXCKOE: output enabled; else high impedance
     * @param div RXCKOD: divider of the PLL2 output, 0..3 = 1, 2, 4, 8
     */
    void setRclk(bool on, uint8_t div);

    /** Port A output source: the receiver (DIR) output instead of the SRC
     * output (AOUTS, 0x03 bits 5:4), see "Receive path and SRC bypass" in the
     * Readme. Like the mode, this only acts while the controller is in
     * control; internal loopback takes precedence. */
    void setBypass(bool on);

    /** Mute the audio data; takes effect at once, without a ramp. Like the
     * mode, this only acts while the controller is in control.
     * @param in  Port A output, i.e. what the Pi receives, whatever its source
     *            (AMUTE, 0x03 bit 6)
     * @param out Transmitter (TXMUTE, 0x08 bit 1); channel status and user
     *            data go on. No effect with TxSource::input, which bypasses
     *            the transmitter. */
    void setMute(bool in, bool out);

    /** Reasons to mute the received signal automatically, bit mask. */
    enum AutoMute : uint8_t {
        NOLOCK = 0x01,      //!< Loss of lock, by the chip (RXAMLL, 0x0E bit 3)
        NONAUDIO = 0x02,    //!< Not linear PCM by the channel status, or a data stream detected by the chip
        NOTVALID = 0x04,    //!< Samples marked as invalid
        WAITING = 0x08,     //!< With NONAUDIO: no channel status received yet (only reported)
    };
    static constexpr uint8_t autoMuteMask = NOLOCK | NONAUDIO | NOTVALID;

    /** Mute the received signal for the reasons in the mask: on port A unless
     * it outputs its own input, and on the transmitter where that sends the
     * received signal. NOLOCK zeroes the receiver's output, the other two act
     * as setMute(). Like the mode, this only acts while the controller is in
     * control. */
    void setAutoMute(uint8_t mask);

    /** Reasons for which the received signal is muted at the moment. */
    uint8_t autoMuted() const;

    /** Processing by the SRC, in register format. It acts on the SRC's output,
     * hence not on port A with the SRC bypassed. */
    struct Src {
        uint8_t ctrl = 0;       //!< 0x2E: AUTODEM (bit 5), DEM (4:3), IGRP (1:0)
        uint8_t owl = 0;        //!< Output word length (0x2F bits 7:6): 0..3 = 24, 20, 18, 16 bits
        uint8_t att[2] = {};    //!< 0x30, 0x31: attenuation left and right, 0.5 dB units
        bool mute = false;      //!< Soft mute (0x2D bit 4): ramps the attenuation; unlike setMute()
        bool operator==(Src const &) const = default;
    };
    static constexpr uint8_t srcCtrlMask = 0x3B;    //!< Without DDN, which would alias

    /** Set the SRC's processing. Like the mode, this only acts while the
     * controller is in control. */
    void setSrc(Src const &src);

    /** True when the bypass is requested and in effect (controller in
     * control, no internal loopback). */
    bool bypassActive() const { return bypass_ && !mode_.host && !mode_.intloop; }

    /** True when the receiver status of the latest received block reports
     * UNLOCK (register 0x14 bit 2). Only updated with received blocks. */
    bool unlocked() const;

    /** Clock setting, derived from the transmit rate factor and the MCLK
     * frequency by board control.
     * - div: code of the Port A master clock divider (ADIV, 0x04 bits 1:0)
     *   and the transmitter clock divider (TXDIV, 0x07 bits 6:5): 0 = 128,
     *   1 = 256, 2 = 384, 3 = 512.
     * - p, j, d: PLL1 of the receiver, MCLK * J.D / P = 98.304 MHz (0x0F..0x11).
     * The defaults match the initialization data (24.576 MHz, single rate).
     */
    struct Clock {
        uint8_t div = 3;
        uint8_t p = 2;
        uint8_t j = 8;
        uint16_t d = 0;
        bool operator==(Clock const &) const = default;
    };

    /** Set the clock dividers and PLL1 from board control. Like the mode,
     * this only acts while the controller is in control. */
    void setClock(Clock const &clk);

    /** True when every register write requested so far has completed. */
    bool regsWritten() const { return regDoneGen_ == regGen_; }

    /** Handler to post when a register write sequence has completed. */
    void notifyRegDone(Handler *h) { regListener_ = h; }

    uint32_t changes() const { return changes_; }

    /** Errors reported by the receiver, counted by type. */
    enum RxError : uint8_t {
        PARITY,         //!< Parity error
        CODING,         //!< Bipolar encoding error
        UNLOCK,         //!< Loss of receiver lock
        INVALID,        //!< Validity bit set: samples marked as invalid by the source
        SLIP,           //!< Port A repeated or lost samples of the receiver (OSLIP)
    };
    static constexpr unsigned rxErrors = 5;

    /** Status readings with error e, modulo 256. As the interrupt pauses after
     * an error, this isn't the number of the errors themselves.
     * Only counted while blocks are received, up to the loss of lock. */
    uint8_t errorCount(unsigned e) const { return e < rxErrors ? errors_[e] : 0; }

    /** Called with every transmitted block (BLS), in interrupt context: ends
     * the pauses after an error. */
    void tick();

    /** True if the received channel status of the right subchannel indicates
     * user data per IEC 62537, as a microphone in (Schoeps) console mode does. */
    bool consoleMode() const;

    Channel(Integration const &in, SrcBus &bus, lpc865::Ftm &ftm, lpc865::Pint &pint, ServiceRequest &sr, PhaseMeter &phase);

private:
    void applyMode();           //!< Set the mode dependent register fields in the image
    void requestRegs();         //!< Request writing the register image to the chip
    uint8_t rxMask() const { return validHold_ ? 0x55 : 0x75; }     //!< 0x16, with or without VBIT
    bool rxStatus(uint8_t st2, uint8_t st3);    //!< Evaluate the status of a receive sequence
    void rxAudio(SrcBus::RxBlock const &blk);   //!< Look for a data stream instead of audio in a good block
    /** True if the received signal is muted by the controller, not the chip */
    bool softAutoMute() const { return autoMuted() & ~NOLOCK; }
    void updateAutoMute();      //!< Mute or unmute, if softAutoMute() has changed
    /** Number of blocks at the transmit rate for n at single rate */
    uint8_t atRate(uint8_t n) const { return clock_.div == 3 ? n : clock_.div == 1 ? 2 * n : 4 * n; }

    /** RXCKO setting, as set by setRclk(). */
    struct Rclk {
        bool on = false;
        uint8_t div = 0;
        bool operator==(Rclk const &) const = default;
    };

    uint8_t addr_;              //!< Current register address byte (MSB = INC bit) in I2C access
    bool expectReg_;            //!< True when expecting register address byte from I2C
    std::byte page_;            //!< Page in access from the I2C side
    bool volatile suspended_;   //!< Host accesses the channel: no copying to/from the SPI side
    bool volatile pg0wb_;       //!< Page 0 (Control registers) needs writing back to chip
    bool volatile txDirty_;     //!< Page 2 (DIT CS&U data) changed by the host
    bool volatile hostCtl_;     //!< Control registers are under host control (passthrough)
    uint8_t cuRead_;            //!< Service request bits for page 1 data read in the current transfer
    Mode mode_;                 //!< Channel mode as set via board control
    Rclk rclk_;                 //!< RXCKO setting
    bool bypass_;               //!< Port A outputs the DIR output instead of the SRC output
    bool muteIn_;               //!< Port A output muted
    bool muteOut_;              //!< Transmitter audio data muted
    Src srcSet_;                //!< Processing by the SRC
    Clock clock_;               //!< Clock dividers and PLL1
    uint32_t volatile regGen_;      //!< Register writes requested
    uint32_t volatile regSentGen_;  //!< regGen_ when the last register write started
    uint32_t volatile regDoneGen_;  //!< regGen_ of the last register write completed
    Handler *regListener_;      //!< Posted when a register write has completed
    uint64_t volatile csEnable_;    //!< Bit per page 1 C buffer byte (0x00..0x2F) under change detection
    uint64_t volatile uEnable_;     //!< Bit per page 1 U buffer byte (0x40..0x6F) under change detection
    static constexpr uint8_t pauseTicks = 2;    //!< Blocks (BLS) without receive interrupt after an error
    static constexpr uint8_t validTicks = 250;  //!< Blocks with VBIT masked after it was reported
    uint16_t capture_;          //!< Capture of the interrupt being served
    uint16_t captureRef_;       //!< BLS capture then
    uint8_t volatile pause_;    //!< Remaining pause of the receive interrupt, blocks
    bool resumed_;              //!< First interrupt after a pause: its capture may be old
    bool paused_;               //!< Interrupt was off since the latest block measured
    bool receiving_;            //!< Blocks received since the last loss of lock
    uint8_t volatile validHold_;    //!< Remaining time with VBIT masked, blocks
    static constexpr uint8_t muteHold = 20;     //!< Blocks (single rate) muted with VBIT masked, then
    static constexpr uint8_t muteRecheck = 6;   //!< blocks without another report until unmuting
    static constexpr uint8_t audioBlocks = 2;   //!< Successive good blocks of audio to unmute
    uint8_t autoMute_;          //!< Reasons to mute automatically, by AutoMute
    bool autoOn_;               //!< Muted for one of them, as entered in the registers
    bool nonAudio_;             //!< The signal is a data stream
    bool volatile invalid_;     //!< Samples marked as invalid (only with NOTVALID)
    uint8_t audioCount_;        //!< Successive good blocks of audio, up to audioBlocks
    uint8_t volatile recheck_;  //!< Remaining blocks of muteRecheck
    uint8_t volatile errors_[rxErrors];     //!< Counts by RxError
    uint32_t changes_;          //!< Received blocks with C or U changes in the bytes under change detection
    Integration const &in_;     //!< Channel integration data
    SrcBus &bus_;               //!< SPI bus to the SRC4392 chips
    lpc865::Ftm &ftm_;          //!< Timer responsible for phase management
    lpc865::Pint &pint_;        //!< Pin interrupt driver
    ServiceRequest &sr_;        //!< Service request status towards the host
    PhaseMeter &phase_;         //!< Phase and frequency measurement
    src4392::Src4392 src_;      //!< Host side image of the SRC4392
};

//!@}
