/** @file
 * AES42HAT clock management.
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
#include "externs.h"
module clkmgr;


void Clkmgr::isr() {
    pint_.clear(irq_);
    bus_.requestTx();
    phase_.reference(ftm_.getCapture(refCh_));
}

Clkmgr::Clkmgr(lpc865::Pint &pint, SrcBus &bus, uint8_t irq, lpc865::Ftm &ftm, uint8_t refCh, PhaseMeter &phase)
    : irq_{irq}
    , refCh_{refCh}
    , pint_{pint}
    , bus_{bus}
    , ftm_{ftm}
    , phase_{phase}
{
    pint_.attach(irq_, 1, *this);
}


void ChannelManagement::act() {
    for (unsigned i = 0; i < 4; ++i)
        channels_[i].updateSrcCtrl();
}

/** @}*/
