/** @file
 * Selection of the channel that drives RCLK.
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
#include <span>
module rclk;
import nvic_drv;

void RclkSource::select(uint8_t val) {
    unsigned sel = val & SEL;
    if (sel > chans_.size())
        sel = 0;
    arm::disable_irq();
    reg_ = uint8_t(sel | (val & DIV));
    for (unsigned i = 0; i < chans_.size(); ++i)
        if (i + 1 != sel)
            chans_[i].setRclk(false, 0);
    pending_ = sel != 0;
    arm::enable_irq();
    post();
}

uint8_t RclkSource::reg() const {
    bool applied = !pending_;
    for (auto const &ch : chans_)
        applied = applied && ch.regsWritten();
    return reg_ | (applied ? APPLIED : 0);
}

bool RclkSource::othersOff() const {
    unsigned sel = reg_ & SEL;
    for (unsigned i = 0; i < chans_.size(); ++i)
        if (i + 1 != sel && !chans_[i].regsWritten())
            return false;
    return true;
}

void RclkSource::act() {
    arm::disable_irq();
    if (pending_ && othersOff()) {
        pending_ = false;
        chans_[(reg_ & SEL) - 1].setRclk(true, (reg_ & DIV) >> DIV_SHIFT);
    }
    arm::enable_irq();
}

RclkSource::RclkSource(std::span<Channel> chans)
    : chans_{chans}
    , reg_{0}
    , pending_{false}
{
    for (auto &ch : chans_)
        ch.notifyRegDone(this);
}

/** @}*/
