/** @file
 * Console output of a microphone (Schoeps console mode) to the host UART.
 * @addtogroup AES42HAT_console
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
#include <span>
#include "hwreg.hpp"
module console;
import lpc8.SWM;

namespace {

// Pins of UCKx (GPO3, sync clock) and UBTx (GPO4, user data) per channel, as
// switch matrix pin numbers (PIO1_n = 32 + n)
constexpr uint8_t sclkPin[] = { 22, 21, 32 + 4, 32 + 3 };
constexpr uint8_t rxdPin[] = { 27, 26, 32 + 9, 32 + 8 };
constexpr uint8_t noPin = 0xFF;

} // namespace

void ConsoleOutput::setTarget(int ch) {
    bool on = ch >= 0 && unsigned(ch) < channels;
    target_ = on ? ch : -1;
    uint32_t sclk = on ? sclkPin[ch] : noPin;
    uint32_t rxd = on ? rxdPin[ch] : noPin;
    auto &swm = *swm_.registers;
    // U1_RXD_I: PINASSIGN1 bits 23..16; U1_SCLK_IO: PINASSIGN2 bits 15..8
    swm.PINASSIGN1.set((swm.PINASSIGN1.val() & ~0x00FF0000u) | rxd << 16);
    swm.PINASSIGN2.set((swm.PINASSIGN2.val() & ~0x0000FF00u) | sclk << 8);
}

void ConsoleOutput::received(uint8_t c) {
    int t = target_;
    if (t < 0 || unsigned(t) >= chans_.size() || !chans_[t].consoleMode()) {
        filtered_ = filtered_ + 1;
        return;
    }
    count_ = count_ + 1;
    if (out_.send(&c, 1) != 1)
        dropped_ = dropped_ + 1;
}

ConsoleOutput::ConsoleOutput(lpc865::Usart &in, lpc865::Usart &out, lpc8::SWM::Intgr const &swm,
                             std::span<Channel const> chans)
    : in_{in}
    , out_{out}
    , swm_{swm}
    , chans_{chans}
{
    setTarget(-1);
    in_.setSyncSlave(false, true);  // sample on the falling edge, inverted data
    in_.setReceiver(this);
}

/** @}*/
