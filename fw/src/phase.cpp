/** @file
 * Phase and frequency measurement of the received signals.
 * @addtogroup AES42HAT_phase
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
module phase;
import nvic_drv;

namespace {

constexpr int32_t framesPerBlock = 192;

// Calibration, in units of 1/65536 frame, subtracted from the measured phase
// so that 0 means the received preambles coincide with the transmitted ones
// (see "Phase detection" in the Readme):
// - The DIT starts its block 1.5 frames after the rising BLS edge
//   (SRC4392 data sheet, figure 66; measured 1.504 frames).
// - INT (RBTI) follows the received block start by 0.099 frame (2.06 us at
//   48 kHz; only measured at 48 kHz, assumed to scale with the frame).
constexpr int64_t blockStartDelay = 3 * PhaseMeter::phaseUnit / 2;
constexpr int64_t rbtiDelay = 6488;

// Captures at least this far after the latest BLS capture, modulo the FTM's
// 16 bits, are taken for earlier ones: above a block at 32 kHz (45000 counts)
constexpr int32_t beforeRef = 0xD000;

constexpr uint32_t maxGap = 8;      // Blocks bridged after a pause of the interrupt

int16_t saturate(int64_t v) {
    return v > INT16_MAX ? INT16_MAX : v <= INT16_MIN ? INT16_MIN + 1 : int16_t(v);
}

} // namespace

int32_t PhaseMeter::reduce(int32_t d) const {
    int32_t p = refPeriod_;
    while (2 * d >= p)
        d -= p;
    while (2 * d < -p)
        d += p;
    return d;
}

void PhaseMeter::reference(uint16_t ts) {
    if (refHave_) {
        uint16_t p = ts - refLast_;
        refPeriod_ = p;
        refTicks_ += p;
        ++refBlocks_;
        refTotalTicks_ = refTotalTicks_ + p;
        refTotalBlocks_ = refTotalBlocks_ + 1;
    }
    refLast_ = ts;
    refHave_ = true;
    if (refBlocks_ >= limit_) {
        arm::IrqLock lock;
        closeLocked();
    }
}

void PhaseMeter::close() {
    arm::IrqLock lock;
    closeLocked();
}

void PhaseMeter::closeLocked() {
    if (refBlocks_ == 0)
        return;
    for (unsigned i = 0; i < channels; ++i) {
        done_[i] = chan_[i].acc;
        chan_[i].acc = {};
    }
    doneRefTicks_ = refTicks_;
    doneRefBlocks_ = refBlocks_;
    refTicks_ = 0;
    refBlocks_ = 0;
    post();
}

void PhaseMeter::block(unsigned ch, uint16_t ts, uint16_t ref, bool paused) {
    int32_t p = refPeriod_;
    if (ch >= channels || p == 0)
        return;
    arm::IrqLock lock;
    auto &c = chan_[ch];

    // Phase, unwrapped against the previous sample of this window
    int32_t d = reduce(int16_t(ts - ref));
    if (c.acc.phaseCount != 0)
        d = c.prev + reduce(d - c.prev);
    c.prev = d;
    c.acc.phaseSum += d;
    ++c.acc.phaseCount;

    // Block period; a missed interrupt covers several blocks, a gap of more
    // than two blocks restarts the period measurement, as it may be another
    // rate. A pause of the interrupt is bridged: left out, the drift of the FTM
    // clock wouldn't cancel. The FTM wraps after 8.7 ms, less than such a gap,
    // so the capture is extended by the running total of the reference periods.
    // It lies up to a period after the latest BLS capture, or a little before
    // it if BLS came while the block was read.
    int32_t since = uint16_t(ts - refLast_);
    if (since >= beforeRef)
        since -= 0x10000;
    uint32_t const time = refTotalTicks_ + since;
    if (c.haveLast) {
        uint32_t diff = time - c.lastTime;
        uint32_t n = (diff + p / 2) / p;
        if (n >= 1 && n <= (paused ? maxGap : 2)) {
            c.acc.rxTicks += diff;
            c.acc.rxBlocks += n;
        }
    }
    c.lastTime = time;
    c.haveLast = true;
}

void PhaseMeter::act() {
    Acc acc[channels];
    uint32_t refTicks;
    uint16_t refBlocks;
    {
        arm::IrqLock lock;
        for (unsigned i = 0; i < channels; ++i)
            acc[i] = done_[i];
        refTicks = doneRefTicks_;
        refBlocks = doneRefBlocks_;
    }
    if (refBlocks == 0 || refTicks == 0)
        return;

    // Sampling rate family from the mean block period: base rate (32..48 kHz)
    // above ~55 kHz equivalent, i.e. block periods over 192 / 55 kHz
    constexpr uint32_t ftmClock = 7500000;
    uint32_t period = refTicks / refBlocks;
    rateFactor_ = period > 192 * ftmClock / 55000 ? 1 : period > 192 * ftmClock / 110000 ? 2 : 4;

    for (unsigned i = 0; i < channels; ++i) {
        auto const &a = acc[i];
        if (a.phaseCount < minBlocks) {
            result_[i].phase = invalidPhase;
            result_[i].freq = invalid;
            continue;
        }
        // Mean phase in frames: sum / count / (refTicks / refBlocks) * 192
        int64_t num = int64_t(a.phaseSum) * refBlocks * framesPerBlock * phaseUnit;
        int64_t den = int64_t(a.phaseCount) * refTicks;
        int64_t ph = (num >= 0 ? num + den / 2 : num - den / 2) / den;
        ph -= blockStartDelay + rbtiDelay;
        constexpr int64_t half = framesPerBlock * phaseUnit / 2;
        while (ph >= half)
            ph -= 2 * half;
        while (ph < -half)
            ph += 2 * half;
        result_[i].phase = int32_t(ph);

        // Frequency deviation: mean reference period / mean receiver period - 1
        if (a.rxBlocks == 0 || a.rxTicks == 0) {
            result_[i].freq = invalid;
            continue;
        }
        constexpr int64_t scale = 100000000;    // 0.01 ppm
        int64_t rnum = int64_t(refTicks) * a.rxBlocks * scale;
        int64_t rden = int64_t(a.rxTicks) * refBlocks;
        result_[i].freq = saturate((rnum + rden / 2) / rden - scale);
    }
    ++count_;
    for (auto *l : listeners_)
        if (l)
            l->measured();
}

void PhaseMeter::addListener(Listener *l) {
    for (auto &slot : listeners_)
        if (!slot) {
            slot = l;
            return;
        }
}

PhaseMeter::PhaseMeter()
    : chan_{}
    , done_{}
    , refTicks_{0}
    , refTotalTicks_{0}
    , refTotalBlocks_{0}
    , doneRefTicks_{0}
    , refBlocks_{0}
    , doneRefBlocks_{0}
    , refLast_{0}
    , refPeriod_{0}
    , refHave_{false}
    , count_{0}
{
    for (auto &r : result_) {
        r.phase = invalidPhase;
        r.freq = invalid;
    }
}

/** @}*/
