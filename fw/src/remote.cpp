/** @file
 * AES42 mode 2 remote control (AES42-2019, annexes A and B).
 * @addtogroup AES42HAT_remote
 * @ingroup AES42HAT
 * @{
 */
module;
#include <cstdint>
module remote;
import nvic_drv;

namespace {

// FTM1: 30 MHz, period T = 40000 counts = 1.333 ms (standard mode, annex B)
constexpr uint16_t period = 40000;
constexpr uint16_t matchOne = period / 8;           // pulse of 7/8 T
constexpr uint16_t matchZero = period - period / 8; // pulse of 1/8 T
constexpr uint16_t matchIdle = 0xFFFF;              // no pulse (above MOD)
constexpr uint8_t breakPeriods = 8;                 // minimum break between frames

// Commands 33 and 34 (manufacturer-specific instruction begin / end). Per
// AES42 table A.10 the command number is in the extended address bits 7..3,
// coded as number - 3, which gives the command bytes 0xF0 and 0xF8. The CMD 42
// (software 03.00) however expects 0x33 and 0x34 and ignores 0xF0 / 0xF8
// (verified 2026-12-20), so these are used, as Schoeps defined console mode
// and the CMD 42 is its implementation.
constexpr uint8_t cmdConsoleBegin = 0x33;
constexpr uint8_t cmdConsoleEnd = 0x34;
constexpr uint8_t XON = 0x11, XOFF = 0x13;

} // namespace

void RemoteControl::setEnabled(unsigned ch, bool on) {
    if (ch >= channels)
        return;
    auto &t = tx_[ch];
    arm::IrqLock lock;
    t.enabled = on;
    if (!on)
        t.once = false;
}

void RemoteControl::setRepeat(unsigned ch, bool on) {
    if (ch >= channels)
        return;
    auto &t = tx_[ch];
    arm::IrqLock lock;
    t.repeat = on;
    t.repeatSlot = 0;
}

void RemoteControl::setConsole(int ch) {
    arm::IrqLock lock;
    int old = console_;
    if (ch == old)
        return;
    if (old != noConsole && tx_[old].consoleActive) {
        tx_[old].consoleEnd = true;
        tx_[old].consoleActive = false;
    }
    console_ = ch >= 0 && unsigned(ch) < channels ? ch : noConsole;
    output_.setTarget(console_);
    fifoHead_ = fifoTail_;      // data for the previous target is dropped
    flowControl();
}

void RemoteControl::sync(unsigned ch, uint8_t cmd, uint8_t data) {
    if (ch >= channels)
        return;
    auto &t = tx_[ch];
    // With low word bits 6, direct command 3 is 0x34, which ends the CMD 42's
    // console mode. One LSB of the 13-bit word more avoids it.
    if (cmd == cmdConsoleEnd)
        cmd += 1 << 3;
    arm::IrqLock lock;
    t.syncCmd = cmd;
    t.syncData = data;
    t.syncPending = true;
}

void RemoteControl::setSyncClient(SyncClient *client, uint16_t interval) {
    arm::IrqLock lock;
    syncClient_ = client;
    syncInterval_ = interval;
    if (syncCount_ >= interval)
        syncCount_ = 0;
}

bool RemoteControl::slotFrame(Tx &t, unsigned ch, uint8_t &slot, bool wrap) {
    for (unsigned n = 0; n < slots; ++n) {
        if (slot >= slots) {
            if (!wrap)
                return false;
            slot = 0;
        }
        uint8_t const *p = &buf_[ch][2 * slot++];
        if (p[0] == 0xFF && p[1] == 0xFF)
            continue;           // unused slot
        t.frame[0] = p[0];
        t.frame[1] = p[1];
        t.length = 2;
        return true;
    }
    return false;
}

bool RemoteControl::nextFrame(unsigned ch) {
    auto &t = tx_[ch];
    t.length = 0;
    if (!t.enabled)
        return false;
    if (t.syncPending) {
        t.frame[0] = t.syncCmd;
        t.frame[1] = t.syncData;
        t.length = 2;
        t.syncPending = false;
    } else if (t.consoleEnd) {
        t.frame[0] = cmdConsoleEnd;
        t.frame[1] = 0;
        t.length = 2;
        t.consoleEnd = false;
    } else if (t.once && slotFrame(t, ch, t.onceSlot, false)) {
        // next command of the pass through the buffer
    } else {
        t.once = false;         // the pass is complete, if there was one
        if (int(ch) == console_ && fifoHead_ != fifoTail_) {
            unsigned n = 0;
            t.frame[n++] = cmdConsoleBegin;
            while (n <= maxConsole && fifoHead_ != fifoTail_) {
                t.frame[n++] = fifo_[fifoHead_ % fifoSize];
                fifoHead_ = fifoHead_ + 1;
            }
            t.length = n;
            t.consoleActive = true;
            flowControl();
        } else if (t.repeat) {
            slotFrame(t, ch, t.repeatSlot, true);
        }
    }
    t.pos = 0;
    t.bits = 8;
    return t.length != 0;
}

void RemoteControl::overflow() {
    // A new period has started, with the values written at the previous
    // overflow. Write the values for the next period.
    if (syncClient_ && ++syncCount_ >= syncInterval_) {
        syncCount_ = 0;
        syncClient_->syncDue();
    }
    for (unsigned ch = 0; ch < channels; ++ch) {
        auto &t = tx_[ch];
        t.quiet = t.nextIdle ? (t.quiet < 255 ? t.quiet + 1 : 255) : 0;
        if (t.brk == 0 && t.length == 0)
            nextFrame(ch);
        uint16_t match = matchIdle;
        if (t.brk) {
            --t.brk;
        } else if (t.length) {
            --t.bits;
            match = (t.frame[t.pos] >> t.bits) & 1 ? matchOne : matchZero;    // MSB first
            if (t.bits == 0) {
                t.bits = 8;
                if (++t.pos == t.length) {
                    t.length = 0;
                    t.brk = breakPeriods;
                }
            }
        }
        t.nextIdle = match == matchIdle;
        ftm_.setMatch(ch, match);
    }
    ftm_.sync();
}

void RemoteControl::flowControl() {
    uint8_t used = uint8_t(fifoTail_ - fifoHead_);
    if (!xoff_ && used >= fifoSize - 16) {
        uint8_t c = XOFF;
        xoff_ = uart_.send(&c, 1) == 1;
    } else if (xoff_ && used <= 16) {
        uint8_t c = XON;
        xoff_ = uart_.send(&c, 1) != 1;
    }
}

void RemoteControl::received(uint8_t c) {
    if (console_ == noConsole)
        return;                 // no console target: ignored for now
    if (uint8_t(fifoTail_ - fifoHead_) < fifoSize) {
        fifo_[fifoTail_ % fifoSize] = c;
        fifoTail_ = fifoTail_ + 1;
    }
    flowControl();
}

bool RemoteControl::select(uint8_t tgt) {
    if ((tgt >> 1) != address)
        return false;
    expectAddr_ = !(tgt & 0x01);
    return true;
}

void RemoteControl::deselect() {
    for (unsigned ch = 0; ch < channels; ++ch) {
        auto &t = tx_[ch];
        if ((written_ & (1u << ch)) && !t.repeat && t.enabled) {
            t.onceSlot = 0;
            t.once = true;
        }
    }
    written_ = 0;
}

uint8_t RemoteControl::getTxByte() {
    uint8_t a = addr_++;
    return buf_[a >> 6][a & (bufferSize - 1)];
}

void RemoteControl::putRxByte(uint8_t val) {
    if (expectAddr_) {
        addr_ = val;
        expectAddr_ = false;
        return;
    }
    uint8_t a = addr_++;
    buf_[a >> 6][a & (bufferSize - 1)] = val;
    written_ |= 1u << (a >> 6);
}

RemoteControl::RemoteControl(lpc865::Ftm &ftm, lpc865::Usart &uart, ConsoleOutput &output)
    : ftm_{ftm}
    , uart_{uart}
    , output_{output}
{
    for (auto &b : buf_)
        for (auto &x : b)
            x = 0xFF;
    for (auto &t : tx_)
        t.nextIdle = true;
    ftm_.setClient(this);
}

/** @}*/
