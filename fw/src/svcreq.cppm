/** @file
 * Service request status, I2C target address 0x75.
 *
 * @addtogroup AES42HAT_host
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
export module svcreq;
import i2c_tgt_drv;

/** Service request status and the REQ/ISP line to the host.
 *
 * The status is a 32-bit word with one bit per reason for requesting service.
 * As long as `status & mask` is non-zero, the REQ/ISP line is pulled low.
 *
 * Towards the host (I2C address 0x75, no register address):
 * - A read returns the status, least significant byte first, as a snapshot
 *   taken when the address byte arrives. Bytes beyond the fourth read as 0.
 * - A write clears the bits that are written as 1 (write 1 to clear), byte
 *   by byte, least significant byte first.
 *
 * Bits are also cleared implicitly, when the host services the function that
 * the bit stands for (see the bit descriptions).
 *
 * set() and clear() may be called from thread and interrupt context.
 */
export class ServiceRequest : public lpc865::I2cTarget::Callback {
public:
    static constexpr uint8_t address = 0x75;

    /** Received C or U data of channel `ch` (0..3) changed. Cleared
     * implicitly when the host has read page 1 of that channel. */
    static constexpr uint32_t cuChanged(unsigned ch) { return 1u << ch; }

    /** The firmware has started. Cleared implicitly when the host writes the
     * service request mask in board control. */
    static constexpr uint32_t restarted = 1u << 31;

    void set(uint32_t bits);
    void clear(uint32_t bits);
    void setMask(uint32_t mask);
    uint32_t status() const { return status_; }
    uint32_t mask() const { return mask_; }

    bool select(uint8_t) override;
    void deselect() override;
    uint8_t getTxByte() override;
    void putRxByte(uint8_t) override;

    /** @param req Function that drives the REQ/ISP line (true: request). */
    explicit ServiceRequest(void (*req)(bool));

private:
    void update();          //!< Call with interrupts disabled

    uint32_t volatile status_;
    uint32_t volatile mask_;
    uint32_t snapshot_;     //!< Status as read by the host in the current transfer
    uint8_t index_;         //!< Byte index within the current transfer
    void (*req_)(bool);
};

//!@}
