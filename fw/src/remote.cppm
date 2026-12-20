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
import usart_drv;
import console;

/** Mode 2 remote control pulse generation for the four channels.
 *
 * The remote control data modulate the phantom voltage: each bit of period T
 * starts at 10 V and ends with a 12 V pulse, of 7/8 T for a 1 and 1/8 T for a
 * 0 (standard mode, annex B). The bytes of a frame are sent back to back, MSB
 * first, and each frame is followed by a break of 8 T.
 *
 * FTM1 generates the pulses, one channel per MODx output, all channels with
 * the same bit period T = 1.333 ms (48 kHz / 64): 40000 counts of 30 MHz,
 * edge-aligned PWM, low-true. At the start of each period (counter overflow
 * interrupt) the match values for the next period are written, and loaded by
 * software synchronization at the end of the current one.
 *
 * Sources of frames, multiplexed per channel in this order of priority:
 * 1. Synchronization commands of the mode 2 PLL (direct command 3, see
 *    sync()). Every `interval` bit periods, the sync client is called, so
 *    the PLL can take its measurement and queue the next command.
 * 2. The command buffer, sent once after the host has written it.
 * 3. Console data from the host UART, for the channel selected as console
 *    target: console sequences of command 33 (command byte 0x33, see
 *    remote.cpp) followed by up to maxConsole data bytes (Schoeps console mode). When
 *    the target changes, the previous target gets command 34 (0x34) with data
 *    byte 0, which ends console mode.
 * 4. The command buffer, sent periodically (REPEAT set); it pauses while
 *    there is anything of higher priority.
 * A channel transmits only while enabled (phantom power on, mode 2).
 *
 * Host interface (I2C address 0x76): the command buffers of the four
 * channels, 64 bytes each, i.e. 32 two-byte commands (command byte, data
 * byte). The first byte of a write transfer is the address: bits 7..6 the
 * channel, bits 5..0 the byte offset; it increments after every byte, in
 * reads and writes. A slot with both bytes 0xFF is unused and sends nothing.
 * Without REPEAT, the end of a write transfer starts one pass through the
 * buffer of each channel written to.
 */
export class RemoteControl : public lpc865::Ftm::Client, public lpc865::I2cTarget::Callback,
                             public lpc865::Usart::Receiver {
public:
    static constexpr unsigned channels = 4;
    static constexpr uint8_t address = 0x76;
    static constexpr unsigned bufferSize = 64;      //!< Bytes per channel
    /** Data bytes per console sequence. Schoeps console mode allows any
     * number, but the CMD 42 receives frames longer than 16 bits (command
     * byte and one data byte) only partly correctly: from the 17th bit on,
     * zeros turn into ones, independent of the bit rate (cause not yet clear,
     * see the firmware Readme). */
    static constexpr unsigned maxConsole = 1;
    static constexpr int noConsole = -1;

    /** Enable or disable transmission (phantom power on, mode 2). Disabling
     * cancels a pending pass through the buffer; a frame being sent is
     * completed. */
    void setEnabled(unsigned ch, bool on);

    /** Send the buffer periodically instead of once per write transfer. */
    void setRepeat(unsigned ch, bool on);

    /** Select the console target: the channel that receives the console
     * data from the host UART, and whose console output goes there; or
     * noConsole. */
    void setConsole(int ch);
    int console() const { return console_; }

    /** Queue a synchronization block for the mode 2 PLL (replaces one not
     * yet sent). */
    void sync(unsigned ch, uint8_t cmd, uint8_t data);

    /** Called in interrupt context every `interval` bit periods. */
    class SyncClient {
    protected:
        ~SyncClient() =default;
    public:
        virtual void syncDue() =0;
    };

    /** Set the sync client (nullptr: none) and its interval in bit periods. */
    void setSyncClient(SyncClient *client, uint16_t interval);

    /** Duration of a bit period in seconds. */
    static constexpr float bitPeriod = 40000.0f / 30000000.0f;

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

    void received(uint8_t) override;

    RemoteControl(lpc865::Ftm &ftm, lpc865::Usart &uart, ConsoleOutput &output);

private:
    static constexpr unsigned slots = bufferSize / 2;
    static constexpr unsigned fifoSize = 64;    //!< Console input (power of 2)

    struct Tx {
        uint8_t frame[1 + maxConsole];  //!< Frame being sent
        uint8_t length;         //!< Bytes in frame, 0 if none
        uint8_t pos;            //!< Byte being sent
        uint8_t bits;           //!< Bits of that byte still to send
        uint8_t brk;            //!< Break periods still to send
        bool nextIdle;          //!< The value written for the next period is a break
        uint8_t volatile quiet; //!< Consecutive break periods up to the current one
        bool volatile enabled;
        bool volatile repeat;
        bool volatile once;     //!< A pass through the buffer is pending
        uint8_t onceSlot;       //!< Next slot of that pass
        uint8_t repeatSlot;     //!< Next slot of periodic transmission
        bool consoleActive;     //!< Console sequences were sent since the last end command
        bool volatile consoleEnd;   //!< Console mode end command pending
        bool volatile syncPending;
        uint8_t syncCmd, syncData;
    };

    bool nextFrame(unsigned ch);        //!< Load the next frame, if any
    bool slotFrame(Tx &t, unsigned ch, uint8_t &slot, bool wrap);
    void flowControl();

    lpc865::Ftm &ftm_;
    lpc865::Usart &uart_;
    SyncClient *volatile syncClient_ = nullptr;
    uint16_t volatile syncInterval_ = 0;
    uint16_t syncCount_ = 0;
    ConsoleOutput &output_;
    Tx tx_[channels] = {};
    uint8_t buf_[channels][bufferSize];

    // console input from the host UART
    uint8_t fifo_[fifoSize];
    uint8_t volatile fifoHead_ = 0;
    uint8_t volatile fifoTail_ = 0;
    bool xoff_ = false;
    int volatile console_ = noConsole;

    // I2C transfer state
    bool expectAddr_ = false;
    uint8_t addr_ = 0;
    uint8_t written_ = 0;       //!< Channels written in the current transfer
};

//!@}
