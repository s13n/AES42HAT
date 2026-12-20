/** @file
 * AES42 mode 2 remote control (AES42-2019, annexes A and B).
 *
 * @addtogroup AES42HAT_remote
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
export module remote;
import ftm_drv;
import i2c_tgt_drv;

/** Mode 2 remote control pulse generation for the four channels.
 *
 * The remote control data modulate the phantom voltage: each bit of period T
 * starts at 10 V and ends with a 12 V pulse, of 7/8 T for a 1 and 1/8 T for a
 * 0 (standard mode, annex B). A block of command byte and data byte, MSB
 * first, takes 16 T, followed by a break of at least 8 T.
 *
 * FTM1 generates the pulses, one channel per MODx output, all channels with
 * the same bit period T = 1.333 ms (48 kHz / 64): 40000 counts of 30 MHz.
 * The channels run in edge-aligned PWM, low-true: the output is inactive
 * (10 V) from the start of the period until the match value CnV, active
 * (12 V) from there to the end. CnV = 5000 gives a 1, CnV = 35000 a 0, and a
 * CnV above the period keeps the output inactive (break).
 *
 * At the start of each period (counter overflow interrupt) the match values
 * for the next period are written and loaded by software synchronization at
 * the end of the current one, so the interrupt has a whole period of time.
 *
 * Commands are queued per channel. A channel transmits only while phantom
 * power is on in mode 2 (see setEnabled()).
 *
 * Host interface, provisional (I2C address 0x76): a write transfer starts with
 * the channel number (0..3), followed by pairs of command byte and data byte,
 * each queued as one block; an incomplete pair is ignored, as are blocks the
 * queue has no room for, or that arrive while the channel isn't enabled. A
 * read transfer returns for each channel the number of blocks not yet
 * completely sent.
 */
export class RemoteControl : public lpc865::Ftm::Client, public lpc865::I2cTarget::Callback {
public:
    static constexpr unsigned channels = 4;
    static constexpr uint8_t address = 0x76;

    /** Queue a block of command byte and data byte; false if not possible. */
    bool enqueue(unsigned ch, uint8_t cmd, uint8_t data);

    /** Enable or disable transmission; disabling discards queued blocks. */
    void setEnabled(unsigned ch, bool on);

    /** Number of blocks not yet completely sent. */
    unsigned pending(unsigned ch) const;

    /** True while the phantom voltage of channel ch is at its normal value
     * and settled: the current and the previous bit period carry no pulse.
     * As each bit period starts with at least 1/8 T (167 us) at the normal
     * value, a measurement started now is safe for that long. */
    bool quiet(unsigned ch) const { return ch < channels && tx_[ch].quiet >= 2; }

    void overflow() override;

    bool select(uint8_t) override;
    void deselect() override;
    uint8_t getTxByte() override;
    void putRxByte(uint8_t) override;

    explicit RemoteControl(lpc865::Ftm &ftm);

private:
    static constexpr unsigned queueSize = 16;   //!< Blocks per channel (power of 2)

    struct Tx {
        uint16_t queue[queueSize];  //!< Command byte (MSB) and data byte
        uint8_t volatile head;      //!< Next block to send
        uint8_t volatile tail;      //!< Next free slot
        bool volatile enabled;
        uint16_t bits;              //!< Block being sent
        uint8_t nbits;              //!< Bits of the block still to send
        uint8_t brk;                //!< Break periods still to send
        bool nextIdle;              //!< The value written for the next period is a break
        uint8_t volatile quiet;     //!< Consecutive break periods up to the current one
    };

    lpc865::Ftm &ftm_;
    Tx tx_[channels] = {};

    // I2C transfer state
    uint8_t index_ = 0;             //!< Byte index within the transfer
    uint8_t ch_ = 0;                //!< Channel selected in a write transfer
    uint8_t cmd_ = 0;               //!< Command byte waiting for its data byte
};

//!@}
