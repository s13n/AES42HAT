/** @file
 * Frequency measurement of RCLK through CLKOUT.
 *
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
#include "hwreg.hpp"
export module rclkmeter;
import handler;
import nvic_drv;
import pint_drv;
import dma_drv;
import ftm_drv;
import phase;
import lpc8.SYSCON;
import lpc8.INPUTMUX;

/** Measures the frequency of RCLK on request of the host.
 *
 * The controller doesn't see RCLK directly. The host routes it to ACLK
 * (clock synthesizer AUX_OUT = CLK_IN), which arrives at CLKIN. For the
 * measurement, CLKOUT is switched from the system PLL to the external clock,
 * divided by CLKOUTDIV (1..255). Pin interrupt 5 on the CLKOUT pin (TP9,
 * PIO0_9), in level mode, triggers DMA channel 14 at every rising edge of
 * CLKOUT; each trigger copies the FTM0 counter to memory. So the DMA counts
 * the edges, and holds the time stamp of the first and the latest one, without
 * the CPU; interrupt latencies don't matter. Afterwards, CLKOUT is restored
 * to the system PLL divided by 10.
 *
 * Descriptor chain: the channel descriptor takes one transfer to a dummy
 * word (enabling the trigger may produce a spurious one), the next one
 * transfer to the first time stamp, the last one, linked to itself, 1024
 * transfers each to the latest time stamp, with an interrupt at each reload.
 * The edge count is the number of transfers of the last descriptor. The
 * reload descriptors are constant and live in flash.
 *
 * Runs start and stop in the SysTick interrupt (10 ms), so their duration is
 * known well enough to resolve the 16-bit FTM0 counter wraps. The first and
 * last edge must be less than one wrap (8.7 ms) from the start and stop of
 * the run, so the signal must be faster than about 300 Hz at CLKOUT.
 *
 * Sequence:
 * - Probe: one run of 10 ms with CLKOUTDIV = 255; with fewer than 4 edges,
 *   one of 100 ms with CLKOUTDIV = 1.
 * - Choose CLKOUTDIV for an edge rate of about 5 kHz (at most 255), then one
 *   run over the gate time.
 *
 * Results: RCLK cycles (edges times divider) and the FTM0 counts between the
 * first and the last edge. The FTM0 clock comes from the FRO (nominally
 * 7.5 MHz, +/-1 %). The transmit blocks (BLS, 192 frames) completed during
 * the run, with their FTM0 counts, relate it to the transmit frame rate.
 */
export class RclkMeter : public Handler, public lpc865::Dma::Client {
public:
    /** Status bits. */
    enum Status : uint8_t {
        BUSY = 0x80,        //!< Measurement in progress
        VALID = 0x40,       //!< Result of the last measurement valid
        NOSIGNAL = 0x20,    //!< No edges
        TOOSLOW = 0x10,     //!< Signal too slow to be measured
    };

    struct Result {
        uint32_t cycles;    //!< RCLK cycles counted
        uint32_t ticks;     //!< FTM0 counts over these cycles
        uint32_t refTicks;  //!< FTM0 counts over refBlocks transmit blocks
        uint16_t refBlocks; //!< 0: transmit block period unknown
        uint8_t div;        //!< CLKOUT divider used
    };

    /** Start a measurement, unless one is in progress.
     * @param gate Gate time in units of 10 ms (1..255; 0 counts as 1)
     */
    void start(uint8_t gate);

    uint8_t status() const { return status_; }
    Result const &result() const { return result_; }

    void act() override;
    void dmaDone(unsigned chan) override;

    RclkMeter(lpc8::SYSCON::Intgr const &syscon, lpc8::INPUTMUX::Intgr const &inputmux,
              lpc865::Pint &pint, unsigned irq, lpc865::Dma &dma, lpc865::Ftm &ftm, PhaseMeter &phase);

private:
    static constexpr unsigned clkoutPin = 9;    //!< PIO0_9, TP9
    static constexpr unsigned dmaChan = 14;     //!< DMA channel without peripheral request
    static constexpr uint8_t restDiv = 10;      //!< CLKOUTDIV outside measurements
    static constexpr uint32_t targetRate = 5000;    //!< Edges per second aimed at
    static constexpr uint32_t ftmRate = 7500000;    //!< Nominal FTM0 count rate
    static constexpr uint32_t tickRate = 100;       //!< SysTick interrupts per second

    enum State : uint8_t { idle, probe, probeSlow, gate };

    /** Outcome of one run. */
    struct Run {
        uint32_t edges;     //!< Edge intervals counted
        uint32_t ticks;     //!< FTM0 counts between first and last edge
    };

    void tick();            //!< SysTick interrupt
    void setClkout(bool ext, uint8_t div);
    void startPhase(State s, uint8_t div, unsigned ticks);
    void startRun();        //!< Interrupt context
    void stopRun();         //!< Interrupt context
    Run evaluate();         //!< After stopRun(), thread context
    void finish(uint8_t status);

    struct TickIsr : arm::Interrupt {
        RclkMeter &m;
        void isr() override { m.tick(); }
        explicit TickIsr(RclkMeter &m) : m{m} {}
    } tickIsr_;

    lpc8::SYSCON::Intgr const &syscon_;
    lpc865::Pint &pint_;
    lpc865::Dma &dma_;
    lpc865::Ftm &ftm_;
    PhaseMeter &phase_;
    unsigned irq_;
    State volatile state_;
    uint8_t volatile status_;
    uint8_t gate_;              //!< Gate time requested, 10 ms
    uint8_t div_;               //!< CLKOUTDIV in use
    bool volatile done_;        //!< Run stopped, to be evaluated
    uint16_t volatile ticks_;   //!< SysTick interrupts since the phase started
    uint16_t startAt_;          //!< Tick at which the run starts
    uint16_t stopAt_;           //!< Tick at which it stops
    uint16_t startCnt_;         //!< FTM0 count at the start of the run
    uint16_t stopCnt_;          //!< FTM0 count at its end
    uint16_t remaining_;        //!< DMA transfers remaining at the end
    uint32_t volatile reloads_; //!< Reloads of the counting descriptor
    uint32_t refTicks0_, refTicks1_;    //!< PhaseMeter reference totals at the start and end
    uint32_t refBlocks0_, refBlocks1_;
    Result result_;
};

//!@}
