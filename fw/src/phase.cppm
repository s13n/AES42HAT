/** @file
 * Phase and frequency measurement of the received signals.
 *
 * @addtogroup AES42HAT_phase
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
export module phase;
import handler;

/** Phase and frequency of the four receivers relative to the transmit side.
 *
 * FTM0 runs freely from the system clock (7.5 MHz after the prescaler, i.e.
 * 133 ns per count, wrapping after 8.7 ms) and captures the block starts:
 * channel 0 the BLS signal (transmit block start, derived from the local
 * wordclock), channels 2..5 the INTx signals of the SRC4392, which signal the
 * receiver's buffer transfer once per received block. The FTM clock is
 * unrelated to the audio clocks, which dithers the quantization of the
 * captures; averaging gains resolution.
 *
 * reference() is called for every BLS pulse, block() for every received
 * block, both in interrupt context. The phase of a block is its capture minus
 * the latest BLS capture, reduced to +/- half a reference block. All phases of
 * a window are averaged; the averaging unwraps the samples against each
 * other, so a phase drifting across the wrap point is averaged correctly. The
 * frequency deviation is the ratio of the mean block periods of the receiver
 * and the reference over the window, so the inaccuracy of the FTM clock
 * cancels.
 *
 * A window ends with close(), which the mode 2 PLL calls whenever it sends a
 * synchronization word (direct command 3), so each word is based on all
 * blocks since the previous one. Without close(), a window ends after
 * `window` reference blocks; while the PLL closes the windows, setAutoClose()
 * raises that limit to `maxWindow`. When the thread has evaluated a window,
 * it notifies the listener.
 *
 * At the end of the window the sums are handed to the thread, which computes:
 * - the phase in units of 1/65536 frame, -96..+96 frames (half a block),
 * - the frequency deviation in units of 0.01 ppm, positive when the receiver
 *   runs faster than the reference, saturated at +/-327.67 ppm.
 * A channel without enough blocks in the window reads `invalid`.
 *
 * The phase includes the delays between the actual block starts and the
 * signals captured, which differ between transmitter (BLS) and receiver
 * (buffer transfer interrupt). The offset is constant, but still unknown.
 */
export class PhaseMeter : public Handler {
public:
    static constexpr unsigned channels = 4;
    static constexpr unsigned window = 64;          //!< Reference blocks per measurement, unless closed
    static constexpr unsigned maxWindow = 1024;     //!< Limit while windows are closed by close()
    static constexpr unsigned minBlocks = 4;        //!< Minimum received blocks for a valid phase
    static constexpr int32_t phaseUnit = 65536;     //!< Phase units per frame
    static constexpr int32_t invalidPhase = INT32_MIN;
    static constexpr int16_t invalid = INT16_MIN;   //!< No valid frequency

    /** BLS captured at ts (FTM0 count). Interrupt context. */
    void reference(uint16_t ts);

    /** Block of channel ch received; its capture is ts, the latest BLS capture
     * ref; paused: the interrupt was off since the previous one. Interrupt context. */
    void block(unsigned ch, uint16_t ts, uint16_t ref, bool paused);

    /** End the current window now. Interrupt or thread context. */
    void close();

    /** Whether a window ends by itself after `window` reference blocks. */
    void setAutoClose(bool on) { limit_ = on ? window : maxWindow; }

    /** Notified in thread context after each evaluated window. */
    class Listener {
    protected:
        ~Listener() =default;
    public:
        virtual void measured() =0;
    };
    static constexpr unsigned maxListeners = 2;
    /** Add a listener (at most maxListeners; further ones are ignored).
     * They are notified in the order added. */
    void addListener(Listener *l);

    /** Ratio of the reference sampling rate to its base rate (32, 44.1 or
     * 48 kHz): 1, 2 or 4; 0 while unknown. */
    unsigned rateFactor() const { return rateFactor_; }

    void act() override;

    /** Phase of channel ch in units of 1/65536 frame, or invalidPhase. */
    int32_t phase(unsigned ch) const { return ch < channels ? result_[ch].phase : invalidPhase; }

    /** Frequency deviation of channel ch in units of 0.01 ppm, or invalid. */
    int16_t frequency(unsigned ch) const { return ch < channels ? result_[ch].freq : invalid; }

    /** Number of completed measurements (windows evaluated). */
    uint32_t count() const { return count_; }
    /** Running totals of the reference (BLS) periods since reset: FTM counts
     * and blocks, both wrapping. Differences of two snapshots give the
     * reference period over an interval. Interrupt context or locked. */
    uint32_t refTotalTicks() const { return refTotalTicks_; }
    uint32_t refTotalBlocks() const { return refTotalBlocks_; }

    PhaseMeter();

private:
    struct Acc {                    //!< Per channel sums over a window
        int32_t phaseSum;           //!< Unwrapped phases, FTM counts
        uint16_t phaseCount;
        uint16_t rxBlocks;          //!< Blocks covered by rxTicks
        uint32_t rxTicks;           //!< Sum of block periods, FTM counts
    };
    struct Chan {                   //!< Per channel interrupt state
        Acc acc;
        int32_t prev;               //!< Previous unwrapped phase in this window
        uint32_t lastTime;          //!< Previous capture, extended to 32 bits
        bool haveLast;
    };
    struct Result {
        int32_t volatile phase;
        int16_t volatile freq;
    };

    int32_t reduce(int32_t d) const;
    void closeLocked();

    Chan chan_[channels];
    Acc done_[channels];            //!< Sums of the completed window, for act()
    uint32_t refTicks_, doneRefTicks_;
    uint16_t refBlocks_, doneRefBlocks_;
    uint16_t refLast_;
    uint32_t volatile refTotalTicks_;   //!< FTM counts of all reference blocks, wrapping
    uint32_t volatile refTotalBlocks_;  //!< Reference blocks counted, wrapping
    uint16_t volatile refPeriod_;   //!< Latest reference block period, 0: unknown
    bool refHave_;
    uint16_t volatile limit_ = window;
    uint8_t volatile rateFactor_ = 0;
    Listener *listeners_[maxListeners] = {};
    Result result_[channels];
    uint32_t count_;
};

//!@}
