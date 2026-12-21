/** @file
 * LPC865 dma driver.
 * @addtogroup LPC865_dma
 * @ingroup LPC865
 * @{
 */
module;
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
module dma_drv;
import lpc8.SmartDMA;

using namespace lpc8::SmartDMA;

bool lpc865::Dma::setup(Per per, uintptr_t addr, Client *client) {
    if (per.chan > in_.max_channel)
        return false;
    auto &desc = par_.descs[per.chan];
    desc.xfer = std::bit_cast<uint32_t>(per);
    if (per.dest)
        desc.dst = addr;
    else
        desc.src = addr;
    desc.link = 0;
    clients_[per.chan] = client;
    return true;
}

void lpc865::Dma::attach(unsigned chan, Client *client) {
    if (chan <= in_.max_channel)
        clients_[chan] = client;
}

bool lpc865::Dma::startChain(unsigned chan, Descriptor const &first, bool irq) {
    if (chan > in_.max_channel)
        return false;
    auto &hw = *in_.registers;
    auto &desc = par_.descs[chan];
    uint32_t mask = 1u << chan;
    hw.ENABLECLR0 = mask;
    desc.src = first.src;
    desc.dst = first.dst;
    desc.link = first.link;
    hw.CHANNEL[chan].CFG = { .PERIPHREQEN=1 };
    auto xfer = std::bit_cast<CHANNEL_XFERCFG>(first.xfer);
    xfer.SWTRIG = 1;
    hw.CHANNEL[chan].XFERCFG = xfer;
    if (irq)
        hw.INTENSET0 = mask;
    else
        hw.INTENCLR0 = mask;
    hw.INTA0 = mask;
    hw.INTB0 = mask;
    hw.SETVALID0 = mask;
    hw.ENABLESET0 = mask;
    return true;
}

bool lpc865::Dma::startTriggered(unsigned chan, Descriptor const &first, Trigger trig, bool irq) {
    if (chan > in_.max_channel)
        return false;
    auto &hw = *in_.registers;
    auto &desc = par_.descs[chan];
    uint32_t mask = 1u << chan;
    hw.ENABLECLR0 = mask;
    desc.src = first.src;
    desc.dst = first.dst;
    desc.link = first.link;
    hw.CHANNEL[chan].CFG = {
        .PERIPHREQEN=0, .HWTRIGEN=1, .TRIGPOL=trig.pol, .TRIGTYPE=trig.level,
        .TRIGBURST=trig.burst, .BURSTPOWER=trig.burstpower
    };
    hw.CHANNEL[chan].XFERCFG = std::bit_cast<CHANNEL_XFERCFG>(first.xfer);
    if (irq)
        hw.INTENSET0 = mask;
    else
        hw.INTENCLR0 = mask;
    hw.INTA0 = mask;
    hw.INTB0 = mask;
    hw.SETVALID0 = mask;
    hw.ENABLESET0 = mask;
    return true;
}

void lpc865::Dma::disable(unsigned chan) {
    if (chan > in_.max_channel)
        return;
    auto &hw = *in_.registers;
    uint32_t mask = 1u << chan;
    hw.ENABLECLR0 = mask;
    while (hw.BUSY0.val() & mask)
        ;
}

unsigned lpc865::Dma::remaining(unsigned chan) const {
    if (chan > in_.max_channel)
        return 0;
    return in_.registers->CHANNEL[chan].XFERCFG.get().XFERCOUNT + 1;
}

bool lpc865::Dma::start(Mem mem, void *buf, size_t size) {
    if (mem.chan > in_.max_channel || !buf || size == 0)
        return false;
    auto &hw = *in_.registers;
    auto &desc = par_.descs[mem.chan];
    auto &chan = hw.CHANNEL[mem.chan];
    auto per = std::bit_cast<Per>(desc.xfer);
    // The descriptor holds the address of the last element, not the end.
    uint32_t count = uint32_t(size << per.width);           // as in XFERCOUNT
    uint32_t step = mem.inc ? (1u << per.width) << (mem.inc - 1) : 0u;
    uintptr_t last = reinterpret_cast<uintptr_t>(buf) + (count - 1) * step;
    if (per.dest)
        desc.src = last;
    else
        desc.dst = last;
    uint32_t mask = 1u << mem.chan;
    hw.ENABLECLR0 = mask;
    chan.CFG = {
        .PERIPHREQEN=1, .HWTRIGEN=per.hwtrig, .TRIGPOL=per.trigpol,
        .TRIGTYPE=per.trigtype, .TRIGBURST=per.trigburst, .BURSTPOWER=mem.burstpower,
        .SRCBURSTWRAP=per.dest?mem.burstwrap:0u, .DSTBURSTWRAP=per.dest?0u:mem.burstwrap,
        .CHPRIORITY=mem.prio
    };
    chan.XFERCFG = {
        .CFGVALID=1, .RELOAD=0, .SWTRIG=1, .CLRTRIG=1, .SETINTA=mem.setintA, .SETINTB=mem.setintB,
        .WIDTH=per.width, .SRCINC=per.dest?mem.inc:0u, .DSTINC=per.dest?0u:mem.inc,
        .XFERCOUNT=uint32_t(size << per.width) - 1U
    };
    if (mem.setintA || mem.setintB)
        hw.INTENSET0 = mask;
    else
        hw.INTENCLR0 = mask;
    hw.INTA0 = mask;
    hw.INTB0 = mask;
    hw.SETVALID0 = mask;
    hw.ENABLESET0 = mask;
    return true;
}

void lpc865::Dma::stop(unsigned chan) {
    if (chan > in_.max_channel)
        return;
    auto &hw = *in_.registers;
    uint32_t mask = 1u << chan;
    hw.ENABLECLR0 = mask;
    while (hw.BUSY0.val() & mask)
        ;
    hw.ABORT0 = mask;
    hw.INTENCLR0 = mask;
}

lpc865::Dma::~Dma() {
    auto &hw = *in_.registers;
    hw.CTRL.set(0);     // disable
}

lpc865::Dma::Dma(Intgr const &in, Exception ex, Parameters const &par)
    : in_{in}
    , par_{par}
{
    auto &hw = *in_.registers;
    hw.CTRL.set(0);
    hw.ENABLECLR0.set(hw.ENABLESET0.val());
    hw.INTENCLR0.set(hw.INTENSET0.val());
    auto srambase = reinterpret_cast<uintptr_t>(par_.descs);
    assert(srambase % 512 == 0);
    hw.SRAMBASE.set(srambase);
    hw.CTRL = CTRL{ .ENABLE=1 };
    insert(ex);
}

void lpc865::Dma::isr() {
    auto &hw = *in_.registers;
    auto inta = hw.INTA0.get().IA;
    hw.INTA0 = inta;
    while (inta) {
        auto ch = std::countr_zero(inta);
        inta &= ~(1u << ch);
        if (auto c = clients_[ch])
            c->dmaDone(ch);
    }
    auto intb = hw.INTB0.get().IB;
    hw.INTB0 = intb;
    while (intb) {
        auto ch = std::countr_zero(intb);
        intb &= ~(1u << ch);
        if (auto c = clients_[ch])
            c->dmaDone(ch);
    }
}

/** @}*/
