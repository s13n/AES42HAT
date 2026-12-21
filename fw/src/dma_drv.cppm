/** @file
 * LPC865 dma driver.
 * @addtogroup LPC865_dma
 * @ingroup LPC865
 * @{
 */

module;
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
export module dma_drv;
import nvic_drv;
import utility;
import handler;
import lpc8.SmartDMA;

export namespace lpc865 {

//! Driver for the LPC8 DMA controller.
class Dma : public arm::Interrupt {
public:
    /** DMA channel settings pertaining to the peripheral served. */
    struct Per {
        uint32_t chan:6;        //!< Channel number (up to 63 to account for future extension)
        uint32_t width:2;       //!< Data transfer width. 0: 8-bit, 1: 16-bit, 2: 32-bit, 3: reserved
        uint32_t dest:1;        //!< 0: peripheral is source, 1: peripheral is destination
        uint32_t hwtrig:1;      //!< Hardware triggering enabled
        uint32_t trigpol:1;     //!< Hardware trigger is active high
        uint32_t trigtype:1;    //!< Hardware trigger is level triggered
        uint32_t trigburst:1;   //!< Hardware trigger causes a burst transfer
    };

    /** DMA channel settings pertaining to the memory buffer served. */
    struct Mem {
        uint32_t chan:6;        //!< Channel number (up to 63 to account for future extension)
        uint32_t inc:2;         //!< Memory address increment. 0: none, 1: 1*width, 2: 2*width, 3: 4*width
        uint32_t burstpower:4;  //!< Burst power. Burst size is 2 raised to this number
        uint32_t burstwrap:1;   //!< Memory address is wrapped
        uint32_t prio:3;        //!< Channel priority
        uint32_t setintA:1;     //!< Set interrupt flag A upon exhaustion of descriptor
        uint32_t setintB:1;     //!< Set interrupt flag B upon exhaustion of descriptor
    };

    struct Descriptor {
        uint32_t xfer;          //!< Transfer configuration.
        uint32_t src;           //!< Source end address. This points to the address of the last entry of the source address range if the address is incremented. The address to be used in the transfer is calculated from the end address, data width, and transfer size.
        uint32_t dst;           //!< Destination end address. This points to the address of the last entry of the destination address range if the address is incremented. The address to be used in the transfer is calculated from the end address, data width, and transfer size.
        uint32_t link;          //!< Link to next descriptor. If used, this address must be aligned to a multiple of 16 bytes (i.e., the size of a descriptor).
    };

    struct Parameters {
        Descriptor *descs;      //!< Pointer to array of descriptors
    };

    /** Receiver of completion notifications.
     * dmaDone() is called in interrupt context when a descriptor with
     * SETINTA or SETINTB set has been exhausted on the given channel.
     */
    class Client {
    protected:
        ~Client() =default;
    public:
        virtual void dmaDone(unsigned chan) =0;
    };

    /** Set up a peripheral transfer on the given channel.
     * The transfer details are given in the descriptor chain pointed to by parameter desc.
     * The transfer starts immediately, controlled by the selected handshaking method.
     * Note that the DMA request multiplexing must have been set up before.
     * @param per peripheral transfer properties
     * @param addr The peripheral's data register address.
     * @param hdl Optional handler to call on transfer termination
     * @return true if channel is ready to use. false if channel is unavailable or configuration is wrong.
     */
    bool setup(Per per, uintptr_t addr, Client *client);

    /** Attach a completion client to a channel (nullptr to detach). */
    void attach(unsigned chan, Client *client);

    /** Start a prepared chain of linked descriptors on a channel.
     * The first descriptor's `xfer` holds the channel's XFERCFG value, its
     * `link` the next descriptor (RELOAD set) or nothing. All descriptors hold
     * end addresses, i.e. the address of the last element transferred. The
     * channel is paced by its peripheral request.
     * @param irq Enable the channel's interrupt (completion via dmaDone()).
     */
    bool startChain(unsigned chan, Descriptor const &first, bool irq);

    /** Hardware trigger of a channel without peripheral request. */
    struct Trigger {
        uint8_t pol:1;          //!< 1: active high or rising edge
        uint8_t level:1;        //!< 1: level triggered, 0: edge triggered
        uint8_t burst:1;        //!< 1: each trigger performs one burst
        uint8_t burstpower:4;   //!< Burst size is 2 raised to this number
    };
    /** Start a chain of linked descriptors paced by the channel's hardware
     * trigger (see DMA_ITRIG_INMUX) instead of its peripheral request. The
     * descriptors are as for startChain(); reload descriptors may be in
     * flash. */
    bool startTriggered(unsigned chan, Descriptor const &first, Trigger trig, bool irq);
    /** Disable the channel and wait until a transfer in progress has ended.
     * The transfer state (remaining()) remains readable. */
    void disable(unsigned chan);
    /** Transfers remaining in the channel's current descriptor (XFERCOUNT + 1). */
    unsigned remaining(unsigned chan) const;
    /** Stop the channel: disable it and abort a transfer in progress. */
    void stop(unsigned chan);

    /** Start a peripheral transfer on the given channel.
     * The transfer details are given in the descriptor chain pointed to by parameter desc.
     * The transfer starts immediately, controlled by the selected handshaking method.
     * Note that the DMA request multiplexing must have been set up before.
     * @param per peripheral transfer properties
     * @param addr The peripheral's data register address.
     * @return true if channel is ready to use. false if channel is unavailable or configuration is wrong.
     */
    bool start(Mem mem, void *buf, size_t size);

    ~Dma();
    Dma(lpc8::SmartDMA::Intgr const &in, Exception ex, Parameters const &par);

    void isr() override;

private:
    lpc8::SmartDMA::Intgr const &in_;     //!< Integration parameters
    Parameters const &par_;
    Client *clients_[16] = {};          //!< Completion clients per channel
};

} //!@} namespace
