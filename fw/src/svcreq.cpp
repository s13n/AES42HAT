/** @file
 * Service request status, I2C target address 0x75.
 * @addtogroup AES42HAT_host
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
module svcreq;
import nvic_drv;

void ServiceRequest::update() {
    bool req = status_[GLOBAL] & mask_[GLOBAL] & RESTARTED;
    for (unsigned i = 1; i < size; ++i)
        req = req || (status_[i] & mask_[i]);
    req_(req);
}

uint8_t ServiceRequest::status(uint8_t byte) const {
    if (byte >= size)
        return 0;
    if (byte != GLOBAL)
        return status_[byte];
    uint8_t g = status_[GLOBAL] & RESTARTED;
    for (unsigned i = 1; i < size; ++i)
        if (status_[i])
            g |= 1u << i;
    return g;
}

void ServiceRequest::set(uint8_t byte, uint8_t bits) {
    if (byte >= size)
        return;
    arm::IrqLock lock;
    status_[byte] = status_[byte] | bits;
    update();
}

void ServiceRequest::clear(uint8_t byte, uint8_t bits) {
    if (byte >= size)
        return;
    if (byte == GLOBAL)
        bits &= RESTARTED;      // the other global bits follow the detail bytes
    arm::IrqLock lock;
    status_[byte] = status_[byte] & ~bits;
    update();
}

void ServiceRequest::setMask(uint8_t byte, uint8_t bits) {
    if (byte >= size)
        return;
    arm::IrqLock lock;
    mask_[byte] = bits;
    update();
}

bool ServiceRequest::select(uint8_t tgt) {
    if ((tgt >> 1) != address)
        return false;
    arm::IrqLock lock;
    for (unsigned i = 0; i < size; ++i)
        snapshot_[i] = status(i);
    index_ = 0;
    return true;
}

void ServiceRequest::deselect() {
}

uint8_t ServiceRequest::getTxByte() {
    uint8_t i = index_;
    if (i >= size)
        return 0;
    index_ = i + 1;
    if (i == GLOBAL && (snapshot_[GLOBAL] & RESTARTED))
        clear(GLOBAL, RESTARTED);   // the host has seen it
    return snapshot_[i];
}

void ServiceRequest::putRxByte(uint8_t val) {
    uint8_t i = index_;
    if (i >= size)
        return;
    index_ = i + 1;
    clear(i, val);
}

ServiceRequest::ServiceRequest(void (*req)(bool))
    : status_{RESTARTED}
    , mask_{RESTARTED}
    , snapshot_{}
    , index_{0}
    , req_{req}
{
    update();
}

/** @}*/
