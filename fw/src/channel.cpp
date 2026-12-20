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
module channel;


bool Channel::select(uint8_t tgt) {
    if ((tgt >> 1) != (0x70 + in_.in.addr))
        return false;
    expectReg_ = !(tgt & 0x01);
    suspended_ = true;      // the host accesses the image: suspend copying
    return true;
}

void Channel::deselect() {
    suspended_ = false;
    if (cuRead_) {
        cuRead_ = false;
        sr_.clear(ServiceRequest::cuChanged(in_.in.addr));
    }
    if (pg0wb_) {
        pg0wb_ = false;
        bus_.requestRegWrite(in_.in.addr);
    }
}

uint8_t Channel::getTxByte() {
    std::byte *ptr = src_.getPtr(addr_ & 0x7F, page_);
    if ((addr_ & 0x7F) != 0x7F && (uint8_t(page_) & 0x03) == 0x01)
        cuRead_ = true;
    if (bool inc = addr_ & 0x80)
        addr_ = (addr_ + 1) | 0x80;
    return ptr ? uint8_t(*ptr) : 0;
}

void Channel::putRxByte(uint8_t val) {
    if (expectReg_) {
        addr_ = val;
        expectReg_ = false;
        return;
    }
    uint8_t reg = addr_ & 0x7F;
    std::byte *ptr = src_.getPtr(reg, page_);
    if (bool inc = addr_ & 0x80)
        addr_ = (addr_ + 1) | 0x80;
    if (!ptr)
        return;
    if (reg == 0x7F) {
        *ptr = std::byte(val);  // page selection
        return;
    }
    switch (uint8_t(page_) & 0x03) {
    case 0x00:                  // control registers: only under host control
        if (!hostCtl_)
            return;
        if (reg == 0x01)
            val &= 0x7F;        // RESET isn't passed on
        *ptr = std::byte(val);
        pg0wb_ = true;
        break;
    case 0x02:                  // transmit C/U data
        *ptr = std::byte(val);
        txDirty_ = true;
        break;
    default:                    // receive C/U data is read-only
        break;
    }
}

void Channel::applyGpo() {
    auto regs = src_.regs();
    regs[0x1B - 1] = std::byte(phantom_ ? 0x01 : 0x00);    // GPO1 = ENx: high or low
    regs[0x1C - 1] = std::byte(mode3_ ? 0x01 : 0x00);      // GPO2 = M3x: high or low
}

void Channel::setMode(bool host, bool phantom, bool mode3) {
    bool changed = phantom != phantom_ || mode3 != mode3_;
    phantom_ = phantom;
    mode3_ = mode3;
    if (host != hostCtl_) {
        hostCtl_ = host;
        if (host)
            return;
        src_.updateRegs(in_.init);  // back to the controller: restore its configuration
        changed = true;
    }
    if (host || !changed)
        return;
    applyGpo();
    bus_.requestRegWrite(in_.in.addr);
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
        if (cs || u) {
            ++changes_;
            sr_.set(ServiceRequest::cuChanged(in_.in.addr));
        }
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

Channel::Channel(Integration const &in, SrcBus &bus, lpc865::Ftm &ftm, lpc865::Pint &pint, ServiceRequest &sr)
    : addr_{0}
    , expectReg_{false}
    , page_{0}
    , suspended_{false}
    , pg0wb_{false}
    , txDirty_{true}
    , hostCtl_{false}
    , cuRead_{false}
    , phantom_{false}
    , mode3_{false}
    , delta_{0}
    , changes_{0}
    , in_{in}
    , bus_{bus}
    , ftm_{ftm}
    , pint_{pint}
    , sr_{sr}
    , src_{in.in}
{
    src_.updateRegs(in_.init);
    applyGpo();                 // phantom power off, mode 2
    bus_.attach(in_.in.addr, this);
    pint_.attach(in_.irq, 4, *this);
}
