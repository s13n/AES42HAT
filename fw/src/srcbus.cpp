/** @file
 * SPI bus to the four SRC4392, with DMA-driven transfer sequences.
 * @addtogroup AES42HAT_srcbus
 * @ingroup AES42HAT
 * @{
 */
module;
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
module srcbus;
import lpc8.SPI;
import lpc8.SmartDMA;

using namespace lpc8::SPI;
using lpc8::SmartDMA::CHANNEL_XFERCFG;

namespace {

/** Save PRIMASK and disable interrupts; works in thread and interrupt context. */
inline uint32_t irqSave() {
    uint32_t primask;
    asm volatile ("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
    return primask;
}

inline void irqRestore(uint32_t primask) {
    asm volatile ("msr primask, %0" : : "r"(primask) : "memory");
}

inline uint32_t addr(void const volatile *p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}

/** One 8-bit SPI frame for chip `chip`, as a TXDATCTL word. */
uint32_t frame(unsigned chip, uint8_t data, bool rxignore, bool eot = false) {
    TXDATCTL w{
        .TXDAT = data,
        .TXSSEL0_N = chip != 0, .TXSSEL1_N = chip != 1,
        .TXSSEL2_N = chip != 2, .TXSSEL3_N = chip != 3,
        .EOT = eot, .EOF = 0, .RXIGNORE = rxignore, .LEN = 7
    };
    return std::bit_cast<uint32_t>(w);
}

/** XFERCFG value for a descriptor; width 0: 8 bit, 2: 32 bit. */
uint32_t xfer(unsigned count, unsigned width, bool srcinc, bool dstinc, bool last, bool irq = false) {
    CHANNEL_XFERCFG x{
        .CFGVALID = 1, .RELOAD = !last, .SWTRIG = 0, .CLRTRIG = last,
        .SETINTA = irq, .SETINTB = 0, .WIDTH = width,
        .SRCINC = srcinc, .DSTINC = dstinc, .XFERCOUNT = count - 1
    };
    return std::bit_cast<uint32_t>(x);
}

constexpr unsigned w8 = 0, w32 = 2;

constexpr uint8_t txbtd = 0x08;     // register 0x08: UA-to-TA buffer transfer disable

// SPI clock dividers (minus 1) from the 60 MHz FRO. The SRC4392 is specified up
// to 40 MHz, but its transmit C and U buffers (page 2) take only one byte per
// 1/64 frame, 16 MHz at 32 kHz (see the firmware Readme).
constexpr uint32_t divFast = 1;         // 30 MHz: control registers, receive buffers
constexpr uint32_t divTxSingle = 5;     // 10 MHz: transmit buffers, single rate
constexpr uint32_t divTxHigh = 3;       // 15 MHz: transmit buffers, double and quad rate

// Hold time of the chip select after the last byte (DLY.POST_DELAY), in SPI
// clocks. Writes to the transmit buffers need up to 1/64 frame, 0.5 us at
// 32 kHz, else the last byte is lost.
constexpr unsigned holdDefault = 1;
constexpr unsigned holdTx = 15;         // 1.5 us or 1 us

constexpr uint32_t sselMask = 0xF0000;  // TXDATCTL: TXSSEL0_N..TXSSEL3_N

} // namespace

SrcBus::SrcBus(lpc8::SPI::Intgr const &in, lpc865::Dma &dma)
    : in_{in}
    , dma_{dma}
{
    auto &hw = *in_.registers;
    hw.DIV.set(divFast);
    hw.DLY = DLY{ .PRE_DELAY = 1, .POST_DELAY = holdDefault };
    hw.TXCTL = TXCTL{ .TXSSEL0_N = 1, .TXSSEL1_N = 1, .TXSSEL2_N = 1, .TXSSEL3_N = 1, .LEN = 7 };
    hw.CFG = CFG{ .ENABLE = 1, .MASTER = 1 };

    uint32_t const txdatctl = addr(&hw.TXDATCTL);
    uint32_t const txdat = addr(&hw.TXDAT);
    uint32_t const rxdat = addr(&hw.RXDAT);

    for (unsigned c = 0; c < chips; ++c) {
        // Receive block: status 0x12..0x15, ratio 0x32..0x33, page 1, read 0x00..0x6F, page 0.
        // The last frame (page 0 data byte) is received, to signal completion.
        // Every transaction: command byte, don't care byte, data bytes.
        auto &rw = rxWords_[c];
        rw[0] = frame(c, 0x92, true);           // read from 0x12
        rw[1] = frame(c, 0x00, true);           // don't care
        rw[2] = frame(c, 0x00, false);
        rw[3] = frame(c, 0x00, false);
        rw[4] = frame(c, 0x00, false);
        rw[5] = frame(c, 0x00, false, true);
        rw[6] = frame(c, 0xB2, true);           // read from 0x32 (both, in this order)
        rw[7] = frame(c, 0x00, true);           // don't care
        rw[8] = frame(c, 0x00, false);
        rw[9] = frame(c, 0x00, false, true);
        rw[10] = frame(c, 0x7F, true);          // write page register
        rw[11] = frame(c, 0x00, true);          // don't care
        rw[12] = frame(c, 0x01, true, true);    // page 1
        rw[13] = frame(c, 0x80, true);          // read from 0x00
        rw[14] = frame(c, 0x00, true);          // don't care
        rw[15] = frame(c, 0x00, false);         // data frames 0x00..0x6E (repeated)
        rw[16] = frame(c, 0x00, false, true);   // data frame 0x6F
        rw[17] = frame(c, 0x7F, true);          // write page register
        rw[18] = frame(c, 0x00, true);          // don't care
        rw[19] = frame(c, 0x00, false, true);   // page 0, received

        // Register write: write 0x01..0x33.
        auto &gw = regWords_[c];
        gw[0] = frame(c, 0x01, true);           // write to 0x01
        gw[1] = frame(c, 0x00, true);           // don't care
        gw[2] = frame(c, 0x00, false, true);    // regBuf_[0x32], set in startReg(), received
    }

    // Receive side of the receive sequence: status, ratio and cs are contiguous.
    rxRxDesc_[0] = { xfer(54, w8, false, true, false), rxdat, addr(&rxBuf_.cs[47]), addr(&rxRxDesc_[1]) };
    rxRxDesc_[1] = { xfer(16, w8, false, false, false), rxdat, addr(&dummy_), addr(&rxRxDesc_[2]) };
    rxRxDesc_[2] = { xfer(48, w8, false, true, false), rxdat, addr(&rxBuf_.u[47]), addr(&rxRxDesc_[3]) };
    rxRxDesc_[3] = { xfer(1, w8, false, false, true, true), rxdat, addr(&dummy_), 0 };
    // Transmit side of the receive sequence; source addresses set per chip in startRx().
    rxTxDesc_[0] = { xfer(15, w32, true, false, false), 0, txdatctl, addr(&rxTxDesc_[1]) };
    rxTxDesc_[1] = { xfer(111, w32, false, false, false), 0, txdatctl, addr(&rxTxDesc_[2]) };
    rxTxDesc_[2] = { xfer(4, w32, true, false, true), 0, txdatctl, 0 };

    // Transmit block: TXBTD on, page 2, write 0x00..0x2F, write 0x40..0x6F,
    // page 0, TXBTD as before. TXBTD keeps the chip from transferring half
    // written buffers. Chip selects, ctrl2 and last bytes are set in startTx().
    // The data bytes in between are taken from txBuf_ as plain bytes; they
    // inherit the control bits from the preceding TXDATCTL write.
    auto &tw = txWords_;
    tw[0] = frame(0, 0x08, true);           // write to 0x08
    tw[1] = frame(0, 0x00, true);           // don't care
    tw[2] = frame(0, 0x00, true, true);     // ctrl2 | TXBTD
    tw[3] = frame(0, 0x7F, true);           // write page register
    tw[4] = frame(0, 0x00, true);           // don't care
    tw[5] = frame(0, 0x02, true, true);     // page 2
    tw[6] = frame(0, 0x00, true);           // write to 0x00
    tw[7] = frame(0, 0x00, true);           // don't care
    tw[8] = frame(0, 0x00, true, true);     // cs[47]
    tw[9] = frame(0, 0x40, true);           // write to 0x40
    tw[10] = frame(0, 0x00, true);          // don't care
    tw[11] = frame(0, 0x00, true, true);    // u[47]
    tw[12] = frame(0, 0x7F, true);          // write page register
    tw[13] = frame(0, 0x00, true);          // don't care
    tw[14] = frame(0, 0x00, true, true);    // page 0
    tw[15] = frame(0, 0x08, true);          // write to 0x08
    tw[16] = frame(0, 0x00, true);          // don't care
    tw[17] = frame(0, 0x00, false, true);   // ctrl2, received
    auto &d = txTxDesc_;
    d[0] = { xfer(8, w32, true, false, false), addr(&tw[7]), txdatctl, addr(&d[1]) };
    d[1] = { xfer(47, w8, true, false, false), addr(&txBuf_.cs[46]), txdat, addr(&d[2]) };
    d[2] = { xfer(3, w32, true, false, false), addr(&tw[10]), txdatctl, addr(&d[3]) };
    d[3] = { xfer(47, w8, true, false, false), addr(&txBuf_.u[46]), txdat, addr(&d[4]) };
    d[4] = { xfer(7, w32, true, false, true), addr(&tw[17]), txdatctl, 0 };
    txRxDesc_[0] = { xfer(1, w8, false, false, true, true), rxdat, addr(&dummy_), 0 };

    regTxDesc_[0] = { xfer(2, w32, true, false, false), 0, txdatctl, addr(&regTxDesc_[1]) };
    regTxDesc_[1] = { xfer(regCount - 1, w8, true, false, false), addr(&regBuf_[regCount - 2]), txdat, addr(&regTxDesc_[2]) };
    regTxDesc_[2] = { xfer(1, w32, false, false, true), 0, txdatctl, 0 };
    regRxDesc_[0] = { xfer(1, w8, false, false, true, true), rxdat, addr(&dummy_), 0 };

    dma_.attach(in_.rx_req, this);
}

void SrcBus::request(uint8_t &pending, uint8_t bit, uint32_t &overrun) {
    auto primask = irqSave();
    if (pending & bit)
        ++overrun;
    else
        pending |= bit;
    startNext();
    irqRestore(primask);
}

void SrcBus::requestRx(unsigned chip) {
    request(rxPending_, uint8_t(1u << chip), stats_.rxOverrun[chip]);
}

void SrcBus::requestTx() {
    request(txPending_, (1u << chips) - 1, stats_.txOverrun);
}

void SrcBus::requestRegWrite(unsigned chip) {
    uint32_t ignored = 0;
    request(regPending_, uint8_t(1u << chip), ignored);
}

void SrcBus::startNext() {
    if (busy_ != none)
        return;
    while (txPending_) {
        unsigned c = std::countr_zero(txPending_);
        txPending_ &= ~(1u << c);
        if (startTx(c))
            return;
    }
    if (rxPending_) {
        for (unsigned i = 0; i < chips; ++i) {
            unsigned c = (rxNext_ + i) % chips;
            if (rxPending_ & (1u << c)) {
                rxPending_ &= ~(1u << c);
                rxNext_ = (c + 1) % chips;
                startRx(c);
                return;
            }
        }
    }
    if (regPending_) {
        unsigned c = std::countr_zero(regPending_);
        regPending_ &= ~(1u << c);
        startReg(c);
    }
}

void SrcBus::setTiming(uint32_t div, unsigned hold) {
    while (!in_.registers->STAT.get().MSTIDLE)
        ;                           // end of the previous sequence's last frame
    in_.registers->DIV.set(div);
    in_.registers->DLY = DLY{ .PRE_DELAY = 1, .POST_DELAY = hold };
}

void SrcBus::startRx(unsigned chip) {
    busy_ = rx;
    busyChip_ = chip;
    setTiming(divFast, holdDefault);
    auto &rw = rxWords_[chip];
    rxTxDesc_[0].src = addr(&rw[14]);
    rxTxDesc_[1].src = addr(&rw[15]);
    rxTxDesc_[2].src = addr(&rw[19]);
    dma_.startChain(in_.rx_req, rxRxDesc_[0], true);
    dma_.startChain(in_.tx_req, rxTxDesc_[0], false);
}

bool SrcBus::startTx(unsigned chip) {
    auto cl = clients_[chip];
    if (!cl || !cl->txPrepare(txBuf_))
        return false;
    busy_ = tx;
    busyChip_ = chip;
    uint32_t const ssel = sselMask & ~(0x10000u << chip);
    auto &tw = txWords_;
    for (auto &w : tw)
        w = (w & ~sselMask) | ssel;
    tw[2] = (tw[2] & ~0xFFFFu) | txBuf_.ctrl2 | txbtd;
    tw[8] = (tw[8] & ~0xFFFFu) | txBuf_.cs[47];
    tw[11] = (tw[11] & ~0xFFFFu) | txBuf_.u[47];
    tw[17] = (tw[17] & ~0xFFFFu) | txBuf_.ctrl2;
    setTiming(txBuf_.singleRate ? divTxSingle : divTxHigh, holdTx);
    dma_.startChain(in_.rx_req, txRxDesc_[0], true);
    dma_.startChain(in_.tx_req, txTxDesc_[0], false);
    return true;
}

void SrcBus::startReg(unsigned chip) {
    busy_ = reg;
    busyChip_ = chip;
    setTiming(divFast, holdDefault);
    if (auto cl = clients_[chip])
        cl->regPrepare(regBuf_);
    auto &gw = regWords_[chip];
    gw[2] = (gw[2] & ~0xFFFFu) | regBuf_[regCount - 1];
    regTxDesc_[0].src = addr(&gw[1]);
    regTxDesc_[2].src = addr(&gw[2]);
    dma_.startChain(in_.rx_req, regRxDesc_[0], true);
    dma_.startChain(in_.tx_req, regTxDesc_[0], false);
}

void SrcBus::dmaDone(unsigned) {
    auto op = busy_;
    unsigned chip = busyChip_;
    busy_ = none;
    switch (op) {
    case rx:
        ++stats_.rx[chip];
        if (auto cl = clients_[chip])
            cl->rxDone(rxBuf_);     // before the buffer gets reused
        break;
    case tx:
        ++stats_.tx;
        break;
    case reg:
        ++stats_.reg[chip];
        if (auto cl = clients_[chip])
            cl->regDone();
        break;
    case none:
        break;
    }
    startNext();
}

/** @}*/
