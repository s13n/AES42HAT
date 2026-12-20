/** @file
 * AES42 mode 2 remote control (AES42-2019, annexes A and B).
 * @addtogroup AES42HAT_remote
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
module remote;
import nvic_drv;

namespace {

// FTM1: 30 MHz, period T = 40000 counts = 1.333 ms (standard mode, annex B)
constexpr uint16_t period = 40000;
constexpr uint16_t matchOne = period / 8;           // pulse of 7/8 T
constexpr uint16_t matchZero = period - period / 8; // pulse of 1/8 T
constexpr uint16_t matchIdle = 0xFFFF;              // no pulse (above MOD)
constexpr uint8_t breakPeriods = 8;                 // minimum break between blocks

} // namespace

bool RemoteControl::enqueue(unsigned ch, uint8_t cmd, uint8_t data) {
    if (ch >= channels)
        return false;
    auto &t = tx_[ch];
    arm::IrqLock lock;
    if (!t.enabled || uint8_t(t.tail - t.head) >= queueSize)
        return false;
    t.queue[t.tail % queueSize] = uint16_t(cmd << 8 | data);
    t.tail = t.tail + 1;
    return true;
}

void RemoteControl::setEnabled(unsigned ch, bool on) {
    if (ch >= channels)
        return;
    auto &t = tx_[ch];
    arm::IrqLock lock;
    t.enabled = on;
    if (!on)
        t.head = t.tail;    // discard; a block being sent is completed
}

unsigned RemoteControl::pending(unsigned ch) const {
    if (ch >= channels)
        return 0;
    auto &t = tx_[ch];
    arm::IrqLock lock;
    return uint8_t(t.tail - t.head) + (t.nbits != 0);
}

void RemoteControl::overflow() {
    // A new period has started, with the values written at the previous
    // overflow. Write the values for the next period.
    for (unsigned ch = 0; ch < channels; ++ch) {
        auto &t = tx_[ch];
        t.quiet = t.nextIdle ? (t.quiet < 255 ? t.quiet + 1 : 255) : 0;
        if (t.brk == 0 && t.nbits == 0 && t.enabled && t.head != t.tail) {
            t.bits = t.queue[t.head % queueSize];
            t.nbits = 16;
            t.head = t.head + 1;
        }
        uint16_t match = matchIdle;
        if (t.brk) {
            --t.brk;
        } else if (t.nbits) {
            --t.nbits;
            match = (t.bits >> t.nbits) & 1 ? matchOne : matchZero;  // MSB first
            if (t.nbits == 0)
                t.brk = breakPeriods;
        }
        t.nextIdle = match == matchIdle;
        ftm_.setMatch(ch, match);
    }
    ftm_.sync();
}

bool RemoteControl::select(uint8_t tgt) {
    if ((tgt >> 1) != address)
        return false;
    index_ = 0;
    return true;
}

void RemoteControl::deselect() {
}

uint8_t RemoteControl::getTxByte() {
    uint8_t i = index_;
    index_ = i + 1;
    if (i >= channels)
        return 0;
    unsigned n = pending(i);
    return n > 255 ? 255 : uint8_t(n);
}

void RemoteControl::putRxByte(uint8_t val) {
    uint8_t i = index_;
    index_ = i + 1;
    if (i == 0)
        ch_ = val;
    else if (i & 1)
        cmd_ = val;
    else
        enqueue(ch_, cmd_, val);
}

RemoteControl::RemoteControl(lpc865::Ftm &ftm)
    : ftm_{ftm}
{
    for (auto &t : tx_)
        t.nextIdle = true;
    ftm_.setClient(this);
}

/** @}*/
