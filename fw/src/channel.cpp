/** @file
 * object representing a channel with one SRC4392
 * @addtogroup Channel
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstddef>
#include <cstdint>
#include <span>
#include "externs.h"
module channel;


bool Channel::select(uint8_t tgt) {
    print("S");
    if ((tgt >> 1) != (0x70 + in_.in.addr))
        return false;
    expectReg_ = !(tgt & 0x01);
    suspended_ = true;      // the host accesses the image: suspend copying
    return true;
}

void Channel::deselect() {
    print("D\n");
    suspended_ = false;
    if (pg0wb_) {
        pg0wb_ = false;
        bus_.requestRegWrite(in_.in.addr);
    }
}

uint8_t Channel::getTxByte() {
    print("T");
    std::byte *ptr = src_.getPtr(addr_ & 0x7F, page_);
    if (bool inc = addr_ & 0x80)
        addr_ = (addr_ + 1) | 0x80;
    return ptr ? uint8_t(*ptr) : 0;
}

void Channel::putRxByte(uint8_t val) {
    print("R");
    if (expectReg_) {
        addr_ = val;
        expectReg_ = false;
        return;
    }
    uint8_t reg = addr_ & 0x7F;
    std::byte *ptr = src_.getPtr(reg, page_);
    if (bool inc = addr_ & 0x80)
        addr_ = (addr_ + 1) | 0x80;
    if (ptr) {
        *ptr = std::byte(val);
        if (reg == 0x7F)
            return;             // page selection only
        if (uint8_t(page_) == 0x00)
            pg0wb_ = true;
        if (uint8_t(page_) == 0x02)
            txDirty_ = true;
    }
}

void Channel::isr() {
    uint16_t ts1 = ftm_.getCount();
    uint16_t capt = ftm_.getCapture(in_.tch);
    uint16_t ref = ftm_.getCapture(in_.rch);
    uint16_t ts2 = ftm_.getCount();
    delta_ = capt - ref;
    pint_.disable(in_.irq);     // re-enabled when the receive sequence has completed
    bus_.requestRx(in_.in.addr);
}

void Channel::rxDone(SrcBus::RxBlock const &blk) {
    if (!suspended_) {
        auto cs = src_.updateCS(std::as_bytes(std::span(blk.cs)));
        auto u = src_.updateU(std::as_bytes(std::span(blk.u)));
        if (cs || u)
            ++changes_;
        auto regs = src_.regs();
        for (unsigned i = 0; i < 3; ++i)
            regs[0x13 - 1 + i] = std::byte(blk.status[i]);  // receiver status 0x13..0x15
    }
    pint_.enable(in_.irq, 4);
}

void Channel::txPrepare(SrcBus::TxBlock &blk) {
    if (!txDirty_ || suspended_)
        return;
    txDirty_ = false;
    auto cs = src_.txcs();
    auto u = src_.txu();
    for (unsigned i = 0; i < 48; ++i) {
        blk.cs[i] = uint8_t(cs[i]);
        blk.u[i] = uint8_t(u[i]);
    }
}

void Channel::regPrepare(SrcBus::RegBlock &blk) {
    auto regs = src_.regs();
    for (unsigned i = 0; i < blk.size(); ++i)
        blk[i] = uint8_t(regs[i]);
}

Channel::Channel(Integration const &in, SrcBus &bus, lpc865::Ftm &ftm, lpc865::Pint &pint)
    : addr_{0}
    , expectReg_{false}
    , page_{0}
    , suspended_{false}
    , pg0wb_{false}
    , txDirty_{true}
    , delta_{0}
    , changes_{0}
    , in_{in}
    , bus_{bus}
    , ftm_{ftm}
    , pint_{pint}
    , src_{in.in}
{
    src_.updateRegs(in_.init);
    bus_.attach(in_.in.addr, this);
    pint_.attach(in_.irq, 4, *this);
}
