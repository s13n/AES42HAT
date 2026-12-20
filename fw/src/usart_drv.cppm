/** @file
 * driver for the LPC8 USART block.
 *
 * @addtogroup LPC865_usart
 * @ingroup LPC865
 * @{
 */

module;
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
export module usart_drv;
import nvic_drv;
import lpc8.USART;

export namespace lpc865 {

/** USART Driver.
 */
class Usart : public arm::Interrupt {
    Usart(Usart &&) = delete;
public:
    /** Receives incoming characters, in interrupt context. */
    class Receiver {
    protected:
        ~Receiver() =default;
    public:
        virtual void received(uint8_t) =0;
    };

    /** Queue as many bytes as fit into the transmit buffer; they are sent by
     * the interrupt. May be called from thread and interrupt context. */
    size_t send(void const *buf, size_t size);

    /** Enable reception: every received byte is passed to rcv. */
    void setReceiver(Receiver *rcv);

    /** Switch to synchronous slave mode: the clock comes from Un_SCLK.
     * @param risingEdge Sample Un_RXD on the rising edge of SCLK (else falling).
     * @param invertRx   Inverted receive data: rest value 0, start bit 1, data
     *                   inverted, stop bit 0. */
    void setSyncSlave(bool risingEdge, bool invertRx);

    void isr() override;

    Usart(lpc8::USART::Intgr const &in, Exception ex);
    ~Usart() =default;

private:
    lpc8::USART::Intgr const &in_;
    Receiver *rcv_ = nullptr;

    static constexpr unsigned txSize = 128;     //!< Transmit buffer (power of 2)
    uint8_t txBuf_[txSize];
    uint8_t volatile txHead_ = 0;
    uint8_t volatile txTail_ = 0;
};

} // namespace

//!@}
