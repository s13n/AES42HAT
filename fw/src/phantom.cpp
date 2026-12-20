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

// AES42: 10 V +/- 0.5 V at the source, in units of 0.1 V
constexpr uint8_t vMin = 95, vMax = 105;
constexpr uint8_t settleCount = 2;          // measurements skipped after switching on
constexpr uint32_t retryPeriod = 20;        // WKT counts (~2 ms) until a measurement is repeated
constexpr uint8_t maxRetries = 200;

// Sequence A: channels 0..3 (PVA..PVD), 7 extra sample clocks, software triggered
constexpr SEQ_CTRLA sequence{ .CHANNELS = 0x0F, .TSAMP = 7, .MODE = 1, .SEQ_ENA = 1 };

} // namespace

void PhantomMonitor::act() {
    auto &hw = *adc_.registers;
    bool quiet[channels];
    for (unsigned ch = 0; ch < channels; ++ch)
        quiet[ch] = remote_.quiet(ch);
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
            if (!quiet[ch])
                continue;           // remote control pulse possible: keep the previous value
            uint32_t v = (dat.RESULT * scale + 0x8000) >> 16;
            voltage_[ch] = v > 255 ? 255 : uint8_t(v);
            if (!expected_[ch])
                continue;
            if (settle_[ch]) {
                settle_[ch] = settle_[ch] - 1;
                continue;
            }
            if (voltage_[ch] < vMin || voltage_[ch] > vMax)
                sr_.set(ServiceRequest::channel(ch), ServiceRequest::PHANTOM_FAULT);
        }
        ++count_;
    }
    bool retry = false;
    for (unsigned ch = 0; ch < channels; ++ch)
        retry = retry || !quiet[ch];
    if (retry && retries_ < maxRetries) {
        ++retries_;
        wkt_.start(retryPeriod, *this);
    } else {
        retries_ = 0;
        wkt_.start(period_, *this);
    }
}

void PhantomMonitor::expect(unsigned ch, bool on) {
    if (ch >= channels || on == expected_[ch])
        return;
    settle_[ch] = settleCount;
    expected_[ch] = on;
}

PhantomMonitor::PhantomMonitor(Intgr const &adc, lpc865::Wkt &wkt, uint32_t period, ServiceRequest &sr, RemoteControl &remote)
    : adc_{adc}
    , wkt_{wkt}
    , sr_{sr}
    , remote_{remote}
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
