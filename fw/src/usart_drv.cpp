/** @file
 * driver for the LPC8 USART block.
 * @addtogroup LPC865_usart
 * @ingroup LPC865
 * @{
 */
module;
#include <cstdint>
#include <span>
#include "hwreg.hpp"
module usart_drv;
import lpc8.USART;
import nvic_drv;

using namespace lpc8::USART;

size_t lpc865::Usart::send(void const *buf, size_t size) {
    auto &hw = *in_.registers;
    auto *p = static_cast<uint8_t const *>(buf);
    size_t res = 0;
    arm::IrqLock lock;
    while (p && res < size && uint8_t(txTail_ - txHead_) < txSize) {
        txBuf_[txTail_ % txSize] = p[res++];
        txTail_ = txTail_ + 1;
    }
    if (res)
        hw.INTENSET = INTENSET{ .TXRDYEN = 1 };
    return res;
}

void lpc865::Usart::setReceiver(Receiver *rcv) {
    auto &hw = *in_.registers;
    rcv_ = rcv;
    hw.INTENSET = INTENSET{ .RXRDYEN = 1 };
}

void lpc865::Usart::setSyncSlave(bool risingEdge, bool invertRx) {
    auto &hw = *in_.registers;
    CFG cfg{ .DATALEN = BIT_8, .SYNCEN = 1, .CLKPOL = risingEdge, .SYNCMST = 0, .RXPOL = invertRx };
    hw.CFG = cfg;
    cfg.ENABLE = 1;
    hw.CFG = cfg;
}

void lpc865::Usart::isr() {
    auto &hw = *in_.registers;
    while (hw.STAT.get().RXRDY) {
        uint8_t c = uint8_t(hw.RXDAT.get().RXDAT);
        if (rcv_)
            rcv_->received(c);
    }
    while (hw.STAT.get().TXRDY && txHead_ != txTail_) {
        hw.TXDAT = txBuf_[txHead_ % txSize];
        txHead_ = txHead_ + 1;
    }
    if (txHead_ == txTail_)
        hw.INTENCLR = INTENCLR{ .TXRDYCLR = 1 };
}

lpc865::Usart::Usart(Intgr const &in, Exception ex)
    : in_{in}
{
    auto &hw = *in_.registers;
    CFG cfg = { .DATALEN = BIT_8 };
    hw.CFG = cfg;
    hw.CTL.set(0);
    hw.STAT.set(hw.STAT.get());
    hw.INTENCLR.set(hw.INTENSET.val());
    hw.BRG = BRG{ .BRGVAL = 3 };
    hw.OSR = OSR{ .OSRVAL = 15 };
    cfg.ENABLE = 1;
    hw.CFG = cfg;
    insert(ex);
}

/** @}*/
