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

    /** Send as many bytes as fit into the transmitter right now. */
    size_t send(void const *buf, size_t size);

    /** Enable reception: every received byte is passed to rcv. */
    void setReceiver(Receiver *rcv, Exception ex);

    void isr() override;

    Usart(lpc8::USART::Intgr const &in);
    ~Usart() =default;

private:
    lpc8::USART::Intgr const &in_;
    Receiver *rcv_ = nullptr;
};

} // namespace

//!@}
