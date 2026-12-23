/** @file
 * SPI bus to the four SRC4392, with DMA-driven transfer sequences.
 *
 * @addtogroup AES42HAT_srcbus
 * @ingroup AES42HAT
 * @{
 */

module;
#include <array>
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
export module srcbus;
import dma_drv;
import lpc8.SPI;

/** SPI bus to the SRC4392 chips.
 *
 * SPI0 is shared by the four SRC4392. Transfers are organized as sequences,
 * each of which runs entirely under DMA control (see the firmware Readme,
 * "SPI transfer scheduling" and "DMA-driven SPI sequences"):
 * - Receive block of one chip: receiver status 0x13..0x15, SRC ratio
 *   0x32..0x33, then page 1
 *   channel status and user data, back to page 0.
 * - Transmit block of one chip: page 2 channel status and user data, with
 *   the UA-to-TA buffer transfer disabled (TXBTD) meanwhile. For every block,
 *   whether the data has changed or not.
 * - Register write of one chip: page 0 registers 0x01..0x33.
 *
 * Page 2 is written at a lower SPI clock than used otherwise: the chip mixes up
 * bytes there when written fast.
 *
 * Every sequence leaves the chip on page 0. Requests may come from interrupt
 * handlers and from thread context; the next pending sequence is started when
 * the bus becomes free. Priority: transmit block, receive blocks (round robin),
 * register writes. A request for an operation that is already pending counts
 * as an overrun and isn't queued twice.
 *
 * The data is exchanged with a client per chip, in DMA interrupt context:
 * the client provides transmit and register data when a sequence starts, and
 * takes the received data when a receive sequence completes.
 */
export class SrcBus : public lpc865::Dma::Client {
public:
    static constexpr unsigned chips = 4;
    static constexpr unsigned regCount = 0x33;  //!< Page 0 registers 0x01..0x33

    /** Data of one received block, SPI side. */
    struct RxBlock {
        uint8_t status[3];      //!< Receiver status registers 0x13..0x15
        uint8_t ratio[2];       //!< SRC input-to-output ratio, registers 0x32..0x33
        uint8_t cs[48];         //!< Page 1 0x00..0x2F: channel status, both channels
        uint8_t u[48];          //!< Page 1 0x40..0x6F: user data, both channels
    };

    /** Data of one transmit block, SPI side. */
    struct TxBlock {
        uint8_t cs[48];         //!< Page 2 0x00..0x2F
        uint8_t u[48];          //!< Page 2 0x40..0x6F
        uint8_t ctrl2;          //!< Register 0x08, to be restored after the write
        bool singleRate;        //!< Transmitter at single rate: lower SPI clock
    };

    using RegBlock = std::array<uint8_t, regCount>;

    /** Data exchange with the owner of a chip; called in DMA interrupt context. */
    class Client {
    protected:
        ~Client() =default;
    public:
        virtual void rxDone(RxBlock const &) =0;    //!< Receive sequence completed
        /** Provide transmit data; false: skip this block (the chip repeats the last one). */
        virtual bool txPrepare(TxBlock &) =0;
        virtual void regPrepare(RegBlock &) =0;      //!< Provide register data to write
        virtual void regDone() {}                    //!< Register write sequence completed
    };

    /** Counters, for diagnostics. */
    struct Stats {
        uint32_t rx[chips];         //!< Completed receive sequences
        uint32_t rxOverrun[chips];  //!< Receive requests while one was pending
        uint32_t tx;                //!< Completed transmit sequences
        uint32_t txOverrun;         //!< Transmit requests while one was pending
        uint32_t reg[chips];        //!< Completed register writes
    };

    void attach(unsigned chip, Client *client) { clients_[chip] = client; }

    void requestRx(unsigned chip);
    void requestTx();
    void requestRegWrite(unsigned chip);

    Stats const &stats() const { return stats_; }

    void dmaDone(unsigned chan) override;

    SrcBus(lpc8::SPI::Intgr const &in, lpc865::Dma &dma);

private:
    enum Op : uint8_t { none, rx, tx, reg };

    void request(uint8_t &pending, uint8_t bit, uint32_t &overrun);
    void startNext();       //!< Call with interrupts disabled or in interrupt context
    void setTiming(uint32_t div, unsigned hold);    //!< SPI clock and chip select hold time of the next sequence
    void startRx(unsigned chip);
    bool startTx(unsigned chip);    //!< Returns false if there is nothing to write
    void startReg(unsigned chip);

    using Desc = lpc865::Dma::Descriptor;

    lpc8::SPI::Intgr const &in_;
    lpc865::Dma &dma_;
    Client *clients_[chips] = {};
    Stats stats_ = {};

    Op busy_ = none;            //!< Sequence in progress
    uint8_t busyChip_ = 0;
    uint8_t rxPending_ = 0;     //!< Bit per chip
    uint8_t txPending_ = 0;     //!< Bit per chip
    uint8_t regPending_ = 0;    //!< Bit per chip
    uint8_t rxNext_ = 0;        //!< Round robin start for receive

    // SPI side buffers
    RxBlock rxBuf_;
    uint8_t dummy_;             //!< Sink for received bytes that aren't needed
    TxBlock txBuf_;
    RegBlock regBuf_;

    // TXDATCTL words: headers, constant data frames, last data frames
    uint32_t rxWords_[chips][19];
    uint32_t txWords_[18];      // for chip 0, chip selects set in startTx()
    uint32_t regWords_[chips][3];

    // Descriptor chains (must be 16 byte aligned)
    alignas(16) Desc rxTxDesc_[3];      //!< Receive sequence, transmit side (patched per chip)
    alignas(16) Desc rxRxDesc_[4];      //!< Receive sequence, receive side
    alignas(16) Desc txTxDesc_[5];      //!< Transmit sequence, transmit side
    alignas(16) Desc txRxDesc_[1];
    alignas(16) Desc regTxDesc_[3];     //!< Register write (patched per chip)
    alignas(16) Desc regRxDesc_[1];
};

//!@}
