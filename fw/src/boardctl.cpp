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
    }
    return true;
}

void BoardControl::deselect() {
    if (pllDirty_) {
        pllDirty_ = false;
        auto u16 = [this](unsigned i) { return uint16_t(pllPar_[i] | pllPar_[i + 1] << 8); };
        pll_.setParams({
            .interval = pllPar_[0],
            .ctrl = pllPar_[1],
            .kp = u16(2),
            .ki = u16(4),
            .kd = u16(6),
            .dmax = pllPar_[8],
            .offset = int16_t(u16(10)),
        });
        storePllParams();       // as limited by the PLL
    }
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
    addr_ = (addr_ + 1) & 0x7F;
    return val;
}

void BoardControl::putRxByte(uint8_t val) {
    if (expectReg_) {
        addr_ = val & 0x7F;
        expectReg_ = false;
        return;
    }
    write(addr_, val);
    addr_ = (addr_ + 1) & 0x7F;
}

uint8_t BoardControl::read(uint8_t reg) {
    switch (reg) {
    case MODE: case MODE + 1: case MODE + 2: case MODE + 3:
        return newMode_[reg - MODE];
    case CSMASK ... CSMASK + channels - 1:
        return csMask_[reg - CSMASK];
    case UMASK ... UMASK + channels - 1:
        return uMask_[reg - UMASK];
    case VPHANTOM ... VPHANTOM + channels - 1:
        sr_.clear(ServiceRequest::channel(reg - VPHANTOM), ServiceRequest::PHANTOM_FAULT);
        return phantom_.voltage(reg - VPHANTOM);
    case PHASE ... PHASE + 4 * channels - 1:
        return uint32_t(phase_[(reg - PHASE) / 4]) >> ((reg - PHASE) % 4 * 8);
    case FREQ ... FREQ + 2 * channels - 1:
        return uint16_t(freq_[(reg - FREQ) / 2]) >> ((reg - FREQ) % 2 * 8);
    case PLLPAR ... PLLPAR + pllParSize - 1:
        return pllPar_[reg - PLLPAR];
    case PLLCOUNT:
        return pllCount_;
    case PLLSTAT ... PLLSTAT + 4 * channels - 1: {
        auto const &s = pllStat_[(reg - PLLSTAT) / 4];
        uint32_t v = s.word | uint32_t(uint16_t(s.error)) << 16;
        return v >> ((reg - PLLSTAT) % 4 * 8);
    }
    case SRMASK ... SRMASK + ServiceRequest::size - 1:
        return sr_.mask(reg - SRMASK);
    case CONSOLE:
        return remote_.console() == RemoteControl::noConsole ? 0xFF : uint8_t(remote_.console());
    case VERSION:
        return firmwareVersion;
    default:
        return 0;
    }
}

void BoardControl::write(uint8_t reg, uint8_t val) {
    switch (reg) {
    case MODE: case MODE + 1: case MODE + 2: case MODE + 3:
        newMode_[reg - MODE] = val & MODEMASK;
        break;
    case PLLPAR ... PLLPAR + pllParSize - 1:
        pllPar_[reg - PLLPAR] = val;
        pllDirty_ = true;
        break;
    case CONSOLE:
        remote_.setConsole(val < channels ? int(val) : RemoteControl::noConsole);
        break;
    case CSMASK ... CSMASK + channels - 1: {
        unsigned ch = reg - CSMASK;
        csMask_[ch] = val & 0x77;
        if (ch < chans_.size())
            chans_[ch].setChangeMask(csMask_[ch], uMask_[ch]);
        break;
    }
    case UMASK ... UMASK + channels - 1: {
        unsigned ch = reg - UMASK;
        uMask_[ch] = val & 0x77;
        if (ch < chans_.size())
            chans_[ch].setChangeMask(csMask_[ch], uMask_[ch]);
        break;
    }
    case SRMASK ... SRMASK + ServiceRequest::size - 1:
        sr_.setMask(reg - SRMASK, val);
        break;
    default:
        break;
    }
}

void BoardControl::storePllParams() {
    auto const &p = pll_.params();
    auto put16 = [this](unsigned i, uint16_t v) { pllPar_[i] = uint8_t(v); pllPar_[i + 1] = uint8_t(v >> 8); };
    pllPar_[0] = p.interval;
    pllPar_[1] = p.ctrl;
    put16(2, p.kp);
    put16(4, p.ki);
    put16(6, p.kd);
    pllPar_[8] = p.dmax;
    pllPar_[9] = 0;
    put16(10, uint16_t(p.offset));
}

BoardControl::BoardControl(std::span<Channel> chans, ServiceRequest &sr, PhantomMonitor &phantom, RemoteControl &remote, PhaseMeter &phase, Pll &pll)
    : addr_{0}
    , expectReg_{false}
    , mode_{}
    , newMode_{}
    , csMask_{}
    , uMask_{}
    , phase_{}
    , freq_{}
    , pllPar_{}
    , pllDirty_{false}
    , pllStat_{}
    , pllCount_{0}
    , chans_{chans}
    , sr_{sr}
    , phantom_{phantom}
    , remote_{remote}
    , phaseMeter_{phase}
    , pll_{pll}
{
    storePllParams();
}

/** @}*/
