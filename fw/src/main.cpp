/** @file
 * main function for the AES42HAT
 */

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

import dma_drv;
import ftm_drv;
import i2c_tgt_drv;
import pint_drv;
import srcbus;
import usart_drv;
import wkt_drv;
import rclk;
import rclkmeter;
import spi_drv;
import handler;
import clkmgr;
import channel;
import svcreq;
import boardctl;
import phantom;
import remote;
import phase;
import pll;
import console;
import wclk;
import lpc8.LPC865;
import lpc8.LPC86x;

using namespace lpc865;
using namespace lpc8;

void connectionNotRoutedToNvic();   // deliberately not constexpr, see below

/** Exception number on which an interrupt source arrives at the NVIC.
 * Interrupt routing is a system-level concern in sodaCat: the chip header's
 * c_NVIC table is indexed by exception number and names the Connection wired
 * there, and drivers get the exception number handed in. This is what
 * hwreg::resolve() does, which the chip module doesn't export. An unrouted
 * Connection fails to compile.
 */
consteval uint16_t nvicException(Connection c) {
    for (std::size_t i = 0; i < std::size(c_NVIC); ++i)
        if (c_NVIC[i] == c)
            return static_cast<uint16_t>(i);
    connectionNotRoutedToNvic();
    return 0;
}

constexpr std::byte operator""_y(unsigned long long value) {
    return static_cast<std::byte>(value);
}

static std::initializer_list<std::byte> const srcInitData0 = {
    0x3F_y, // Register 01: Power-Down and Reset
    0x00_y, // Register 02: Global Interrupt Status (Read-Only)
    0x39_y, // Register 03: Port A Control Register 1
    0x03_y, // Register 04: Port A Control Register 2
    0x31_y, // Register 05: Port B Control Register 1
    0x00_y, // Register 06: Port B Control Register 2
    0x7D_y, // Register 07: Transmitter Control Register 1
    0x20_y, // Register 08: Transmitter Control Register 2
    0x01_y, // Register 09: Transmitter Control Register 3
    0x00_y, // Register 0A: SRC and DIT Status (Read-Only)
    0x00_y, // Register 0B: SRC and DIT Interrupt Mask Register
    0x00_y, // Register 0C: SRC and DIT Interrupt Mode Register
    0x08_y, // Register 0D: Receiver Control Register 1
    0x00_y, // Register 0E: Receiver Control Register 2
    0x22_y, // Register 0F: Receiver PLL1 Configuration Register 1
    0x00_y, // Register 10: Receiver PLL1 Configuration Register 2
    0x00_y, // Register 11: Receiver PLL1 Configuration Register 3
    0x00_y, // Register 12: Non-PCM Audio Detection Status Register (Read-Only)
    0x00_y, // Register 13: Receiver Status Register 1 (Read-Only)
    0x00_y, // Register 14: Receiver Status Register 2 (Read-Only)
    0x00_y, // Register 15: Receiver Status Register 3 (Read-Only)
    0x75_y, // Register 16: Receiver Interrupt Mask Register 1: RBTI, PARITY, VBIT, BPERR, UNLOCK (Channel::rxMask())
    0x01_y, // Register 17: Receiver Interrupt Mask Register 2: OSLIP
    0x02_y, // Register 18: Receiver Interrupt Mode Register 1
    0x00_y, // Register 19: Receiver Interrupt Mode Register 2
    0x00_y, // Register 1A: Receiver Interrupt Mode Register 3
    0x01_y, // Register 1B: General-Purpose Output 1 (GPO1) Control Register
    0x00_y, // Register 1C: General-Purpose Output 2 (GPO2) Control Register
    0x0E_y, // Register 1D: General-Purpose Output 3 (GPO3) Control Register
    0x09_y, // Register 1E: General-Purpose Output 4 (GPO4) Control Register
    0x00_y, // Register 1F: Q-Channel Sub-Code Data Register 1 (Read-Only), Bits[7:0], Control and Address
    0x00_y, // Register 20: Q-Channel Sub-Code Data Register 2 (Read-Only), Bits[15:8], Track
    0x00_y, // Register 21: Q-Channel Sub-Code Data Register 3 (Read-Only), Bits[23:16], Index
    0x00_y, // Register 22: Q-Channel Sub-Code Data Register 4 (Read-Only), Bits[31:24], Minutes
    0x00_y, // Register 23: Q-Channel Sub-Code Data Register 5 (Read-Only), Bits[39:32], Seconds
    0x00_y, // Register 24: Q-Channel Sub-Code Data Register 6 (Read-Only), Bits[47:40], Frame
    0x00_y, // Register 25: Q-Channel Sub-Code Data Register 7 (Read-Only), Bits[55:48], Zero
    0x00_y, // Register 26: Q-Channel Sub-Code Data Register 8 (Read-Only), Bits[63:56], AMIN
    0x00_y, // Register 27: Q-Channel Sub-Code Data Register 9 (Read-Only), Bits[71:64], ASEC
    0x00_y, // Register 28: Q-Channel Sub-Code Data Register 10 (Read-Only), Bits[79:72], AFRAME
    0x00_y, // Register 29: Burst Preamble PC High-Byte Status Register (Read-Only)
    0x00_y, // Register 2A: Burst Preamble PC Low-Byte Status Register (Read-Only)
    0x00_y, // Register 2B: Burst Preamble PD High-Byte Status Register (Read-Only)
    0x00_y, // Register 2C: Burst Preamble PD Low-Byte Status Register (Read-Only)
    0x02_y, // Register 2D: SRC Control Register 1
    0x00_y, // Register 2E: SRC Control Register 2
    0x00_y, // Register 2F: SRC Control Register 3
    0x00_y, // Register 30: SRC Control Register 4
    0x00_y, // Register 31: SRC Control Register 5
    0x00_y, // Register 32: SRC Ratio Readback Register (Read-Only)
    0x00_y, // Register 33: SRC Ratio Readback Register (Read-Only)
};

static std::initializer_list<std::byte> const srcInitData = {
    0x3F_y, // Register 01: Power-Down and Reset
    0x00_y, // Register 02: Global Interrupt Status (Read-Only)
    0x31_y, // Register 03: Port A Control Register 1
    0x00_y, // Register 04: Port A Control Register 2
    0x31_y, // Register 05: Port B Control Register 1
    0x00_y, // Register 06: Port B Control Register 2
    0x79_y, // Register 07: Transmitter Control Register 1
    0x20_y, // Register 08: Transmitter Control Register 2
    0x01_y, // Register 09: Transmitter Control Register 3
    0x00_y, // Register 0A: SRC and DIT Status (Read-Only)
    0x00_y, // Register 0B: SRC and DIT Interrupt Mask Register
    0x00_y, // Register 0C: SRC and DIT Interrupt Mode Register
    0x08_y, // Register 0D: Receiver Control Register 1
    0x00_y, // Register 0E: Receiver Control Register 2
    0x22_y, // Register 0F: Receiver PLL1 Configuration Register 1
    0x00_y, // Register 10: Receiver PLL1 Configuration Register 2
    0x00_y, // Register 11: Receiver PLL1 Configuration Register 3
    0x00_y, // Register 12: Non-PCM Audio Detection Status Register (Read-Only)
    0x00_y, // Register 13: Receiver Status Register 1 (Read-Only)
    0x00_y, // Register 14: Receiver Status Register 2 (Read-Only)
    0x00_y, // Register 15: Receiver Status Register 3 (Read-Only)
    0x75_y, // Register 16: Receiver Interrupt Mask Register 1: RBTI, PARITY, VBIT, BPERR, UNLOCK (Channel::rxMask())
    0x01_y, // Register 17: Receiver Interrupt Mask Register 2: OSLIP
    0x02_y, // Register 18: Receiver Interrupt Mode Register 1
    0x00_y, // Register 19: Receiver Interrupt Mode Register 2
    0x00_y, // Register 1A: Receiver Interrupt Mode Register 3
    0x01_y, // Register 1B: General-Purpose Output 1 (GPO1) Control Register
    0x00_y, // Register 1C: General-Purpose Output 2 (GPO2) Control Register
    0x0E_y, // Register 1D: General-Purpose Output 3 (GPO3) Control Register
    0x09_y, // Register 1E: General-Purpose Output 4 (GPO4) Control Register
    0x00_y, // Register 1F: Q-Channel Sub-Code Data Register 1 (Read-Only), Bits[7:0], Control and Address
    0x00_y, // Register 20: Q-Channel Sub-Code Data Register 2 (Read-Only), Bits[15:8], Track
    0x00_y, // Register 21: Q-Channel Sub-Code Data Register 3 (Read-Only), Bits[23:16], Index
    0x00_y, // Register 22: Q-Channel Sub-Code Data Register 4 (Read-Only), Bits[31:24], Minutes
    0x00_y, // Register 23: Q-Channel Sub-Code Data Register 5 (Read-Only), Bits[39:32], Seconds
    0x00_y, // Register 24: Q-Channel Sub-Code Data Register 6 (Read-Only), Bits[47:40], Frame
    0x00_y, // Register 25: Q-Channel Sub-Code Data Register 7 (Read-Only), Bits[55:48], Zero
    0x00_y, // Register 26: Q-Channel Sub-Code Data Register 8 (Read-Only), Bits[63:56], AMIN
    0x00_y, // Register 27: Q-Channel Sub-Code Data Register 9 (Read-Only), Bits[71:64], ASEC
    0x00_y, // Register 28: Q-Channel Sub-Code Data Register 10 (Read-Only), Bits[79:72], AFRAME
    0x00_y, // Register 29: Burst Preamble PC High-Byte Status Register (Read-Only)
    0x00_y, // Register 2A: Burst Preamble PC Low-Byte Status Register (Read-Only)
    0x00_y, // Register 2B: Burst Preamble PD High-Byte Status Register (Read-Only)
    0x00_y, // Register 2C: Burst Preamble PD Low-Byte Status Register (Read-Only)
    0x02_y, // Register 2D: SRC Control Register 1
    0x00_y, // Register 2E: SRC Control Register 2
    0x00_y, // Register 2F: SRC Control Register 3
    0x00_y, // Register 30: SRC Control Register 4
    0x00_y, // Register 31: SRC Control Register 5
    0x00_y, // Register 32: SRC Ratio Readback Register (Read-Only)
    0x00_y, // Register 33: SRC Ratio Readback Register (Read-Only)
};

static lpc865::Ftm::Parameters const ftm0par{ .ps=3, .clks=1, .mod=0xFFFF
    , .ch = {
        { .mode=::Ftm::capturePos },    // BLS time stamping
        { .mode=::Ftm::compare },       // delay of the transmit block sequences
        { .mode=::Ftm::captureNeg },    // INTA time stamping
        { .mode=::Ftm::captureNeg },    // INTB time stamping
        { .mode=::Ftm::captureNeg },    // INTC time stamping
        { .mode=::Ftm::captureNeg }     // INTD time stamping
    }
};
static lpc865::Ftm::Parameters const ftm1par{ .ps=1, .clks=1, .sync=1, .mod=39999
    , .ch = {
        { .mode=::Ftm::pwmNeg, .inv=1 },
        { .mode=::Ftm::pwmNeg, .inv=1 },
        { .mode=::Ftm::pwmNeg, .inv=1 },
        { .mode=::Ftm::pwmNeg, .inv=1 },
    }
};

static Channel::Integration const i_channel[] = {
    { .in={ .addr = 0, .cpm = 0, .src_present=1 }, .irq=0, .tch=2, .rch=0, .init=srcInitData0 },
    { .in={ .addr = 1, .cpm = 0, .src_present=1 }, .irq=1, .tch=3, .rch=0, .init=srcInitData },
    { .in={ .addr = 2, .cpm = 0, .src_present=1 }, .irq=2, .tch=4, .rch=0, .init=srcInitData },
    { .in={ .addr = 3, .cpm = 0, .src_present=1 }, .irq=3, .tch=5, .rch=0, .init=srcInitData }
};

// The DMA descriptor table must be aligned to 512 bytes. Its own section, placed
// at the start of RAM by the linker script, avoids padding the rest of .bss.
alignas(512) [[gnu::section(".bss.dma_descs")]] static std::array<Dma::Descriptor, i_DMA0.max_channel+1> dma_descs;

static lpc865::Dma::Parameters const p_dma = {
    .descs = dma_descs.data()
};

// The clock tree only computes frequencies; it is told the FRO oscillator
// frequency that sysinit() in startup.cpp configures.
constexpr uint32_t froFrequency = 60000000;
static clocktree::ClockTree<Clocks> clktree{ Clocks::State{ .stateFRO = froFrequency } };
static Dma dma{ i_DMA0, nvicException(Connection::DMA0_DMA), p_dma };  // DMA controller driver
static Usart usart0{ i_USART0, nvicException(Connection::USART0_USART) };   // Host communication USART
static Usart usart1{ i_USART1, nvicException(Connection::USART1_USART) };   // Console mode receive USART (RX only)
static Usart usart2{ i_USART2, nvicException(Connection::USART2_USART) };   // Mode 3 remote control USART (TX only)
static Pint pint{ i_PINT, {                 // Pin interrupt driver
    nvicException(Connection::PINT_INT0), nvicException(Connection::PINT_INT1),
    nvicException(Connection::PINT_INT2), nvicException(Connection::PINT_INT3),
    nvicException(Connection::PINT_INT4), nvicException(Connection::PINT_INT5),
    nvicException(Connection::PINT_INT6), nvicException(Connection::PINT_INT7) } };
static Ftm ftm0{ i_FTM0, nvicException(Connection::FTM0_FTM), ftm0par };    // Wordclock phase measurements
static Ftm ftm1{ i_FTM1, nvicException(Connection::FTM1_FTM), ftm1par };    // Mode 2 remote control pulse generation
static Wkt wkt{ i_WKT, nvicException(Connection::WKT_WKT), {1, 0} };
void setServiceRequest(bool on);

static ServiceRequest svcreq{ setServiceRequest };  // REQ/ISP line and service request status
static SrcBus srcbus{ i_SPI0, dma };        // SRC4392 control communication via SPI0
static WordClock wclk{ i_SPI1, nvicException(Connection::SPI1_SPI), dma, i_SWM0, i_GPIO, i_IOCON };  // WCLK output via SPI1
static PhaseMeter phasemeter;               // Phase and frequency of the receivers
static Channel chan[4] = {
    { i_channel[0], srcbus, ftm0, pint, svcreq, phasemeter },
    { i_channel[1], srcbus, ftm0, pint, svcreq, phasemeter },
    { i_channel[2], srcbus, ftm0, pint, svcreq, phasemeter },
    { i_channel[3], srcbus, ftm0, pint, svcreq, phasemeter }
};
static Clkmgr clkmgr{pint, srcbus, 4, ftm0, 0, 1, phasemeter, chan};
// The WKT runs from the low power oscillator (CLKSEL = 1), nominally 10 kHz
// but with a wide tolerance; about one measurement per second is enough.
static ConsoleOutput consoleOut{ usart1, usart0, i_SWM0, chan };   // microphone console output to the host
static RemoteControl remote{ ftm1, usart0, consoleOut };   // Mode 2 remote control via FTM1 / MODx
static Pll pll{ phasemeter, remote };    // Mode 2 synchronization (direct command 3)
static PhantomMonitor phantom{ i_ADC0, wkt, 10000, svcreq, remote };
static RclkSource rclk{ chan };            // Channel driving RCLK with its RXCKO
static RclkMeter rclkMeter{ i_SYSCON, i_INPUTMUX, pint, 5, dma, ftm0, phasemeter };  // RCLK measurement: CLKOUT (TP9), PINT5, DMA 14
static BoardControl boardctl{ chan, svcreq, phantom, remote, phasemeter, pll, wclk, rclk, rclkMeter };

// Operational parameters for target mode I2C0: addresses 0x70..0x77; those
// without a callback (0x77 reserved) are NACKed.
static I2cTarget::Parameters const p_I2C0 = {
    .addr0 = 0x70,
    .dis1 = 1,
    .dis2 = 1,
    .dis3 = 1,
    .qmode = 1,
    .qual0 = 0x77,
    .callbacks = { &chan[0], &chan[1], &chan[2], &chan[3], &boardctl, &svcreq, &remote }
};

static I2cTarget i2c0{ i_I2C0, nvicException(Connection::I2C0_I2C), p_I2C0 };  // Host communication in target mode

void print(std::string_view buf) {
    do buf.remove_prefix(usart0.send(buf.data(), buf.size()));
    while (!buf.empty());
}

/** Drive the REQ/ISP line (PIO0_12): low while requesting service, else
 * released. It is never driven high, since the host uses it as ISP input. */
void setServiceRequest(bool on) {
    auto &gpio = *i_GPIO.registers;
    gpio.B[0].B_[12].set(0);
    if (on)
        gpio.DIRSET[0].set(1 << 12);
    else
        gpio.DIRCLR[0].set(1 << 12);
}

void setActivityLED(bool act) {
    i_GPIO.registers->B[1].B_[7].set(act);
}

int main() {
    i_GPIO.registers->DIRSET[1].set(1 << 7);

    print("AES42HAT\n");
    usart0.setReceiver(&remote);    // console input

    ChannelManagement mgmt{chan};
    mgmt.post();

    Handler::run();

    return 0;
}
