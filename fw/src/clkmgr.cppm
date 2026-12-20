/** @file
 * AES42HAT clock management.
 *
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
export module clkmgr;
import handler;
import nvic_drv;
import pint_drv;
import ftm_drv;
import phase;
import channel;
import srcbus;

/** Clock Manager.
 *
 * The clock manager gets called for each transmit block, so it works
 * synchronous with the audio clock on the transmit side, which is also the
 * Raspberry Pi side audio clock. The interrupt source is the BLS signal, as a
 * pin interrupt: the SRC4392 of channel A generates it (BLS output), the
 * others take it as input.
 *
 * An earlier plan clocked FTM0 from the bit clock and generated BLS with it,
 * so that all SRC4392 could take BLS as input. FTM0 runs from the system clock
 * instead, asynchronous to the audio clocks: with a synchronous counter, a
 * locked mode 2 PLL would see the same capture value every time, so the
 * quantization (one bit clock, 326 ns at 48 kHz) couldn't be averaged out.
 * The asynchronous counter dithers it (see PhaseMeter).
 *
 * Each BLS pulse requests the transmit block sequence for all four channels,
 * and passes the BLS capture of FTM0 (reference channel) to the phase meter.
 */
export class Clkmgr : public arm::Interrupt {
public:
    void isr() override;

    Clkmgr(lpc865::Pint &pint, SrcBus &bus, uint8_t irq, lpc865::Ftm &ftm, uint8_t refCh, PhaseMeter &phase);

private:
    uint8_t irq_;
    uint8_t refCh_;
    lpc865::Pint &pint_;
    SrcBus &bus_;
    lpc865::Ftm &ftm_;
    PhaseMeter &phase_;
};


export class ChannelManagement : public Handler {
public:
    explicit ChannelManagement(Channel *channels)
        : channels_{channels}
    {}

    void act() override;

private:
    Channel *channels_;
};


//!@}
