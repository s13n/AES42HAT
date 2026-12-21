/** @file
 * Frequency measurement of RCLK through CLKOUT.
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
module rclkmeter;
import lpc8.FTM;

using namespace lpc8::SYSCON;

namespace {

/** SysTick registers (ARMv6-M). */
struct SysTick {
    uint32_t volatile CSR;
    uint32_t volatile RVR;
    uint32_t volatile CVR;
};
SysTick &systick() { return *reinterpret_cast<SysTick *>(0xE000E010); }
constexpr uint16_t sysTickException = 15;
constexpr uint32_t coreClock = 60000000;    // FRO, see startup.cpp

// Time stamps written by the DMA: FTM0 CNT, read as 32-bit words
constexpr uint32_t noStamp = 0xFFFFFFFF;    // CNT has 16 bits only
uint32_t volatile dummyStamp;
uint32_t volatile firstStamp;
uint32_t volatile lastStamp;

// FTM0 CNT, the source of all transfers (FTM0 at 0x50009000, see LPC865.hpp)
constexpr uint32_t ftm0Cnt = 0x50009000 + offsetof(lpc8::FTM::FTM, CNT);

/** XFERCFG: valid, reload, 32-bit words, no address increment. */
constexpr uint32_t xfercfg(unsigned count, bool intA) {
    return 0x01u | 0x02u | (intA ? 0x10u : 0u) | 2u << 8 | uint32_t(count - 1) << 16;
}

/** Reload descriptor in flash: the layout of Dma::Descriptor, with pointers
 * where addresses of objects are needed, so that it is constant initialized. */
struct FlashDesc {
    uint32_t xfer;
    uint32_t src;
    uint32_t volatile *dst;
    FlashDesc const *link;
};
static_assert(sizeof(FlashDesc) == sizeof(lpc865::Dma::Descriptor));

extern FlashDesc const loopDesc;
alignas(16) constinit FlashDesc const loopDesc = { xfercfg(1024, true), ftm0Cnt, &lastStamp, &loopDesc };
alignas(16) constinit FlashDesc const firstDesc = { xfercfg(1, false), ftm0Cnt, &firstStamp, &loopDesc };

} // namespace

void RclkMeter::setClkout(bool ext, uint8_t div) {
    auto &sc = *syscon_.registers;
    sc.CLKOUTSEL = CLKOUTSEL{ .SEL = ext ? CLKOUTSEL_::EXT_CLK : CLKOUTSEL_::SYS_PLL };
    sc.CLKOUTDIV = CLKOUTDIV{ .DIV = div };
}

void RclkMeter::start(uint8_t gate) {
    arm::IrqLock lock;
    if (state_ != idle)
        return;
    gate_ = gate ? gate : 1;
    status_ = BUSY;
    ticks_ = 0;
    startPhase(probe, 255, 1);
    auto &st = systick();
    st.RVR = coreClock / tickRate - 1;
    st.CVR = 0;
    st.CSR = 0x07;          // core clock, interrupt, enable
}

/** Set the divider now, and run from the next tick on (after a possible
 * glitch of the divider change) for the given number of ticks. */
void RclkMeter::startPhase(State s, uint8_t div, unsigned ticks) {
    arm::IrqLock lock;
    div_ = div;
    setClkout(true, div_);
    done_ = false;
    startAt_ = uint16_t(ticks_ + 1);
    stopAt_ = uint16_t(startAt_ + ticks);
    state_ = s;
}

void RclkMeter::startRun() {
    dummyStamp = noStamp;
    firstStamp = noStamp;
    lastStamp = noStamp;
    reloads_ = 0;
    // The trigger follows CLKOUT (pin interrupt in high level mode) before
    // the DMA channel is enabled, with no stale status from an earlier run.
    // So the only spurious trigger is at enabling the channel while CLKOUT
    // is high, and it goes to the dummy word.
    pint_.disable(irq_);
    pint_.clear(irq_);
    pint_.enable(irq_, 5);
    // No time stamp can precede this count
    startCnt_ = ftm_.getCount();
    refTicks0_ = phase_.refTotalTicks();
    refBlocks0_ = phase_.refTotalBlocks();
    lpc865::Dma::Descriptor first{ xfercfg(1, false), ftm0Cnt,
        uint32_t(reinterpret_cast<uintptr_t>(&dummyStamp)),
        uint32_t(reinterpret_cast<uintptr_t>(&firstDesc)) };
    dma_.startTriggered(dmaChan, first, { .pol = 1, .level = 0, .burst = 1, .burstpower = 0 }, true);
}

void RclkMeter::stopRun() {
    dma_.disable(dmaChan);
    pint_.disable(irq_);
    pint_.clear(irq_);
    stopCnt_ = ftm_.getCount();
    refTicks1_ = phase_.refTotalTicks();
    refBlocks1_ = phase_.refTotalBlocks();
    remaining_ = uint16_t(dma_.remaining(dmaChan));
    done_ = true;
}

void RclkMeter::dmaDone(unsigned) {
    reloads_ = reloads_ + 1;
}

void RclkMeter::tick() {
    uint16_t t = uint16_t(ticks_ + 1);
    ticks_ = t;
    if (state_ != idle && !done_) {
        if (t == startAt_)
            startRun();
        else if (t == stopAt_)
            stopRun();
    }
    post();
}

RclkMeter::Run RclkMeter::evaluate() {
    dma_.stop(dmaChan);
    if (firstStamp == noStamp || lastStamp == noStamp)
        return { 0, 0 };
    // Transfers of the counting descriptor: whole reloads plus the current one.
    // Pending reload interrupts have been served before this thread code runs.
    uint32_t edges = reloads_ * 1024 + (1024 - remaining_);
    // Duration of the run, in FTM0 counts: known coarsely from the ticks
    // (FTM0 runs at the core clock divided by 8), which resolves the wraps.
    uint32_t coarse = uint32_t(stopAt_ - startAt_) * (ftmRate / tickRate);
    uint16_t r = uint16_t(stopCnt_ - startCnt_);
    uint32_t wraps = (coarse - r + 0x8000) / 0x10000;
    uint32_t total = r + wraps * 0x10000;
    uint16_t a = uint16_t(firstStamp - startCnt_);  // start to first edge
    uint16_t b = uint16_t(stopCnt_ - lastStamp);    // last edge to stop
    return { edges, total - a - b };
}

void RclkMeter::finish(uint8_t status) {
    arm::IrqLock lock;
    systick().CSR = 0;
    pint_.disable(irq_);
    dma_.stop(dmaChan);
    setClkout(false, restDiv);
    state_ = idle;
    status_ = status;
}

void RclkMeter::act() {
    if (state_ == idle || !done_)
        return;
    Run run = evaluate();
    switch (state_) {
    case idle:
        return;
    case probe:
        if (run.edges < 4) {
            startPhase(probeSlow, 1, 10);
            return;
        }
        [[fallthrough]];
    case probeSlow: {
        if (run.edges == 0) {
            finish(NOSIGNAL);
            return;
        }
        // RCLK frequency, coarse: edges over the time between them
        uint32_t rate = uint32_t(uint64_t(run.edges) * div_ * ftmRate / run.ticks);
        if (rate < 300) {
            finish(TOOSLOW);
            return;
        }
        uint32_t div = (rate + targetRate - 1) / targetRate;
        startPhase(gate, uint8_t(div > 255 ? 255 : div), gate_);
        return;
    }
    case gate:
        if (run.edges == 0) {
            finish(NOSIGNAL);
            return;
        }
        result_.cycles = run.edges * div_;
        result_.ticks = run.ticks;
        result_.div = div_;
        {
            uint32_t blocks = refBlocks1_ - refBlocks0_;
            result_.refTicks = blocks ? refTicks1_ - refTicks0_ : 0;
            result_.refBlocks = uint16_t(blocks > 0xFFFF ? 0 : blocks);
        }
        finish(VALID);
        return;
    }
}

RclkMeter::RclkMeter(lpc8::SYSCON::Intgr const &syscon, lpc8::INPUTMUX::Intgr const &inputmux,
                     lpc865::Pint &pint, unsigned irq, lpc865::Dma &dma, lpc865::Ftm &ftm, PhaseMeter &phase)
    : tickIsr_{*this}
    , syscon_{syscon}
    , pint_{pint}
    , dma_{dma}
    , ftm_{ftm}
    , phase_{phase}
    , irq_{irq}
    , state_{idle}
    , status_{0}
    , gate_{100}
    , div_{restDiv}
    , done_{false}
    , ticks_{0}
    , startAt_{0}
    , stopAt_{0}
    , startCnt_{0}
    , stopCnt_{0}
    , remaining_{0}
    , reloads_{0}
    , refTicks0_{0}
    , refTicks1_{0}
    , refBlocks0_{0}
    , refBlocks1_{0}
    , result_{}
{
    syscon_.registers->PINTSEL[irq] = PINTSEL{ .INTPIN = clkoutPin };
    // DMA trigger of the channel: GPIO_INT4 + n (only PINT 4..7 can trigger)
    inputmux.registers->DMA_ITRIG_INMUX[dmaChan] = lpc8::INPUTMUX::DMA_ITRIG_INMUX{ .INP = uint32_t(irq - 4) };
    dma_.attach(dmaChan, this);
    tickIsr_.insert(sysTickException);
}

/** @}*/
