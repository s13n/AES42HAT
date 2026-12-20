/** @file
 * Measurement of the phantom voltages.
 * @addtogroup AES42HAT_phantom
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
#include "hwreg.hpp"
module phantom;
import lpc8.ADC;

using namespace lpc8::ADC;

namespace {

constexpr uint32_t sysClock = 60000000;     // ADC clock source in synchronous mode
constexpr uint32_t calClock = 500000;       // ADC clock for self-calibration
constexpr uint32_t adcClock = 1000000;      // ADC clock for measurements; plenty, and
                                            // gentle with the ~10 kOhm source impedance

// Conversion of a 12-bit result to units of 0.1 V, in 16.16 fixed point:
// 0.1 V units = raw / 4095 * Vref * (Rtop + Rbot) / Rbot * 10
constexpr uint32_t vrefMilliVolt = 3300;
constexpr uint32_t rTop = 48700, rBottom = 12000;
constexpr uint32_t scale = uint32_t((uint64_t(vrefMilliVolt) * (rTop + rBottom) * 65536)
                                    / (uint64_t(4095) * rBottom * 100));

// Sequence A: channels 0..3 (PVA..PVD), 7 extra sample clocks, software triggered
constexpr SEQ_CTRLA sequence{ .CHANNELS = 0x0F, .TSAMP = 7, .MODE = 1, .SEQ_ENA = 1 };

} // namespace

void PhantomMonitor::act() {
    auto &hw = *adc_.registers;
    auto start = sequence;
    start.START = 1;
    hw.SEQ_CTRLA = start;
    // Each conversion takes some 25 ADC clocks, i.e. about 100 us for all four.
    // Reading a DAT register clears its DATAVALID, so the last channel's
    // result is kept from the polling loop.
    DAT last{};
    for (unsigned i = 0; i < 100000 && !last.DATAVALID; ++i)
        last = hw.DAT[channels - 1].get();
    if (last.DATAVALID) {
        for (unsigned ch = 0; ch < channels; ++ch) {
            auto dat = ch == channels - 1 ? last : hw.DAT[ch].get();
            uint32_t v = (dat.RESULT * scale + 0x8000) >> 16;
            voltage_[ch] = v > 255 ? 255 : uint8_t(v);
        }
        ++count_;
    }
    wkt_.start(period_, *this);
}

PhantomMonitor::PhantomMonitor(Intgr const &adc, lpc865::Wkt &wkt, uint32_t period)
    : adc_{adc}
    , wkt_{wkt}
    , period_{period}
{
    auto &hw = *adc_.registers;
    // Self-calibration at 500 kHz, then the clock for the measurements
    hw.CTRL = CTRL{ .CLKDIV = sysClock / calClock - 1, .CALMODE = 1 };
    while (hw.CTRL.get().CALMODE)
        ;
    hw.CTRL = CTRL{ .CLKDIV = sysClock / adcClock - 1 };
    hw.SEQ_CTRLA = sequence;
    wkt_.start(period_, *this);
}

/** @}*/
