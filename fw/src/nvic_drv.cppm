/** @file
 * ARM NVIC driver
 *
 * @addtogroup ARM_NVIC
 * @ingroup ARM
 * @{
 */

module;
#include <cstddef>
#include <cstdint>
#include "hwreg.hpp"
export module nvic_drv;

export namespace arm {

__attribute__((always_inline)) inline void enable_irq() {
    asm volatile ("cpsie i" : : : "memory");
}

__attribute__((always_inline)) inline void disable_irq() {
    asm volatile ("cpsid i" : : : "memory");
}

__attribute__((always_inline)) inline void wfe(void) {
    asm volatile ("wfe");
}


/** Disables interrupts for its lifetime, restoring the previous state.
 * Works in thread and interrupt context. */
class IrqLock {
public:
    IrqLock() { asm volatile ("mrs %0, primask\n\tcpsid i" : "=r"(primask_) : : "memory"); }
    ~IrqLock() { asm volatile ("msr primask, %0" : : "r"(primask_) : "memory"); }
    IrqLock(IrqLock const &) =delete;
    IrqLock &operator=(IrqLock const &) =delete;
private:
    uint32_t primask_;
};

class Interrupt {
    Interrupt(Interrupt &&) =delete;
protected:
    ~Interrupt() =default;
    Interrupt() =default;
public:
    typedef void (VectorTableEntry)();

    virtual void isr() =0;

    void enable(Exception);
    void disable(Exception);
    void insert(Exception);
    static void defaultISR();

private:
    static Interrupt *get_head(Exception n);

    Interrupt *link_ = nullptr;
};

}
