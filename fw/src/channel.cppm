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

/** Object representing an AES42 channel.
 *
 * The channel object represents an SRC4392 with its associated circuitry.
 * It processes the interrupt coming from the interrupt pin of the SRC4392,
 * which is received as a pin interrupt, but also triggers a capture event
 * on FTM0. The capture event doesn't cause an interrupt, even though it
 * could, because pin interrupts are more direct and efficient.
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
    void txPrepare(SrcBus::TxBlock &) override;
    void regPrepare(SrcBus::RegBlock &) override;

    /** Write the cached register data to the SRC chip */
    void updateSrcCtrl() {
        bus_.requestRegWrite(in_.in.addr);
    }

    uint32_t changes() const { return changes_; }

    Channel(Integration const &in, SrcBus &bus, lpc865::Ftm &ftm, lpc865::Pint &pint);

private:
    uint8_t addr_;              //!< Current register address byte (MSB = INC bit) in I2C access
    bool expectReg_;            //!< True when expecting register address byte from I2C
    std::byte page_;            //!< Page in access from the I2C side
    bool volatile suspended_;   //!< Host accesses the channel: no copying to/from the SPI side
    bool volatile pg0wb_;       //!< Page 0 (Control registers) needs writing back to chip
    bool volatile txDirty_;     //!< Page 2 (DIT CS&U data) changed by the host
    int16_t delta_;             //!< Timestamp difference relative to BLS pulse
    uint32_t changes_;          //!< Received blocks whose C or U data differed from the previous one
    Integration const &in_;     //!< Channel integration data
    SrcBus &bus_;               //!< SPI bus to the SRC4392 chips
    lpc865::Ftm &ftm_;          //!< Timer responsible for phase management
    lpc865::Pint &pint_;        //!< Pin interrupt driver
    src4392::Src4392 src_;      //!< Host side image of the SRC4392
};

//!@}
