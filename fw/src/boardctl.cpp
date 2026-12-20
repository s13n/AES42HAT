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
    return true;
}

void BoardControl::deselect() {
    if (maskWritten_) {
        maskWritten_ = false;
        sr_.setMask(newMask_);
        sr_.clear(ServiceRequest::restarted);
    }
    for (unsigned i = 0; i < channels && i < chans_.size(); ++i) {
        if (newMode_[i] == mode_[i])
            continue;
        mode_[i] = newMode_[i];
        uint8_t m = mode_[i];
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

uint8_t BoardControl::read(uint8_t reg) const {
    switch (reg) {
    case MODE: case MODE + 1: case MODE + 2: case MODE + 3:
        return newMode_[reg - MODE];
    case SRMASK: case SRMASK + 1: case SRMASK + 2: case SRMASK + 3:
        return uint8_t(sr_.mask() >> (8 * (reg - SRMASK)));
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
    case SRMASK: case SRMASK + 1: case SRMASK + 2: case SRMASK + 3: {
        if (!maskWritten_)
            newMask_ = sr_.mask();
        unsigned shift = 8 * (reg - SRMASK);
        newMask_ = (newMask_ & ~(0xFFu << shift)) | (uint32_t(val) << shift);
        maskWritten_ = true;
        break;
    }
    default:
        break;
    }
}

BoardControl::BoardControl(std::span<Channel> chans, ServiceRequest &sr)
    : addr_{0}
    , expectReg_{false}
    , maskWritten_{false}
    , mode_{}
    , newMode_{}
    , newMask_{0}
    , chans_{chans}
    , sr_{sr}
{
}

/** @}*/
