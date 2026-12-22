/** @file
 * support for the LPC8 FTM block.
 * @addtogroup LPC865_ftm
 * @ingroup LPC865
 * @{
 */
module;
#include <bit>
#include <cstdint>
#include "hwreg.hpp"
module ftm_drv;
import lpc8.FTM;

#define FIELDMASK(t, f) []() constexpr { t r{}; r.f -= 1; return std::bit_cast<hwreg::HwReg<t>::Native>(r); }()

using namespace lpc8::FTM;

uint16_t lpc865::Ftm::getCount() {
    auto &hw = *in_.registers;
    return hw.CNT.get().COUNT;
}

void lpc865::Ftm::setMatch(unsigned ch, uint16_t value) {
    auto &hw = *in_.registers;
    hw.C[ch].V = { .VAL = value };
}

uint16_t lpc865::Ftm::getCapture(unsigned ch) {
    auto &hw = *in_.registers;
    return hw.C[ch].V.get().VAL;
}

void lpc865::Ftm::setHandlers(Handler *overflow, Handler *reload) {
    auto &hw = *in_.registers;
    overflow_ = overflow;
    reload_ = reload;
    auto sc = hw.SC.get();
    sc.TOIE = overflow != nullptr;
    sc.RIE = reload != nullptr;
    hw.SC = sc;
}

void lpc865::Ftm::setClient(Client *client) {
    auto &hw = *in_.registers;
    client_ = client;
    auto sc = hw.SC.get();
    sc.TOIE = client != nullptr || overflow_ != nullptr;
    hw.SC = sc;
}

void lpc865::Ftm::startCompare(unsigned ch, uint16_t value, CompareClient &client) {
    auto &hw = *in_.registers;
    compare_ = &client;
    compareCh_ = uint8_t(ch);
    // Output compare without SYNCEN: the value takes effect at the next count
    hw.C[ch].V = { .VAL = value };
    auto csc = hw.C[ch].SC.get();
    csc.CHF = 0;                // from an earlier wrap of the counter
    csc.CHIE = 1;
    hw.C[ch].SC = csc;
}

void lpc865::Ftm::sync() {
    auto &hw = *in_.registers;
    hw.SYNC = SYNC{ .CNTMAX = 1, .SWSYNC = 1 };
}

void lpc865::Ftm::setModulusDelta(int16_t delta) {
    auto &hw = *in_.registers;
    hw.MOD = uint16_t(mod_ + delta);
}

lpc865::Ftm::Ftm(Intgr const &in, Exception ex, Parameters const &par)
    : mod_{par.mod}
    , in_{in}
    , overflow_{nullptr}
    , reload_{nullptr}
    , client_{nullptr}
    , compare_{nullptr}
    , compareCh_{0}
{
    static constexpr C_SC cscTbl[] = {
        { .ELSA = 0, .ELSB = 0, .MSA = 0, .MSB = 0 },   // off
        { .ELSA = 1, .ELSB = 0, .MSA = 0, .MSB = 0 },   // capturePos
        { .ELSA = 0, .ELSB = 1, .MSA = 0, .MSB = 0 },   // captureNeg
        { .ELSA = 1, .ELSB = 1, .MSA = 0, .MSB = 0 },   // captureBoth
        { .ELSA = 0, .ELSB = 1, .MSA = 1, .MSB = 0 },   // pwmCombine
        { .ELSA = 1, .ELSB = 0, .MSA = 1, .MSB = 0 },   // compareToggle
        { .ELSA = 0, .ELSB = 1, .MSA = 0, .MSB = 1 },   // pwmPos
        { .ELSA = 1, .ELSB = 1, .MSA = 0, .MSB = 1 },   // pwmNeg
        { .ELSA = 0, .ELSB = 0, .MSA = 1, .MSB = 0 },   // compare
    };

    auto &hw = *in_.registers;
    hw.MODE = MODE{ .WPDIS=WPDIS_disabled };
    hw.MOD = mod_;
    hw.HCR = par.hcyc;
    hw.PWMLOAD = PWMLOAD{ .HCSEL = par.hcyc != 0 };
    SC sc{ .PS=par.ps, .CLKS=par.clks, .CPWMS=par.updn };
    uint32_t oinit{};
    uint32_t pol{};
    uint32_t comb{};
    uint32_t pwmen{};
    auto oiMask = FIELDMASK(OUTINIT, CH0OI);
    auto polMask = FIELDMASK(POL, POL0);
    auto pwmenMask = FIELDMASK(SC, PWMEN0);
    auto combineMask = FIELDMASK(COMBINE, COMBINE0);
    auto compMask = FIELDMASK(COMBINE, COMP0);
    for (unsigned i = 0; i <= in_.max_channel; ++i, oiMask<<=1, polMask<<=1, pwmenMask<<=1, combineMask<<=1, compMask<<=1) {
        auto ch = par.ch[i];
        auto csc = cscTbl[ch.mode];
        csc.TRIGMODE = ch.trig;
        csc.CHIE = ch.intr;
        hw.C[i].SC = csc;
        hw.C[i].V = 0xFFFF;
        oinit |= ch.inv ? oiMask : 0;
        pol |= ch.inv ? polMask : 0;
        pwmen |= ch.mode >= pwmCombine && ch.mode != compare ? pwmenMask : 0;
        if ((i & 1) == 0 && ch.mode == pwmCombine) {
            comb |= combineMask;
            comb |= compMask;
        }
    }
    if (par.sync) {
        // CnV synchronization for all channel pairs (UM11607 24.8.12.6): enhanced
        // PWM synchronization, by software trigger, loading at the counter maximum
        comb |= std::bit_cast<uint32_t>(COMBINE{ .SYNCEN0 = 1, .SYNCEN1 = 1, .SYNCEN2 = 1 });
        hw.SYNCONF = SYNCONF{ .SYNCMODE = 1, .SWWRBUF = 1 };
        hw.SYNC = SYNC{ .CNTMAX = 1 };
    }
    hw.COMBINE = comb;
    hw.SC = std::bit_cast<uint32_t>(sc) | pwmen;
    hw.OUTINIT = oinit;
    hw.POL = pol;
    hw.MODE = MODE{ .FTMEN = 1, .INIT=1, .WPDIS=WPDIS_disabled };
    insert(ex);
}

void lpc865::Ftm::isr() {
    auto &hw = *in_.registers;
    if (compare_) {
        auto csc = hw.C[compareCh_].SC.get();
        if (csc.CHIE && csc.CHF) {
            csc.CHF = 0;
            csc.CHIE = 0;
            hw.C[compareCh_].SC = csc;
            compare_->compareMatch();
        }
    }
    auto sc = hw.SC.get();
    if ((overflow_ || client_) && sc.TOF) {
        sc.TOF = 0;
        hw.SC = sc;             // clear TOF first: the client may take a while
        if (client_)
            client_->overflow();
        if (overflow_)
            overflow_->post();
    }
    if (reload_ && sc.RF) {
        sc.RF = 0;
        reload_->post();
    }
    hw.SC = sc;
}

/** @}*/
