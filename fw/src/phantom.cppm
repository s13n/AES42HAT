/** @file
 * Measurement of the phantom voltages.
 *
 * @addtogroup AES42HAT_phantom
 * @ingroup AES42HAT
 * @{
 */

module;
#include <cstdint>
export module phantom;
import handler;
import wkt_drv;
import lpc8.ADC;
import svcreq;
import remote;

/** Periodic measurement of the phantom voltages of all channels.
 *
 * Each channel's phantom voltage (at the centre tap of the output
 * transformer) reaches an ADC input through a divider of 48.7 kOhm and
 * 12 kOhm: PVA..PVD on ADC_0..ADC_3. The wake-up timer triggers a
 * measurement about once per second; it runs in thread context, as a
 * Handler: one software triggered conversion sequence over the four
 * channels, polled for completion (a few microseconds).
 *
 * The result is kept as an 8-bit value per channel in units of 0.1 V
 * (0..25.5 V). Its accuracy is limited by the ADC reference (VDDA, from the
 * switchmode regulator) and the divider tolerances; it is meant for
 * detecting faults, not for precise measurement.
 *
 * Where phantom power is switched on by the controller, the voltage is
 * checked against 10 V +/- 0.5 V (AES42); a deviation sets PHANTOM_FAULT in
 * the channel's service request detail byte. The first measurements after
 * switching on are skipped, to let the voltage settle.
 *
 * Mode 2 remote control pulses raise the voltage to 12 V. A channel is
 * therefore only measured while it is quiet (in a break between remote control
 * blocks); otherwise its previous value is kept, and the measurement is
 * repeated after a few milliseconds.
 */
export class PhantomMonitor : public Handler {
public:
    static constexpr unsigned channels = 4;

    void act() override;

    /** Latest measurement of channel ch in units of 0.1 V. */
    uint8_t voltage(unsigned ch) const { return ch < channels ? voltage_[ch] : 0; }

    /** Set whether the voltage of channel ch is expected to be present.
     * May be called from interrupt context. */
    void expect(unsigned ch, bool on);

    /** Number of measurements done so far. */
    uint32_t count() const { return count_; }

    /** Initialize and calibrate the ADC, and start periodic measurement.
     * @param period Wake-up timer count between measurements.
     */
    PhantomMonitor(lpc8::ADC::Intgr const &adc, lpc865::Wkt &wkt, uint32_t period, ServiceRequest &sr, RemoteControl &remote);

private:
    lpc8::ADC::Intgr const &adc_;
    lpc865::Wkt &wkt_;
    ServiceRequest &sr_;
    RemoteControl &remote_;
    uint32_t period_;
    uint32_t count_ = 0;
    uint8_t retries_ = 0;           //!< Measurements repeated because a channel wasn't quiet
    uint8_t volatile voltage_[channels] = {};
    bool volatile expected_[channels] = {};     //!< Phantom power switched on by the controller
    uint8_t volatile settle_[channels] = {};    //!< Measurements to skip before checking
};

//!@}
