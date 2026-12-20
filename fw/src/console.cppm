/** @file
 * Console output of a microphone (Schoeps console mode) to the host UART.
 *
 * @addtogroup AES42HAT_console
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
#include <span>
export module console;
import usart_drv;
import lpc8.SWM;
import channel;

/** Forwards the console output of the selected microphone to the host.
 *
 * In console mode, the microphone sends asynchronous serial data in the user
 * bits of the right subchannel, per IEC 62537: 10 bits per byte, inverted
 * (rest 0, start bit 1, data inverted, stop bit 0), one bit per frame.
 *
 * The SRC4392 of each channel outputs the receiver's frame sync clock on GPO3
 * (UCKx) and the user data bit on GPO4 (UBTx), both subchannels alternately,
 * one per half of the sync clock period (SRC4392 data sheet, figure 71).
 * Contrary to what the figure suggests, sampling on the rising edge yields the
 * left subchannel's bit, and sampling on the falling edge the right one
 * (verified with a CMD 42: on the rising edge the AES42 status pages arrive,
 * on the falling edge the console output).
 *
 * USART1 runs as synchronous slave, clocked by UCKx and sampling UBTx on the
 * falling edge, with inverted receive data. The switch matrix connects it to
 * the channel selected as console target. Received bytes go to the host UART,
 * but only while the target's right subchannel indicates console mode in its
 * channel status: otherwise it carries normal AES42 user data, which would
 * arrive as garbage.
 */
export class ConsoleOutput : public lpc865::Usart::Receiver {
public:
    static constexpr unsigned channels = 4;

    /** Connect the console target channel (0..3), or none (other values). */
    void setTarget(int ch);

    void received(uint8_t c) override;

    /** Bytes received / dropped because the host UART buffer was full. */
    uint32_t count() const { return count_; }
    uint32_t dropped() const { return dropped_; }
    uint32_t filtered() const { return filtered_; }   //!< Bytes outside console mode

    ConsoleOutput(lpc865::Usart &in, lpc865::Usart &out, lpc8::SWM::Intgr const &swm,
                  std::span<Channel const> chans);

private:
    lpc865::Usart &in_;
    lpc865::Usart &out_;
    lpc8::SWM::Intgr const &swm_;
    std::span<Channel const> chans_;
    int volatile target_ = -1;
    uint32_t volatile count_ = 0;
    uint32_t volatile dropped_ = 0;
    uint32_t volatile filtered_ = 0;
};

//!@}
