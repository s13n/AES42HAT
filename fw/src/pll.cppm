/** @file
 * AES42 mode 2 synchronization (AES42-2019, annex C).
 *
 * @addtogroup AES42HAT_pll
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
export module pll;
import phase;
import remote;

/** Receiver side of the mode 2 PLL: phase frequency comparator and loop
 * controller, per channel, sending direct command 3.
 *
 * Every `interval` remote control bit periods (default 72 T = 96 ms, i.e.
 * every third command), RemoteControl calls syncDue(), which ends the phase
 * measurement window. When PhaseMeter has evaluated it, measured() runs the
 * comparator and the controller of every enabled channel, and queues the
 * synchronization word with RemoteControl, which sends it next.
 *
 * Phase frequency comparator (zero degree): the phase is taken in periods of
 * the wordclock at the base rate (44.1/48 kHz; at 2x and 4x rates the
 * measured phase is divided by 2 or 4, as the note in AES42 C.2.3 asks). Only
 * the phase within a frame counts, the block start is not aligned. The
 * comparator state follows the measured phase changes (unwrapped with the
 * block phase, so even large frequency offsets are tracked), and is linear
 * within +/-1 period (+/-2 pi). Beyond, it behaves like a tri-state phase
 * frequency detector: it stays on the same side, at the phase modulo one
 * period, so it averages to about +/-1/2 period while the frequencies differ.
 *
 * Loop controller (AES42 figure C.2, without the averaging filter, whose
 * job the measurement window does): the input x in LSB of the 13-bit word
 * (1/4096 period, +/-2 pi = +/-4096), B = Kp x + D(s) x with
 * D(s) = Kd s / (1 + s Kd / Dmax), and the output B (1 + Ki / s) (series, as
 * in the figure) or B + Ki / s x (parallel, as the table in C.2.3 reads).
 * Defaults Kp = 1, Ki = 1/s, Kd = 1 s, Dmax = 8 reproduce figure C.2. Both
 * D and the integrator are discretized with the bilinear transform at the
 * interval; the integrator stops while the word is at its limit.
 *
 * The 13-bit word, centred on 0x1000, goes out as direct command 3: the upper
 * 8 bits as data byte, the lower 5 bits in the extended address bits 7..3 of
 * the command byte (AES42 A.1.2). The positive VCO tuning slope (C.2.2) means
 * that a receiver lagging behind (positive phase) needs a larger word.
 */
export class Pll : public PhaseMeter::Listener, public RemoteControl::SyncClient {
public:
    static constexpr unsigned channels = 4;
    static constexpr uint16_t center = 0x1000;
    static constexpr uint16_t wordMax = 0x1FFF;

    static constexpr uint8_t defaultInterval = 72;  //!< Bit periods between synchronization words
    /** Parameters of a channel, in the units of the board control registers. */
    struct Params {
        uint8_t ctrl = 0;           //!< CTRL_ bits
        uint16_t kp = 0x0100;       //!< Proportional gain, Q8.8
        uint16_t ki = 0x0100;       //!< Integral gain in 1/s, Q8.8
        uint16_t kd = 0x0100;       //!< Differential constant in s, Q8.8
        uint8_t dmax = 8;           //!< Maximum differential gain, 1..255
        int16_t offset = 0;         //!< Target phase in 1/65536 period
    };
    static constexpr uint8_t CTRL_PARALLEL = 0x01;  //!< Parallel instead of series structure
    static constexpr uint8_t CTRL_8BIT = 0x02;      //!< Send 8-bit words (lower 5 bits 0)
    static constexpr uint8_t minInterval = 24;      //!< One frame of 16 bits plus break

    /** Status of a channel, in the units of the board control registers. */
    struct Status {
        uint16_t word;              //!< Last word sent (13 bits)
        int16_t error;              //!< Comparator output, 1/4096 period
    };

    /** Set the bit periods between synchronization words (all channels),
     * at least minInterval. */
    void setInterval(uint8_t interval);
    uint8_t interval() const { return interval_; }
    /** Set the parameters of channel ch; Dmax is at least 1. */
    void setParams(unsigned ch, Params const &p);
    Params params(unsigned ch) const { return ch < channels ? params_[ch] : Params{}; }

    /** Enable or disable the PLL of channel ch. Enabling starts from the
     * centre word. Interrupt or thread context. */
    void setEnabled(unsigned ch, bool on);

    Status status(unsigned ch) const;
    uint8_t count() const { return count_; }    //!< Words computed (all channels), modulo 256

    void syncDue() override;
    void measured() override;

    Pll(PhaseMeter &phase, RemoteControl &remote);

private:
    struct Chan {
        bool enabled;
        bool started;               //!< Comparator initialized
        int32_t prev;               //!< Previous measured phase, 1/65536 frame
        float e;                    //!< Comparator state, periods
        float x, d, b, integ;       //!< Controller state (previous values)
        uint16_t word;
        int16_t error;
    };
    void update(Chan &c, unsigned ch, int32_t phase, unsigned factor);
    void apply();

    /** Controller coefficients of a channel, from its Params. */
    struct Coef {
        float kp, ki, kd, tau;
    };
    PhaseMeter &phase_;
    RemoteControl &remote_;
    uint8_t interval_ = defaultInterval;
    float ts_ = 0;                  //!< Interval in s
    Params params_[channels] = {};
    Coef coef_[channels] = {};
    Chan chan_[channels] = {};
    uint8_t volatile count_ = 0;
    bool volatile closed_ = false;  //!< The current window was closed by syncDue()
    bool active_ = false;           //!< Any channel enabled
    unsigned factor_ = 0;           //!< Rate factor the comparators were started with
};

//!@}
