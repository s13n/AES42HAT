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
 * The status consists of 8 bytes (see the firmware Readme, "Address 0x75"):
 * - Byte 0: global status. Bit 0 RESTARTED; bits 1..7 are set when the
 *   detail byte of the same number is non-zero (bit 2 is reserved).
 * - Bytes 1..7: detail bytes: 1 error, 2 reserved, 3 controller request,
 *   4..7 channel A..D request.
 *
 * Towards the host (I2C address 0x75, no register address):
 * - A read returns the bytes in this order, starting at byte 0 in every
 *   transfer, as a snapshot taken when the address byte arrives. Bytes beyond
 *   the eighth read as 0. Sending byte 0 clears RESTARTED.
 * - A write clears the bits that are written as 1 (write 1 to clear), in the
 *   same byte order. Bits 1..7 of byte 0 follow the detail bytes and can't be
 *   cleared on their own.
 *
 * Detail bits are also cleared implicitly, when the host services the
 * function that the bit stands for.
 *
 * The REQ/ISP line is pulled low while any status bit is set whose mask bit
 * is set. The mask has the same layout; in byte 0, only bit 0 counts.
 *
 * set() and clear() may be called from thread and interrupt context.
 */
export class ServiceRequest : public lpc865::I2cTarget::Callback {
public:
    static constexpr uint8_t address = 0x75;
    static constexpr unsigned size = 8;     //!< Number of status bytes

    /** Byte numbers. */
    enum Byte : uint8_t {
        GLOBAL = 0,
        ERROR = 1,
        CONTROLLER = 3,
        CHANNEL = 4,        //!< Channel A; B..D follow
    };
    static constexpr uint8_t channel(unsigned ch) { return CHANNEL + ch; }

    /** Bits in the global status byte. */
    static constexpr uint8_t RESTARTED = 0x01;  //!< Cleared by reading byte 0

    /** Bits in the channel detail bytes. */
    static constexpr uint8_t CS_CHANGED = 0x01; //!< Received channel status data changed;
                                                //!< cleared by reading it (page 1, 0x00..0x2F)
    static constexpr uint8_t U_CHANGED = 0x02;  //!< Received user data changed;
                                                //!< cleared by reading it (page 1, 0x40..0x6F)
    static constexpr uint8_t PHANTOM_FAULT = 0x04;  //!< Phantom voltage out of range;
                                                //!< cleared by reading it (board control, phantom voltage of the channel)
    static constexpr uint8_t RXLOCK_CHANGED = 0x08; //!< Receiver lock of the channel changed;
                                                //!< cleared by reading the receive path register (board control)

    void set(uint8_t byte, uint8_t bits);
    void clear(uint8_t byte, uint8_t bits);
    void setMask(uint8_t byte, uint8_t bits);
    uint8_t status(uint8_t byte) const;
    uint8_t mask(uint8_t byte) const { return byte < size ? mask_[byte] : 0; }

    bool select(uint8_t) override;
    void deselect() override;
    uint8_t getTxByte() override;
    void putRxByte(uint8_t) override;

    /** @param req Function that drives the REQ/ISP line (true: request). */
    explicit ServiceRequest(void (*req)(bool));

private:
    void update();          //!< Call with interrupts disabled

    uint8_t volatile status_[size]; //!< Byte 0: only RESTARTED; bits 1..7 are derived
    uint8_t volatile mask_[size];
    uint8_t snapshot_[size];        //!< Status as read by the host in the current transfer
    uint8_t index_;                 //!< Byte index within the current transfer
    void (*req_)(bool);
};

//!@}
