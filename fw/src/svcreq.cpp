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
    req_((status_ & mask_) != 0);
}

void ServiceRequest::set(uint32_t bits) {
    arm::IrqLock lock;
    status_ = status_ | bits;
    update();
}

void ServiceRequest::clear(uint32_t bits) {
    arm::IrqLock lock;
    status_ = status_ & ~bits;
    update();
}

void ServiceRequest::setMask(uint32_t mask) {
    arm::IrqLock lock;
    mask_ = mask;
    update();
}

bool ServiceRequest::select(uint8_t tgt) {
    if ((tgt >> 1) != address)
        return false;
    snapshot_ = status_;
    index_ = 0;
    return true;
}

void ServiceRequest::deselect() {
}

uint8_t ServiceRequest::getTxByte() {
    uint8_t i = index_;
    if (i >= 4)
        return 0;
    index_ = i + 1;
    return uint8_t(snapshot_ >> (8 * i));
}

void ServiceRequest::putRxByte(uint8_t val) {
    uint8_t i = index_;
    if (i >= 4)
        return;
    index_ = i + 1;
    clear(uint32_t(val) << (8 * i));
}

ServiceRequest::ServiceRequest(void (*req)(bool))
    : status_{restarted}
    , mask_{restarted}
    , snapshot_{0}
    , index_{0}
    , req_{req}
{
    update();
}

/** @}*/
