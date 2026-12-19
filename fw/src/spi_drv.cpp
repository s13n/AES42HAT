/** @file
 * support for the LPC8 SPI block.
 * @addtogroup LPC865_spi
 * @ingroup LPC865
 * @{
 */
module;
#include <bit>
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
module spi_drv;
import lpc8.SPI;

using namespace lpc8::SPI;

bool lpc865::Spi::target(Parameters const &par, Handler *hdl) {
    if (par.sel & 0xF0)
        return false;
    // The header (instruction and dummy clocks) is sent as one frame of up
    // to 16 bits, e.g. the SRC4392's command byte and don't-care byte.
    unsigned hdrBits = (par.noins ? 0u : 8u) + par.cmd.dummy;
    if (hdrBits > 16)
        return false;
    hdl_ = hdl;
    auto &hw = *in_.registers;
    auto txctl = hw.TXCTL.get();
    txctl.TXSSEL0_N = !(par.sel & 0x01);
    txctl.TXSSEL1_N = !(par.sel & 0x02);
    txctl.TXSSEL2_N = !(par.sel & 0x04);
    txctl.TXSSEL3_N = !(par.sel & 0x08);
    txctl.EOT = 0;
    txctl.EOF = 0;
    txctl.RXIGNORE = !par.cmd.read;
    txctl.LEN = 7;  // 8 bit data length
    hw.TXCTL.set(txctl);
    dataCtl_ = txctl;
    hdrBits_ = hdrBits;
    if (hdrBits) {
        hdrCtl_ = std::bit_cast<TXDATCTL>(txctl);
        hdrCtl_.TXDAT = (par.noins ? 0u : uint32_t(par.cmd.ins)) << par.cmd.dummy;
        hdrCtl_.RXIGNORE = 1;           // nothing to receive during the header
        hdrCtl_.LEN = hdrBits - 1;
    }
    if (dma_) {
        Dma::Per tx{ .chan = in_.tx_req, .width=0, .dest=1 };
        if (!dma_->setup(tx, reinterpret_cast<uintptr_t>(&hw.TXDAT), this))
            return false;
        if (par.cmd.read) {
            Dma::Per rx{ .chan = in_.rx_req, .width=0, .dest=0 };
            if (!dma_->setup(rx, reinterpret_cast<uintptr_t>(&hw.RXDAT), this))
                return false;
        }
    }
    return true;
}

ptrdiff_t lpc865::Spi::transfer(void *buf, size_t size, uint32_t speed) {
    auto &hw = *in_.registers;
    auto stat = hw.STAT.get();
    if (!stat.MSTIDLE || size == 0)
        return -1;
    while (hw.STAT.get().RXRDY)
        (void)hw.RXDAT.val();   // drain stale receive data
    hw.STAT = stat;         // clear any interrupt there may be
    bool read = !dataCtl_.RXIGNORE;
    if (hdrBits_) {
        hw.TXDATCTL = hdrCtl_;
        // TXCTL also governs a frame still waiting in TXDAT, so the data
        // phase settings may only be written once the header has left it.
        while (!hw.STAT.get().TXRDY) {}
    }
    hw.TXCTL = dataCtl_;
    if (dma_) {
        if (read) {
            Dma::Mem rx{ .chan = in_.rx_req, .inc=1, .setintA=1 };
            if (!dma_->start(rx, buf, size))
                return -1;
        }
        Dma::Mem tx{ .chan = in_.tx_req, .inc=1, .setintA=!read };
        if (!dma_->start(tx, buf, size))
            return -1;
        hw.INTENSET = INTENSET{ .SSDEN=1 };
        return 0;
    } else {
        auto dst = read ? static_cast<uint8_t *>(buf) : nullptr;
        auto dend = dst ? dst + size : nullptr;
        auto src = static_cast<uint8_t const *>(buf);
        auto end = src + size;
        while (src < end || dst < dend) {
            do stat = hw.STAT.get();
            while (!stat.RXRDY && !(src < end && stat.TXRDY));
            if (dst < dend && stat.RXRDY)
                *dst++ = uint8_t(hw.RXDAT.val());
            if (src < end && stat.TXRDY) {
                if (src + 1 == end) {
                    // EOT must accompany the last frame; setting it in TXCTL
                    // afterwards comes too late when SCK is fast.
                    auto last = std::bit_cast<TXDATCTL>(dataCtl_);
                    last.TXDAT = *src++;
                    last.EOT = 1;
                    hw.TXDATCTL = last;
                } else {
                    hw.TXDAT.set(*src++);
                }
            }
        }
        while (!hw.STAT.get().MSTIDLE) {}   // frame complete, select deasserted
        if (hdl_)
            hdl_->post();
        return size;
    }
}

auto lpc865::Spi::status() const -> Status {
    return idle;
}

lpc865::Spi::Spi(Intgr const &in, Exception ex, Dma *dma)
    : in_{in}
    , dma_{dma}
{
    auto &hw = *in_.registers;
    hw.DIV.set(1);   // divide by 2: 30 MHz SCK from the 60 MHz FRO (SRC4392 max. 40 MHz)
    hw.DLY = DLY{ .PRE_DELAY = 1, .POST_DELAY = 1 };
    hw.CFG = CFG{ .ENABLE = 1, .MASTER = 1 };
    insert(ex);
}

// This gets called when the DMA controller generated an interrupt for the SPI-assigned channels.
void lpc865::Spi::act() {
    auto &hw = *in_.registers;
    hw.STAT = STAT{ .ENDTRANSFER=1 };
}

// This gets called when the SPI generates an interrupt request.
void lpc865::Spi::isr() {
    auto &hw = *in_.registers;
    auto stat = hw.STAT.get();
    hw.STAT = stat;     // clear pending interrupts
    if (stat.SSD && hdl_)
        hdl_->post();
}

/** @}*/
