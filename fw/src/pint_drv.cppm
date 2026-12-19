/** @file
 * LPC865 PINT driver
 *
 * @addtogroup LPC865_pint
 * @ingroup LPC865
 * @{
 */

module;
#include <array>
#include <cstdint>
#include "hwreg.hpp"
export module pint_drv;
import nvic_drv;
import nxp.PINT;

export namespace lpc865 {

/** Pin interrupt driver.
 */
class Pint {
public:
    /** Attach and enable pin interrupt.
     * @param mode 0: none, 1: rising edge, 2: falling edge, 3: both edges, 4: low level, 5: high level
     */
    void attach(unsigned num, uint8_t mode, arm::Interrupt &intr);

    void enable(unsigned num, uint8_t mode);

    void disable(unsigned num) {
        enable(num, 0);
    }

    /** Clear the edge detection of an edge triggered pin interrupt. */
    void clear(unsigned num);

    /** @param ex Exception numbers of the pin interrupts INT0..INT7 */
    Pint(nxp::PINT::Intgr const &in, std::array<Exception, 8> const &ex);

private:
    nxp::PINT::Intgr const &in_;
    std::array<Exception, 8> ex_;   //!< Exception numbers of INT0..INT7
};

} //!@}
