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
}

Clkmgr::Clkmgr(lpc865::Pint &pint, SrcBus &bus, uint8_t irq)
    : irq_{irq}
    , pint_{pint}
    , bus_{bus}
{
    pint_.attach(irq_, 1, *this);
}


void ChannelManagement::act() {
    print("%");
    for (unsigned i = 0; i < 4; ++i)
        channels_[i].updateSrcCtrl();
}

/** @}*/
