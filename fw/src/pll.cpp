/** @file
 * AES42 mode 2 synchronization (AES42-2019, annex C).
 * @addtogroup AES42HAT_pll
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
module pll;
import nvic_drv;

namespace {

constexpr int32_t unit = 65536;                 // phase units per frame
constexpr int32_t block = 192 * unit;           // phase units per block
constexpr float lsbPerPeriod = 4096.0f;         // 13-bit word: +/-2 pi = +/-4096
constexpr uint8_t directCommand3 = 0x04;

int32_t roundInt(float v) {
    return v >= 0 ? int32_t(v + 0.5f) : int32_t(v - 0.5f);
}

} // namespace

void Pll::setInterval(uint8_t interval) {
    arm::IrqLock lock;
    interval_ = interval < minInterval ? minInterval : interval;
    apply();
}

void Pll::setParams(unsigned ch, Params const &p) {
    if (ch >= channels)
        return;
    Params q = p;
    if (q.dmax == 0)
        q.dmax = 1;
    float kd = q.kd / 256.0f;
    Coef k{ q.kp / 256.0f, q.ki / 256.0f, kd, kd / q.dmax };
    arm::IrqLock lock;
    params_[ch] = q;
    coef_[ch] = k;
}

void Pll::apply() {
    ts_ = interval_ * RemoteControl::bitPeriod;
    remote_.setSyncClient(active_ ? this : nullptr, interval_);
    phase_.setAutoClose(!active_);
}

void Pll::setEnabled(unsigned ch, bool on) {
    if (ch >= channels)
        return;
    arm::IrqLock lock;
    auto &c = chan_[ch];
    if (c.enabled == on)
        return;
    c = {};
    c.enabled = on;
    c.word = center;
    bool any = false;
    for (auto const &x : chan_)
        any = any || x.enabled;
    if (any != active_) {
        active_ = any;
        closed_ = false;
        apply();
    }
}

Pll::Status Pll::status(unsigned ch) const {
    if (ch >= channels)
        return {};
    arm::IrqLock lock;
    return { chan_[ch].word, chan_[ch].error };
}

void Pll::syncDue() {
    closed_ = true;
    phase_.close();
}

void Pll::measured() {
    {
        arm::IrqLock lock;
        if (!closed_)
            return;             // a window that ended by itself
        closed_ = false;
    }
    unsigned factor = phase_.rateFactor();
    if (factor == 0)
        return;
    if (factor != factor_) {    // other sampling rate: start afresh
        factor_ = factor;
        for (auto &c : chan_)
            c.started = false;
    }
    for (unsigned ch = 0; ch < channels; ++ch) {
        if (!chan_[ch].enabled)
            continue;
        int32_t ph = phase_.phase(ch);
        if (ph == PhaseMeter::invalidPhase)
            continue;           // no signal: the microphone keeps its last word
        update(chan_[ch], ch, ph, factor);
    }
    count_ = count_ + 1;
}

void Pll::update(Chan &c, unsigned ch, int32_t ph, unsigned factor) {
    Params p;
    Coef k;
    float ts;
    {
        arm::IrqLock lock;
        p = params_[ch];
        k = coef_[ch];
        ts = ts_;
    }
    float kp = k.kp, ki = k.ki, kd = k.kd, tau = k.tau;

    // Phase within a base rate period, relative to the target: 0..1
    int32_t t = ph / int32_t(factor) - p.offset;
    float phi = float(((t % unit) + unit) % unit) / unit;

    // Phase frequency comparator
    if (!c.started) {
        c.e = phi >= 0.5f ? phi - 1.0f : phi;
        c.x = c.e * lsbPerPeriod;
        c.d = c.b = c.integ = 0;
        c.started = true;
    } else {
        int32_t dlt = ph - c.prev;
        while (dlt >= block / 2)
            dlt -= block;
        while (dlt < -block / 2)
            dlt += block;
        c.e += float(dlt) / (float(unit) * factor);
        c.e = float(roundInt(c.e - phi)) + phi;      // stay congruent with the measurement
        if (c.e >= 1.0f)
            c.e = phi;
        else if (c.e <= -1.0f)
            c.e = phi > 0 ? phi - 1.0f : 0.0f;
    }
    c.prev = ph;

    // Loop controller
    float x = c.e * lsbPerPeriod;
    float d = 0;
    if (kd > 0) {
        float k = 2 * tau / ts;
        d = ((k - 1) * c.d + 2 * kd / ts * (x - c.x)) / (1 + k);
    }
    float b = kp * x + d;
    bool parallel = p.ctrl & CTRL_PARALLEL;
    float integ = c.integ + ki * ts / 2 * (parallel ? x + c.x : b + c.b);
    float w = center + b + integ;
    if (w < 0 || w > wordMax) {
        integ = c.integ;        // anti-windup: hold the integrator at the limit
        w = center + b + integ;
        w = w < 0 ? 0 : w > wordMax ? wordMax : w;
    }
    c.x = x;
    c.d = d;
    c.b = b;
    c.integ = integ;

    uint16_t word = uint16_t(roundInt(w));
    if (p.ctrl & CTRL_8BIT)
        word = word >= wordMax - 15 ? wordMax & ~0x1F : (word + 16) & ~0x1F;
    float err = x > 32767 ? 32767 : x < -32767 ? -32767 : x;
    {
        arm::IrqLock lock;
        c.word = word;
        c.error = int16_t(roundInt(err));
    }
    remote_.sync(ch, uint8_t(directCommand3 | (word & 0x1F) << 3), uint8_t(word >> 5));
}

Pll::Pll(PhaseMeter &phase, RemoteControl &remote)
    : phase_{phase}
    , remote_{remote}
{
    phase_.addListener(this);
    for (unsigned ch = 0; ch < channels; ++ch)
        setParams(ch, {});
    apply();
}

/** @}*/
