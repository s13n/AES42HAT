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

} // namespace

SrcBus::SrcBus(lpc8::SPI::Intgr const &in, lpc865::Dma &dma)
    : in_{in}
    , dma_{dma}
{
    auto &hw = *in_.registers;
    hw.DIV.set(1);      // divide by 2: 30 MHz SCK from the 60 MHz FRO (SRC4392 max. 40 MHz)
    hw.DLY = DLY{ .PRE_DELAY = 1, .POST_DELAY = 1 };
    hw.TXCTL = TXCTL{ .TXSSEL0_N = 1, .TXSSEL1_N = 1, .TXSSEL2_N = 1, .TXSSEL3_N = 1, .LEN = 7 };
    hw.CFG = CFG{ .ENABLE = 1, .MASTER = 1 };

    uint32_t const txdatctl = addr(&hw.TXDATCTL);
    uint32_t const txdat = addr(&hw.TXDAT);
    uint32_t const rxdat = addr(&hw.RXDAT);

    for (unsigned c = 0; c < chips; ++c) {
        // Receive block: status 0x13..0x15, page 1, read 0x00..0x6F, page 0.
        // The last frame (page 0 data byte) is received, to signal completion.
        // Every transaction: command byte, don't care byte, data bytes.
        auto &rw = rxWords_[c];
        rw[0] = frame(c, 0x93, true);           // read from 0x13
        rw[1] = frame(c, 0x00, true);           // don't care
        rw[2] = frame(c, 0x00, false);
        rw[3] = frame(c, 0x00, false);
        rw[4] = frame(c, 0x00, false, true);
        rw[5] = frame(c, 0x7F, true);           // write page register
        rw[6] = frame(c, 0x00, true);           // don't care
        rw[7] = frame(c, 0x01, true, true);     // page 1
        rw[8] = frame(c, 0x80, true);           // read from 0x00
        rw[9] = frame(c, 0x00, true);           // don't care
        rw[10] = frame(c, 0x00, false);         // data frames 0x00..0x6E (repeated)
        rw[11] = frame(c, 0x00, false, true);   // data frame 0x6F
        rw[12] = frame(c, 0x7F, true);          // write page register
        rw[13] = frame(c, 0x00, true);          // don't care
        rw[14] = frame(c, 0x00, false, true);   // page 0, received

        // Transmit block: page 2, write 0x00..0x2F, write 0x40..0x6F, page 0.
        // The data bytes in between are taken from txBuf_ as plain bytes; they
        // inherit the control bits from the preceding TXDATCTL write.
        auto &tw = txWords_[c];
        bool lastChip = c == chips - 1;
        tw[0] = frame(c, 0x7F, true);           // write page register
        tw[1] = frame(c, 0x00, true);           // don't care
        tw[2] = frame(c, 0x02, true, true);     // page 2
        tw[3] = frame(c, 0x00, true);           // write to 0x00
        tw[4] = frame(c, 0x00, true);           // don't care
        tw[5] = frame(c, 0x00, true, true);     // cs[47], set in startTx()
        tw[6] = frame(c, 0x40, true);           // write to 0x40
        tw[7] = frame(c, 0x00, true);           // don't care
        tw[8] = frame(c, 0x00, true, true);     // u[47], set in startTx()
        tw[9] = frame(c, 0x7F, true);           // write page register
        tw[10] = frame(c, 0x00, true);          // don't care
        tw[11] = frame(c, 0x00, !lastChip, true);   // page 0; received after the last chip
        Desc *d = &txTxDesc_[5 * c];
        d[0] = { xfer(5, w32, true, false, false), addr(&tw[4]), txdatctl, addr(&d[1]) };
        d[1] = { xfer(47, w8, true, false, false), addr(&txBuf_[c].cs[46]), txdat, addr(&d[2]) };
        d[2] = { xfer(3, w32, true, false, false), addr(&tw[7]), txdatctl, addr(&d[3]) };
        d[3] = { xfer(47, w8, true, false, false), addr(&txBuf_[c].u[46]), txdat, addr(&d[4]) };
        d[4] = { xfer(4, w32, true, false, lastChip), addr(&tw[11]), txdatctl,
                 lastChip ? 0u : addr(&d[5]) };

        // Register write: write 0x01..0x33.
        auto &gw = regWords_[c];
        gw[0] = frame(c, 0x01, true);           // write to 0x01
        gw[1] = frame(c, 0x00, true);           // don't care
        gw[2] = frame(c, 0x00, false, true);    // regBuf_[0x32], set in startReg(), received
    }

    // Receive side of the receive sequence: status and cs are contiguous.
    rxRxDesc_[0] = { xfer(51, w8, false, true, false), rxdat, addr(&rxBuf_.cs[47]), addr(&rxRxDesc_[1]) };
    rxRxDesc_[1] = { xfer(16, w8, false, false, false), rxdat, addr(&dummy_), addr(&rxRxDesc_[2]) };
    rxRxDesc_[2] = { xfer(48, w8, false, true, false), rxdat, addr(&rxBuf_.u[47]), addr(&rxRxDesc_[3]) };
    rxRxDesc_[3] = { xfer(1, w8, false, false, true, true), rxdat, addr(&dummy_), 0 };
    // Transmit side of the receive sequence; source addresses set per chip in startRx().
    rxTxDesc_[0] = { xfer(10, w32, true, false, false), 0, txdatctl, addr(&rxTxDesc_[1]) };
    rxTxDesc_[1] = { xfer(111, w32, false, false, false), 0, txdatctl, addr(&rxTxDesc_[2]) };
    rxTxDesc_[2] = { xfer(4, w32, true, false, true), 0, txdatctl, 0 };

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
    request(txPending_, 1, stats_.txOverrun);
}

void SrcBus::requestRegWrite(unsigned chip) {
    uint32_t ignored = 0;
    request(regPending_, uint8_t(1u << chip), ignored);
}

void SrcBus::startNext() {
    if (busy_ != none)
        return;
    if (txPending_) {
        txPending_ = 0;
        startTx();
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

void SrcBus::startRx(unsigned chip) {
    busy_ = rx;
    busyChip_ = chip;
    auto &rw = rxWords_[chip];
    rxTxDesc_[0].src = addr(&rw[9]);
    rxTxDesc_[1].src = addr(&rw[10]);
    rxTxDesc_[2].src = addr(&rw[14]);
    dma_.startChain(in_.rx_req, rxRxDesc_[0], true);
    dma_.startChain(in_.tx_req, rxTxDesc_[0], false);
}

void SrcBus::startTx() {
    busy_ = tx;
    for (unsigned c = 0; c < chips; ++c) {
        auto &buf = txBuf_[c];
        if (auto cl = clients_[c])
            cl->txPrepare(buf);
        auto &tw = txWords_[c];
        tw[5] = (tw[5] & ~0xFFFFu) | buf.cs[47];
        tw[8] = (tw[8] & ~0xFFFFu) | buf.u[47];
    }
    dma_.startChain(in_.rx_req, txRxDesc_[0], true);
    dma_.startChain(in_.tx_req, txTxDesc_[0], false);
}

void SrcBus::startReg(unsigned chip) {
    busy_ = reg;
    busyChip_ = chip;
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
