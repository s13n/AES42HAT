/** @file
 * AES42HAT clock management.
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
#include <span>
#include "externs.h"
module clkmgr;


void Clkmgr::isr() {
    pint_.clear(irq_);
    uint16_t bls = ftm_.getCapture(refCh_);
    if (uint16_t(ftm_.getCount() - bls) < txDelay - 8)
        ftm_.startCompare(cmpCh_, uint16_t(bls + txDelay), *this);
    else
        bus_.requestTx();       // interrupt served late
    phase_.reference(bls);
    for (auto &c : chans_)
        c.tick();
}

void Clkmgr::compareMatch() {
    bus_.requestTx();
}

Clkmgr::Clkmgr(lpc865::Pint &pint, SrcBus &bus, uint8_t irq, lpc865::Ftm &ftm, uint8_t refCh, uint8_t cmpCh, PhaseMeter &phase, std::span<Channel> chans)
    : irq_{irq}
    , refCh_{refCh}
    , cmpCh_{cmpCh}
    , pint_{pint}
    , bus_{bus}
    , ftm_{ftm}
    , phase_{phase}
    , chans_{chans}
{
    pint_.attach(irq_, 1, *this);
}


void ChannelManagement::act() {
    for (unsigned i = 0; i < 4; ++i)
        channels_[i].updateSrcCtrl();
}

/** @}*/
