/** @file
 * driver for the LPC8 WKT
 * @addtogroup LPC865_wkt
 * @ingroup LPC865
 * @{
 */
module;
#include <cstdint>
#include "hwreg.hpp"
module wkt_drv;
import lpc8.WKT;

using namespace lpc8::WKT;

void lpc865::Wkt::isr() {
    auto &hw = *in_.registers;
    hw.CTRL.set(hw.CTRL.get());     // clear ALARMFLAG if set
    if (hdl_)
        hdl_->post();
}

void lpc865::Wkt::start(uint32_t count, Handler &hdl) {
    hdl_ = &hdl;
    in_.registers->COUNT.set(count);
}

lpc865::Wkt::Wkt(Intgr const &in, Exception ex, Parameters const &par)
    : in_{in}
    , hdl_{nullptr}
{
    auto &hw = *in_.registers;
    hw.CTRL = CTRL{ .CLKSEL = par.clksel, .ALARMFLAG = 1, .CLEARCTR = CLEAR, .SEL_EXTCLK = par.extclk };

    insert(ex);
}

/** @}*/
