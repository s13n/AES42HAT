/** @file
 * AES42HAT clock management.
 *
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
#include <span>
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
 * Each BLS pulse passes the BLS capture of FTM0 (reference channel) to the
 * phase meter, and requests the transmit block sequences for all four
 * channels, delayed by txDelay (compare channel of FTM0): the SRC4392 copy
 * their transmit buffers 1.3 to 1.7 frames after the rising BLS edge, i.e. up
 * to 54 us at 32 kHz, and they must not be written at that time.
 */
export class Clkmgr : public arm::Interrupt, public lpc865::Ftm::CompareClient {
public:
    void isr() override;
    void compareMatch() override;

    Clkmgr(lpc865::Pint &pint, SrcBus &bus, uint8_t irq, lpc865::Ftm &ftm, uint8_t refCh, uint8_t cmpCh, PhaseMeter &phase, std::span<Channel> chans);

private:
    static constexpr uint16_t txDelay = 525;    //!< 70 us in FTM0 counts (7.5 MHz)

    uint8_t irq_;
    uint8_t refCh_;
    uint8_t cmpCh_;
    lpc865::Pint &pint_;
    SrcBus &bus_;
    lpc865::Ftm &ftm_;
    PhaseMeter &phase_;
    std::span<Channel> chans_;  //!< Informed of every BLS (Channel::tick())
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
