/** @file
 * object representing a channel with one SRC4392
 * @addtogroup Channel
 * @ingroup AES42HAT
 * @{
 */
module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
module channel;

namespace {

/** AES3 channel status CRCC (AES3-2, 5.5.11): G(x) = x^8 + x^4 + x^3 + x^2 + 1,
 * initial state all ones, over bytes 0..22 in transmission order. The
 * SRC4392 buffers hold each byte bit-reversed (the first transmitted bit in
 * the MSB), so the CRC runs MSB first over the buffer bytes, and its result
 * is byte 23 as the buffer holds it. Table for one byte at a time. */
constexpr auto crccTable = [] {
    std::array<uint8_t, 256> t{};
    for (unsigned i = 0; i < 256; ++i) {
        uint8_t c = uint8_t(i);
        for (unsigned b = 0; b < 8; ++b)
            c = c & 0x80 ? uint8_t(c << 1) ^ 0x1D : uint8_t(c << 1);
        t[i] = c;
    }
    return t;
}();

/** Enters the CRCC into byte 23 of both subchannels of a channel status
 * buffer (left at even, right at odd addresses) that are in professional
 * format (byte 0 bit 0, the buffer's MSB); consumer format has no CRCC. */
void enterCrcc(std::span<std::byte> cs) {
    for (unsigned sub = 0; sub < 2; ++sub) {
        if (!(uint8_t(cs[sub]) & 0x80))
            continue;
        uint8_t crc = 0xFF;
        for (unsigned i = sub; i < 46; i += 2)
            crc = crccTable[crc ^ uint8_t(cs[i])];
        cs[46 + sub] = std::byte(crc);
    }
}

} // namespace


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
        sr_.clear(ServiceRequest::channel(in_.in.addr), cuRead_);
        cuRead_ = 0;
    }
    if (pg0wb_) {
        pg0wb_ = false;
        requestRegs();
    }
}

uint8_t Channel::getTxByte() {
    std::byte *ptr = src_.getPtr(addr_ & 0x7F, page_);
    if (ptr && (addr_ & 0x7F) != 0x7F && (uint8_t(page_) & 0x03) == 0x01)
        cuRead_ |= (addr_ & 0x40) ? ServiceRequest::U_CHANGED : ServiceRequest::CS_CHANGED;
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

void Channel::applyMode() {
    auto regs = src_.regs();
    auto reg = [&](uint8_t r) -> uint8_t { return uint8_t(regs[r - 1]); };
    auto set = [&](uint8_t r, uint8_t v) { regs[r - 1] = std::byte(v); };
    auto init = [&](uint8_t r) -> uint8_t { return uint8_t(in_.init.begin()[r - 1]); };

    // Port A output source (AOUTS, 0x03 bits 5:4): its own input for internal
    // loopback, the receiver (DIR) output with the SRC bypassed, else as
    // configured in the init data (SRC)
    uint8_t aouts = mode_.intloop ? 0x00 : bypass_ ? 0x20 : init(0x03) & 0x30;
    // and its mute (AMUTE, bit 6)
    autoOn_ = softAutoMute();
    set(0x03, (reg(0x03) & ~0x70) | aouts | (muteIn_ || (autoOn_ && !mode_.intloop) ? 0x40 : 0x00));

    // DIT input source (TXIS, 0x07 bits 4:3): Port A, Port B, DIR, SRC
    uint8_t txis = 0;
    switch (mode_.tx) {
    case TxSource::pi:    txis = 0; break;
    case TxSource::src:   txis = 3; break;
    case TxSource::dir:   txis = 2; break;
    case TxSource::input: txis = 0; break;      // not used, the line driver bypasses the DIT
    }
    set(0x07, (reg(0x07) & ~0x18) | (txis << 3));

    // Line driver source (LDMUX, 0x08 bit 4) and bypass multiplexer (BYPMUX,
    // 0x08 bits 7:6): for input loopback, the line receiver selected by the
    // input multiplexer (RXMUX, 0x0D bits 1:0) goes straight to the line driver
    // The transmitter's mute (TXMUTE, bit 1) zeroes the audio data
    bool const sendsRx = mode_.tx == TxSource::src || mode_.tx == TxSource::dir;
    uint8_t txc2 = (reg(0x08) & ~0xD2) | (muteOut_ || (autoOn_ && sendsRx) ? 0x02 : 0x00);
    if (mode_.tx == TxSource::input)
        txc2 |= 0x10 | (reg(0x0D) & 0x03) << 6;
    else
        txc2 |= init(0x08) & 0xC0;
    set(0x08, txc2);

    // Processing by the SRC, with its soft mute (MUTE, 0x2D bit 4)
    set(0x2D, (init(0x2D) & ~0x10) | (srcSet_.mute ? 0x10 : 0x00));
    set(0x2E, srcSet_.ctrl & srcCtrlMask);
    set(0x2F, uint8_t(srcSet_.owl << 6));
    set(0x30, srcSet_.att[0]);
    set(0x31, srcSet_.att[1]);

    // GPO1 = ENx, GPO2 = M3x: output low (0x00) or high (0x01)
    set(0x1B, mode_.phantom ? 0x01 : 0x00);
    set(0x1C, mode_.mode3 ? 0x01 : 0x00);

    // Recovered clock output: RXCKOD (0x0E bits 2:1), RXCKOE (0x0E bit 0).
    // While it drives RCLK, PLL2 free runs on loss of lock (LOL, bit 4):
    // the DIR takes MCLK as reference, which wavers while the clock
    // synthesizer locks to RCLK; a stopping RXCKO would deadlock that.
    // Mute on loss of lock (RXAMLL, bit 3).
    set(0x0E, (reg(0x0E) & ~0x1F) | (autoMute_ & NOLOCK ? 0x08 : 0x00) | (rclk_.div & 0x03) << 1 | (rclk_.on ? 0x11 : 0x00));

    // Clock dividers for the transmit rate: Port A master mode (ADIV, 0x04
    // bits 1:0; only channel A's Port A is master, the others ignore it) and
    // the transmitter (TXDIV, 0x07 bits 6:5). PLL1 of the receiver, which
    // takes MCLK as reference: P (0x0F bits 7:4), J (0x0F bits 3:0 and 0x10
    // bits 7:6), D (0x10 bits 5:0 and 0x11).
    set(0x04, (reg(0x04) & ~0x03) | (clock_.div & 0x03));
    set(0x07, (reg(0x07) & ~0x60) | (clock_.div & 0x03) << 5);
    set(0x0F, uint8_t((clock_.p & 0x0F) << 4 | (clock_.j & 0x3F) >> 2));
    set(0x10, uint8_t((clock_.j & 0x03) << 6 | (clock_.d >> 8 & 0x3F)));
    set(0x11, uint8_t(clock_.d));
}

void Channel::setClock(Clock const &clk) {
    if (clk == clock_)
        return;
    clock_ = clk;
    if (mode_.host)
        return;             // under host control, the registers are the host's business
    applyMode();
    requestRegs();
}

void Channel::requestRegs() {
    regGen_ = regGen_ + 1;
    bus_.requestRegWrite(in_.in.addr);
}

void Channel::setRclk(bool on, uint8_t div) {
    Rclk r{ .on = on, .div = uint8_t(div & 0x03) };
    if (r == rclk_)
        return;
    rclk_ = r;
    if (mode_.host)
        return;             // under host control, the registers are the host's business
    applyMode();
    requestRegs();
}

void Channel::setBypass(bool on) {
    if (on == bypass_)
        return;
    bypass_ = on;
    if (mode_.host)
        return;             // under host control, the registers are the host's business
    applyMode();
    requestRegs();
}

void Channel::setMute(bool in, bool out) {
    if (in == muteIn_ && out == muteOut_)
        return;
    muteIn_ = in;
    muteOut_ = out;
    if (mode_.host)
        return;             // under host control, the registers are the host's business
    applyMode();
    requestRegs();
}

void Channel::setAutoMute(uint8_t mask) {
    if (mask == autoMute_)
        return;
    autoMute_ = mask;
    if (!(mask & NOTVALID))
        invalid_ = false;
    else if (validHold_)
        validHold_ = 1;         // look again at once
    if (mode_.host)
        return;             // under host control, the registers are the host's business
    applyMode();
    requestRegs();
}

uint8_t Channel::autoMuted() const {
    if (mode_.host)
        return 0;
    uint8_t res = 0;
    if (!receiving_)
        res |= NOLOCK;
    if (nonAudio_)
        res |= NONAUDIO;
    // The chip unmutes when it has locked, before the first channel status:
    // wait from the loss of lock on. Without its mute, the audio is wanted.
    else if (audioCount_ < audioBlocks && (autoMute_ & NONAUDIO) && (receiving_ || (autoMute_ & NOLOCK)))
        return (res & autoMute_) | (invalid_ ? NOTVALID : 0) | WAITING;
    if (invalid_)
        res |= NOTVALID;
    return res & autoMute_;
}

void Channel::updateAutoMute() {
    if (mode_.host || softAutoMute() == autoOn_)
        return;
    applyMode();
    requestRegs();
}

void Channel::rxAudio(SrcBus::RxBlock const &blk) {
    // Channel status byte 0 of both subchannels, bit 1: not linear PCM, in
    // professional and consumer format; the SRC4392 holds the bytes
    // bit-reversed. Register 0x12: IEC 61937 or DTS stream detected.
    if (((blk.cs[0] | blk.cs[1]) & 0x40) || (blk.status[0] & 0x03)) {
        nonAudio_ = true;
        audioCount_ = 0;
    } else if (audioCount_ < audioBlocks && (audioCount_ = audioCount_ + 1) == audioBlocks) {
        nonAudio_ = false;
    }
}

void Channel::setSrc(Src const &src) {
    if (src == srcSet_)
        return;
    srcSet_ = src;
    if (mode_.host)
        return;             // under host control, the registers are the host's business
    applyMode();
    requestRegs();
}

bool Channel::unlocked() const {
    return uint8_t(src_.regs()[0x14 - 1]) & 0x04;
}

void Channel::setMode(Mode const &mode) {
    bool wasHost = mode_.host;
    bool changed = !(mode == mode_);
    mode_ = mode;
    hostCtl_ = mode.host;
    if (mode.host || !changed)
        return;             // under host control, the registers are the host's business
    if (wasHost)
        src_.updateRegs(in_.init);  // back to the controller: restore its configuration
    applyMode();
    requestRegs();
}

namespace {

/** Expand a change detection mask byte into a bit per buffer byte.
 * Buffer layout (data sheet, tables 5 and 6): address = 2 * byte + subchannel,
 * left subchannel (channel 1) at even, right subchannel (channel 2) at odd
 * addresses. Mask bits 0..2 select groups of the left subchannel, bits 4..6
 * the same groups of the right subchannel.
 */
uint64_t expandMask(uint8_t mask, uint8_t const (&first)[3], uint8_t const (&last)[3]) {
    uint64_t res = 0;
    for (unsigned sub = 0; sub < 2; ++sub)
        for (unsigned g = 0; g < 3; ++g)
            if (mask & (1u << (g + 4 * sub)))
                for (unsigned b = first[g]; b <= last[g]; ++b)
                    res |= uint64_t(1) << (2 * b + sub);
    return res;
}

} // namespace

void Channel::setChangeMask(uint8_t cs, uint8_t u) {
    csEnable_ = expandMask(cs, {0, 6, 14}, {5, 13, 21});    // bytes 22, 23 never
    uEnable_ = expandMask(u, {0, 1, 23}, {0, 22, 23});
}

bool Channel::consoleMode() const {
    // Channel status byte 1 of the right subchannel (page 1 address 0x03),
    // user bits management in bits 4..7: 0110 (IEC 62537). The SRC4392 holds
    // the byte bit-reversed, so the field is in register bits 3..0, reversed.
    return (uint8_t(src_.rxcs()[2 * 1 + 1]) & 0x0F) == 0x06;
}

void Channel::isr() {
    // What caused the interrupt is only known from the status, see rxStatus()
    capture_ = ftm_.getCapture(in_.tch);
    captureRef_ = ftm_.getCapture(in_.rch);
    pint_.disable(in_.irq);     // re-enabled when the receive sequence has completed
    bus_.requestRx(in_.in.addr);
}

/* The SRC4392 only sets the status bits that are enabled as interrupt sources
 * (tested with PARITY), so the errors share the INT pin with the block start.
 * Returns whether the channel status and user data read are those of a new
 * block received without errors. */
bool Channel::rxStatus(uint8_t st2, uint8_t st3) {
    constexpr uint8_t RBTI = 0x01, UNLK = 0x04, BPERR = 0x10, VBIT = 0x20, PAR = 0x40;
    bool const slip = st3 & 0x01;
    // Without a signal, a change of MCLK upsets the receiver, too: not an error
    if (st2 & RBTI)
        receiving_ = true;
    auto count = [this](bool on, RxError e) { if (on && receiving_) errors_[e] = uint8_t(errors_[e] + 1); };
    count(st2 & PAR, PARITY);
    count(st2 & BPERR, CODING);
    count(st2 & UNLK, UNLOCK);
    count(st2 & VBIT, INVALID);
    count(slip, SLIP);
    if (st2 & UNLK) {
        receiving_ = false;
        nonAudio_ = false;      // may be another signal when it is back
        audioCount_ = 0;
    }

    bool const other = slip || (st2 & (UNLK | BPERR | VBIT | PAR));
    // The capture is only that of the block start if nothing else pulled INT
    // low, and if it isn't left from the time the interrupt was off
    if ((st2 & RBTI) && !other && !resumed_) {
        phase_.block(in_.in.addr, capture_, captureRef_, paused_);
        paused_ = false;
    }
    resumed_ = false;
    if ((st2 & VBIT) && !mode_.host) {
        // Not an error of the reception: a source may mark all its samples.
        // Keep it from the interrupt for a while, so the blocks get through
        // and not for long if the signal is muted meanwhile.
        invalid_ = autoMute_ & NOTVALID;
        validHold_ = invalid_ ? atRate(muteHold) : validTicks;
        recheck_ = 0;
        src_.regs()[0x16 - 1] = std::byte(rxMask());
        requestRegs();
    }
    // Errors may follow each other at the subframe rate: pause the interrupt,
    // to leave the SPI bus and the CPU to the other channels
    if (other) {
        pause_ = pauseTicks;
        paused_ = true;
    }
    return (st2 & RBTI) && !(st2 & (UNLK | BPERR | PAR));
}

void Channel::tick() {
    if (validHold_ && (validHold_ = validHold_ - 1, !validHold_) && !mode_.host) {
        src_.regs()[0x16 - 1] = std::byte(rxMask());
        requestRegs();
        if (invalid_)
            recheck_ = atRate(muteRecheck);
    } else if (recheck_ && (recheck_ = recheck_ - 1, !recheck_)) {
        invalid_ = false;
        updateAutoMute();
    }
    if (pause_ && (pause_ = pause_ - 1, !pause_)) {
        resumed_ = true;
        pint_.enable(in_.irq, 4);
    }
}

void Channel::rxDone(SrcBus::RxBlock const &blk) {
    bool const good = rxStatus(blk.status[2], blk.status[3]);
    if (good)
        rxAudio(blk);
    updateAutoMute();
    if (!suspended_ && good) {
        auto cs = src_.updateCS(std::as_bytes(std::span(blk.cs))) & csEnable_;
        auto u = src_.updateU(std::as_bytes(std::span(blk.u))) & uEnable_;
        if (cs || u) {
            ++changes_;
            sr_.set(ServiceRequest::channel(in_.in.addr),
                    (cs ? ServiceRequest::CS_CHANGED : 0) | (u ? ServiceRequest::U_CHANGED : 0));
        }
    }
    if (!suspended_) {
        auto regs = src_.regs();
        for (unsigned i = 0; i < 4; ++i)
            regs[0x12 - 1 + i] = std::byte(blk.status[i]);  // receiver status 0x12..0x15
        for (unsigned i = 0; i < 2; ++i)
            regs[0x32 - 1 + i] = std::byte(blk.ratio[i]);   // SRC ratio 0x32..0x33
    }
    if (!pause_)
        pint_.enable(in_.irq, 4);   // else tick() does
}

bool Channel::txPrepare(SrcBus::TxBlock &blk) {
    auto regs = src_.regs();
    blk.ctrl2 = uint8_t(regs[0x08 - 1]);
    blk.singleRate = (uint8_t(regs[0x07 - 1]) & 0x60) == 0x60;  // TXDIV = 512
    if (suspended_)
        return false;           // the host is changing the data: the chip repeats the last block
    auto cs = src_.txcs();
    if (txDirty_) {
        txDirty_ = false;
        enterCrcc(cs);          // in the host image too, so that it reads back as sent
    }
    auto u = src_.txu();
    for (unsigned i = 0; i < 48; ++i) {
        blk.cs[i] = uint8_t(cs[i]);
        blk.u[i] = uint8_t(u[i]);
    }
    return true;
}

void Channel::regPrepare(SrcBus::RegBlock &blk) {
    auto regs = src_.regs();
    for (unsigned i = 0; i < blk.size(); ++i)
        blk[i] = uint8_t(regs[i]);
    regSentGen_ = regGen_;
}

void Channel::regDone() {
    regDoneGen_ = regSentGen_;
    if (regListener_)
        regListener_->post();
}

Channel::Channel(Integration const &in, SrcBus &bus, lpc865::Ftm &ftm, lpc865::Pint &pint, ServiceRequest &sr, PhaseMeter &phase)
    : addr_{0}
    , expectReg_{false}
    , page_{0}
    , suspended_{false}
    , pg0wb_{false}
    , txDirty_{true}
    , hostCtl_{false}
    , cuRead_{0}
    , mode_{}
    , rclk_{}
    , bypass_{false}
    , muteIn_{false}
    , muteOut_{false}
    , srcSet_{}
    , clock_{}
    , regGen_{0}
    , regSentGen_{0}
    , regDoneGen_{0}
    , regListener_{nullptr}
    , csEnable_{0}
    , uEnable_{0}
    , capture_{0}
    , captureRef_{0}
    , pause_{0}
    , resumed_{false}
    , paused_{false}
    , receiving_{false}
    , validHold_{0}
    , autoMute_{0}
    , autoOn_{false}
    , nonAudio_{false}
    , invalid_{false}
    , audioCount_{0}
    , recheck_{0}
    , errors_{}
    , changes_{0}
    , in_{in}
    , bus_{bus}
    , ftm_{ftm}
    , pint_{pint}
    , sr_{sr}
    , phase_{phase}
    , src_{in.in}
{
    src_.updateRegs(in_.init);
    applyMode();                // no loopback, phantom power off, mode 2
    bus_.attach(in_.in.addr, this);
    pint_.attach(in_.irq, 4, *this);
}
