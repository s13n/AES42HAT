/** @file
 * Board control, I2C target address 0x74.
 * @addtogroup AES42HAT_host
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
#include <span>
module boardctl;

bool BoardControl::select(uint8_t tgt) {
    if ((tgt >> 1) != address)
        return false;
    expectReg_ = !(tgt & 0x01);
    if (!expectReg_) {
        for (unsigned i = 0; i < channels; ++i) {
            phase_[i] = phaseMeter_.phase(i);
            freq_[i] = phaseMeter_.frequency(i);
            pllStat_[i] = pll_.status(i);
        }
        pllCount_ = pll_.count();
        measCount_ = uint8_t(phaseMeter_.count());
    }
    return true;
}

void BoardControl::deselect() {
    if (rateDirty_)             // MCLK written before takes effect with the rate factor
        applyClock();
    if (rclkDirty_) {
        rclkDirty_ = false;
        rclk_.select(rclkReg_);
    }
    if (measStart_) {
        measStart_ = false;
        rclkMeter_.start(measGate_);
    }
    if (pllIntDirty_) {
        pllIntDirty_ = false;
        pll_.setInterval(pllInterval_);
        pllInterval_ = pll_.interval();     // as limited by the PLL
    }
    for (unsigned ch = 0; ch < channels; ++ch) {
        if (!(pllDirty_ & 1u << ch))
            continue;
        uint8_t const *r = pllPar_[ch];
        auto u16 = [r](unsigned i) { return uint16_t(r[i] | r[i + 1] << 8); };
        pll_.setParams(ch, {
            .ctrl = r[0],
            .kp = u16(2),
            .ki = u16(4),
            .kd = u16(6),
            .dmax = r[8],
            .offset = int16_t(u16(10)),
        });
        storePllParams(ch);     // as limited by the PLL
    }
    pllDirty_ = 0;
    for (unsigned i = 0; i < channels && i < chans_.size(); ++i)
        if (rxPathDirty_ & 1u << i)
            chans_[i].setBypass(rxPath_[i] & BYPASS);
    rxPathDirty_ = 0;
    for (unsigned i = 0; i < channels && i < chans_.size(); ++i)
        if (muteDirty_ & 1u << i)
            chans_[i].setMute(mute_[i] & MUTE_IN, mute_[i] & MUTE_OUT);
    muteDirty_ = 0;
    for (unsigned i = 0; i < channels && i < chans_.size(); ++i)
        if (autoMuteDirty_ & 1u << i)
            chans_[i].setAutoMute(autoMute_[i]);
    autoMuteDirty_ = 0;
    for (unsigned i = 0; i < channels && i < chans_.size(); ++i)
        if (srcSetDirty_ & 1u << i) {
            uint8_t const *r = srcSet_[i];
            chans_[i].setSrc({ .ctrl = r[0], .owl = uint8_t(r[1] & SRC_OWL), .att = { r[2], r[3] },
                               .mute = bool(r[1] & SRC_MUTE) });
        }
    srcSetDirty_ = 0;
    for (unsigned i = 0; i < channels && i < chans_.size(); ++i) {
        if (newMode_[i] == mode_[i])
            continue;
        mode_[i] = newMode_[i];
        uint8_t m = mode_[i];
        // The voltage is only checked where the controller switches phantom power
        phantom_.expect(i, (m & PHANTOM) && !(m & PASSTHRU));
        // Mode 2 remote control needs phantom power; mode 3 uses the UART instead
        remote_.setEnabled(i, (m & PHANTOM) && !(m & REMOTE));
        remote_.setRepeat(i, m & REPEAT);
        pll_.setEnabled(i, (m & PHANTOM) && !(m & REMOTE) && (m & SYNC));
        chans_[i].setMode({
            .host = bool(m & PASSTHRU),
            .tx = Channel::TxSource((m & EXTLOOP) >> EXTLOOP_SHIFT),
            .intloop = bool(m & INTLOOP),
            .phantom = bool(m & PHANTOM),
            .mode3 = bool(m & REMOTE),
        });
    }
}

uint8_t BoardControl::getTxByte() {
    uint8_t val = read(addr_);
    ++addr_;                // 8 bits: wraps from 0xFF to 0x00
    return val;
}

void BoardControl::putRxByte(uint8_t val) {
    if (expectReg_) {
        addr_ = val;
        expectReg_ = false;
        return;
    }
    write(addr_, val);
    ++addr_;
}

uint8_t BoardControl::read(uint8_t reg) {
    if (reg >= CHANNEL)
        return readChannel((reg - CHANNEL) / channelSize, (reg - CHANNEL) % channelSize);
    switch (reg) {
    case VERSION:
        return firmwareVersion;
    case RATE:
        return rate_ | (clockRejected_ ? 0x40 : 0) | (wclk_.running() ? 0x80 : 0);
    case MCLK ... MCLK + 3:
        return uint8_t(mclk_ >> 8 * (reg - MCLK));
    case RCLK:
        return rclk_.reg();
    case SRMASK ... SRMASK + ServiceRequest::size - 1:
        return sr_.mask(reg - SRMASK);
    case CONSOLE:
        return remote_.console() == RemoteControl::noConsole ? 0xFF : uint8_t(remote_.console());
    case PLLINT:
        return pllInterval_;
    case RCLKMEAS:
        return rclkMeter_.status();
    case RCLKRES ... RCLKRES + 14: {
        auto const &r = rclkMeter_.result();
        unsigned off = reg - RCLKRES;
        auto byte = [](uint32_t v, unsigned i) { return uint8_t(v >> 8 * i); };
        if (off == 0)
            return r.div;
        if (off < 3)
            return byte(r.refBlocks, off - 1);
        if (off < 7)
            return byte(r.cycles, off - 3);
        if (off < 11)
            return byte(r.ticks, off - 7);
        return byte(r.refTicks, off - 11);
    }
    default:
        return 0;
    }
}

uint8_t BoardControl::readChannel(unsigned ch, unsigned off) {
    switch (off) {
    case MODE:
        return newMode_[ch];
    case CSMASK:
        return csMask_[ch];
    case UMASK:
        return uMask_[ch];
    case VPHANTOM:
        sr_.clear(ServiceRequest::channel(ch), ServiceRequest::PHANTOM_FAULT);
        return phantom_.voltage(ch);
    case PHASE ... PHASE + 3:
        return uint32_t(phase_[ch]) >> ((off - PHASE) * 8);
    case FREQ ... FREQ + 1:
        return uint16_t(freq_[ch]) >> ((off - FREQ) * 8);
    case MEASCOUNT:
        return measCount_;
    case PLLCOUNT:
        return pllCount_;
    case PLLSTAT ... PLLSTAT + 3: {
        auto const &s = pllStat_[ch];
        uint32_t v = s.word | uint32_t(uint16_t(s.error)) << 16;
        return v >> ((off - PLLSTAT) * 8);
    }
    case PLLPAR ... PLLPAR + pllParSize - 1:
        return pllPar_[ch][off - PLLPAR];
    case RXPATH: {
        sr_.clear(ServiceRequest::channel(ch), ServiceRequest::RXLOCK_CHANGED);
        bool active = ch < chans_.size() && chans_[ch].bypassActive();
        return (rxPath_[ch] & BYPASS) | (rxLock_[ch] ? RXLOCK : 0) | (active ? BYPASSED : 0);
    }
    case MUTE:
        return mute_[ch];
    case SRCSET ... SRCSET + srcSetSize - 1:
        return srcSet_[ch][off - SRCSET];
    case RXERR ... RXERR + Channel::rxErrors - 1:
        return ch < chans_.size() ? chans_[ch].errorCount(off - RXERR) : 0;
    case AUTOMUTE:
        return autoMute_[ch];
    case AUTOMUTED:
        return ch < chans_.size() ? chans_[ch].autoMuted() : 0;
    default:
        return 0;
    }
}

void BoardControl::write(uint8_t reg, uint8_t val) {
    if (reg >= CHANNEL) {
        writeChannel((reg - CHANNEL) / channelSize, (reg - CHANNEL) % channelSize, val);
        return;
    }
    switch (reg) {
    case SRMASK ... SRMASK + ServiceRequest::size - 1:
        sr_.setMask(reg - SRMASK, val);
        break;
    case CONSOLE:
        remote_.setConsole(val < channels ? int(val) : RemoteControl::noConsole);
        break;
    case RATE:
        newRate_ = val & 0x03;
        rateDirty_ = true;
        break;
    case MCLK ... MCLK + 3: {
        unsigned sh = 8 * (reg - MCLK);
        newMclk_ = (newMclk_ & ~(uint32_t(0xFF) << sh)) | uint32_t(val) << sh;
        mclkDirty_ = true;
        break;
    }
    case RCLK:
        rclkReg_ = val;
        rclkDirty_ = true;
        break;
    case PLLINT:
        pllInterval_ = val;
        pllIntDirty_ = true;
        break;
    case RCLKMEAS:
        measGate_ = val;
        measStart_ = true;
        break;
    default:
        break;
    }
}

void BoardControl::writeChannel(unsigned ch, unsigned off, uint8_t val) {
    switch (off) {
    case MODE:
        newMode_[ch] = val & MODEMASK;
        break;
    case CSMASK:
        csMask_[ch] = val & 0x77;
        if (ch < chans_.size())
            chans_[ch].setChangeMask(csMask_[ch], uMask_[ch]);
        break;
    case UMASK:
        uMask_[ch] = val & 0x77;
        if (ch < chans_.size())
            chans_[ch].setChangeMask(csMask_[ch], uMask_[ch]);
        break;
    case PLLPAR ... PLLPAR + pllParSize - 1:
        if (off - PLLPAR != 1 && off - PLLPAR != 9) {   // reserved
            pllPar_[ch][off - PLLPAR] = val;
            pllDirty_ |= 1u << ch;
        }
        break;
    case RXPATH:
        rxPath_[ch] = val & BYPASS;
        rxPathDirty_ |= 1u << ch;
        break;
    case MUTE:
        mute_[ch] = val & (MUTE_IN | MUTE_OUT);
        muteDirty_ |= 1u << ch;
        break;
    case AUTOMUTE:
        autoMute_[ch] = val & Channel::autoMuteMask;
        autoMuteDirty_ |= 1u << ch;
        break;
    case SRCSET ... SRCSET + srcSetSize - 1:
        srcSet_[ch][off - SRCSET] = off == SRCSET ? val & Channel::srcCtrlMask : off == SRCSET + 1 ? val & (SRC_OWL | SRC_MUTE) : val;
        srcSetDirty_ |= 1u << ch;
        break;
    default:
        break;
    }
}

namespace {

/** Clock setting of the SRC4392 for a rate factor and MCLK frequency, or
 * false if the combination is out of range. PLL1: MCLK * K / P = 98.304 MHz,
 * K = J.D (D in 1/10000); with D != 0, MCLK / P must be 10..20 MHz and J
 * 4..11, which P = 1 (MCLK up to 20 MHz) or 2 (above) satisfies over the
 * accepted MCLK range (data sheet, register 0x0F). */
bool clockFor(uint8_t factor, uint32_t mclk, Channel::Clock &clk) {
    static constexpr uint8_t divCode[4] = { 3, 3, 1, 0 };       // 512, 512, 256, 128
    static constexpr uint32_t divisor[4] = { 512, 512, 256, 128 };
    factor &= 0x03;
    if (mclk < BoardControl::mclkMin || mclk > BoardControl::mclkMax)
        return false;
    if (mclk > BoardControl::frameRateMax * divisor[factor])
        return false;
    uint8_t p = mclk > 20000000 ? 2 : 1;
    uint32_t k = uint32_t((uint64_t(983040000000) * p + mclk / 2) / mclk);  // K * 10000
    uint32_t j = k / 10000, d = k % 10000;
    if (j < 4 || j > (d ? 11u : 55u))
        return false;
    clk = { .div = divCode[factor], .p = p, .j = uint8_t(j), .d = uint16_t(d) };
    return true;
}

} // namespace

void BoardControl::applyClock() {
    rateDirty_ = mclkDirty_ = false;
    Channel::Clock clk;
    if (!clockFor(newRate_, newMclk_, clk)) {
        clockRejected_ = true;
        newRate_ = rate_;
        newMclk_ = mclk_;
        return;
    }
    clockRejected_ = false;
    mclk_ = newMclk_;
    rate_ = newRate_;
    for (auto &c : chans_)
        c.setClock(clk);
    wclk_.setRate(rate_);       // (re)starts WCLK, as any write to 0x02 did before
}

void BoardControl::measured() {
    for (unsigned ch = 0; ch < channels && ch < chans_.size(); ++ch) {
        bool lock = phaseMeter_.phase(ch) != PhaseMeter::invalidPhase && !chans_[ch].unlocked();
        if (lock == rxLock_[ch])
            continue;
        rxLock_[ch] = lock;
        sr_.set(ServiceRequest::channel(ch), ServiceRequest::RXLOCK_CHANGED);
    }
}

void BoardControl::storePllParams(unsigned ch) {
    auto const p = pll_.params(ch);
    uint8_t *r = pllPar_[ch];
    auto put16 = [r](unsigned i, uint16_t v) { r[i] = uint8_t(v); r[i + 1] = uint8_t(v >> 8); };
    r[0] = p.ctrl;
    r[1] = 0;
    put16(2, p.kp);
    put16(4, p.ki);
    put16(6, p.kd);
    r[8] = p.dmax;
    r[9] = 0;
    put16(10, uint16_t(p.offset));
}

BoardControl::BoardControl(std::span<Channel> chans, ServiceRequest &sr, PhantomMonitor &phantom, RemoteControl &remote, PhaseMeter &phase, Pll &pll, WordClock &wclk, RclkSource &rclk, RclkMeter &rclkMeter)
    : addr_{0}
    , expectReg_{false}
    , mode_{}
    , newMode_{}
    , csMask_{}
    , uMask_{}
    , phase_{}
    , freq_{}
    , rate_{0}
    , newRate_{0}
    , rateDirty_{false}
    , mclk_{mclkDefault}
    , newMclk_{mclkDefault}
    , mclkDirty_{false}
    , clockRejected_{false}
    , rclkReg_{0}
    , rclkDirty_{false}
    , measGate_{0}
    , measStart_{false}
    , pllInterval_{0}
    , pllIntDirty_{false}
    , pllPar_{}
    , pllDirty_{0}
    , pllStat_{}
    , pllCount_{0}
    , measCount_{0}
    , rxPath_{}
    , rxPathDirty_{0}
    , mute_{}
    , autoMute_{}
    , autoMuteDirty_{0}
    , srcSet_{}
    , srcSetDirty_{0}
    , muteDirty_{0}
    , rxLock_{}
    , chans_{chans}
    , sr_{sr}
    , phantom_{phantom}
    , remote_{remote}
    , phaseMeter_{phase}
    , pll_{pll}
    , wclk_{wclk}
    , rclk_{rclk}
    , rclkMeter_{rclkMeter}
{
    pllInterval_ = pll_.interval();
    for (unsigned ch = 0; ch < channels; ++ch)
        storePllParams(ch);
    phaseMeter_.addListener(this);
}

/** @}*/
