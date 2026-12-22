/** @file
 * SRC4392 driver.
 * @addtogroup SRC4392
 * @{
 */

module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
export module src4392_drv;
import ti.SRC4392;

export namespace src4392 {

/** Host side image of an SRC4392.
 *
 * Holds the page 0 registers and the channel status and user data buffers of
 * both directions, as seen by the host. The transfers to and from the chip
 * are done by SrcBus, which uses its own SPI side buffers; the owner copies
 * between both (see the firmware Readme, "SPI side and host side buffers").
 */
class Src4392 {
public:
    explicit Src4392(ti::SRC4392::Intgr const &in);

    /** Update the registers.
     * @param buf Buffer containing new register data.
     *
     * The new data is compared with the old data to determine the change mask.
     * The new data then replaces the old. Finally the change mask is returned.
     */
    uint64_t updateRegs(std::span<std::byte const> buf) {
        return update(buf, regs_);
    }

    /** Update the received channel status data, returns the change mask. */
    uint64_t updateCS(std::span<std::byte const> buf) {
        return update(buf, rxcs_);
    }

    /** Update the received user data, returns the change mask. */
    uint64_t updateU(std::span<std::byte const> buf) {
        return update(buf, rxu_);
    }

    std::span<std::byte> regs() { return regs_; }       //!< Page 0 0x01..0x33
    std::span<std::byte const> regs() const { return regs_; }
    std::span<std::byte const> rxcs() const { return rxcs_; }
    std::span<std::byte const> txcs() const { return txcs_; }
    std::span<std::byte> txcs() { return txcs_; }
    std::span<std::byte const> txu() const { return txu_; }

    /** Pointer to the byte at address addr of the given page, or nullptr. */
    std::byte *getPtr(uint8_t addr, std::byte &page);

private:
    static uint64_t update(std::span<std::byte const>, std::span<std::byte>);

    std::array<std::byte, 51> regs_;    //!< Page 0 addresses 0x01..0x33
    std::array<std::byte, 48> rxcs_;    //!< Page 1 addresses 0x00..0x2F
    std::array<std::byte, 48> rxu_;     //!< Page 1 addresses 0x40..0x6F
    std::array<std::byte, 48> txcs_;    //!< Page 2 addresses 0x00..0x2F
    std::array<std::byte, 48> txu_;     //!< Page 2 addresses 0x40..0x6F
};

} //!@} namespace
