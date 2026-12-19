/** @file
 * LPC865 PINT driver
 * @addtogroup LPC865_pint
 * @ingroup LPC865
 * @{
 */
module;
#include <array>
#include <cstdint>
#include "hwreg.hpp"
module pint_drv;
import nxp.PINT;

using namespace nxp::PINT;

void lpc865::Pint::attach(unsigned num, uint8_t mode, arm::Interrupt &intr) {
    intr.insert(num < ex_.size() ? ex_[num] : Exception{});
    enable(num, mode);
}

void lpc865::Pint::clear(unsigned num) {
    auto &hw = *in_.registers;
    hw.IST.set(1u << num);
}

void lpc865::Pint::enable(unsigned num, uint8_t mode) {
    auto &hw = *in_.registers;
    uint32_t mask = 1u << num;
    switch (mode) {
    case 0:
        hw.ISEL = hw.ISEL.val() & ~mask;
        hw.CIENR = mask;
        hw.CIENF = mask;
        return;
    case 1:
        hw.ISEL = hw.ISEL.val() & ~mask;
        hw.SIENR = mask;
        hw.CIENF = mask;
        return;
    case 2:
        hw.ISEL = hw.ISEL.val() & ~mask;
        hw.CIENR = mask;
        hw.SIENF = mask;
        return;
    case 3:
        hw.ISEL = hw.ISEL.val() & ~mask;
        hw.SIENR = mask;
        hw.SIENF = mask;
        return;
    case 4:
        hw.ISEL = hw.ISEL.val() | mask;
        hw.SIENR = mask;
        hw.CIENF = mask;
        return;
    case 5:
        hw.ISEL = hw.ISEL.val() | mask;
        hw.SIENR = mask;
        hw.SIENF = mask;
        return;
    }
}

lpc865::Pint::Pint(Intgr const &in, std::array<Exception, 8> const &ex)
    : in_{in}
    , ex_{ex}
{
    auto &hw = *in_.registers;
    hw.ISEL.set(0x00);
    hw.IENR.set(0x00);
    hw.IENF.set(0x00);
    hw.IST.set(0xFF);
}

/** @}*/
