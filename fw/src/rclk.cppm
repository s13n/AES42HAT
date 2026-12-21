/** @file
 * Selection of the channel that drives RCLK.
 *
 * @addtogroup AES42HAT_clk
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
#include <span>
export module rclk;
import handler;
import channel;

/** Source of the RCLK signal, as far as the controller is concerned.
 *
 * RCLK feeds CLK_IN of the clock synthesizer and GPIO6 of the Pi. It can be
 * driven by the RXCKO output of one of the SRC4392, by the external
 * wordclock input (buffer enabled by WIEN, a Pi GPIO) or by the Pi itself
 * (GPCLK2 on GPIO6). The controller only sees the first case: it enables
 * RXCKO of at most one channel. The others are the host's business, who must
 * select no channel here before enabling its own driver.
 *
 * To avoid two drivers on RCLK, RXCKO of all other channels is disabled
 * first; only when those register writes have completed is RXCKO of the
 * selected channel enabled. Channels under host control (PASSTHRU) are left
 * alone, as with the channel mode.
 *
 * The selection uses the format of board control register 0x03:
 * - bits 2..0: 0 = no channel, 1..4 = channel A..D; 5..7 act as 0
 * - bits 5..4: RXCKOD, divider of the recovered clock (1, 2, 4, 8)
 * - bit 7 (read-only): the selection is in effect
 */
export class RclkSource : public Handler {
public:
    static constexpr uint8_t SEL = 0x07;        //!< Channel number + 1, 0 = none
    static constexpr uint8_t DIV = 0x30;        //!< RXCKOD
    static constexpr unsigned DIV_SHIFT = 4;
    static constexpr uint8_t APPLIED = 0x80;    //!< Selection in effect (read-only)

    /** Select the source, in the register format; reserved bits are ignored. */
    void select(uint8_t val);

    /** The selection in the register format, with the APPLIED bit. */
    uint8_t reg() const;

    void act() override;

    explicit RclkSource(std::span<Channel> chans);

private:
    bool othersOff() const;     //!< RXCKO of all but the selected channel written as disabled

    std::span<Channel> chans_;
    uint8_t volatile reg_;      //!< Selection, normalized
    bool volatile pending_;     //!< Selected channel still to be enabled
};

//!@}
