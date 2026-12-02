// Deep Sleep issues: address auto-provisioning state is lost, so it re-probes the factory address after each wake; ids already written into probes are in the probes and survive.
/* Soil moisture and temperature probe over RS485 / Modbus RTU (DFRobot SEN0600 and similar)
 *
 * Tested on hardware (2026-12-02) with one cheap unlabelled probe: reading, provision() of its
 * address, and fixBaud() rescuing it from 4800. Untested with OSPIT's probes.
 *
 * The probe answers function 0x03 with two consecutive holding registers: moisture first, then
 * temperature, both scaled by ten. Temperature is signed two's complement; moisture is not. This
 * is what OSPIT's modbr.lua reads (`string.char(node, 0x03, 0, 0, 0, 2)`, then `h_raw/10` and a
 * sign-corrected `t_raw/10`), and this class is a direct port of that reading.
 *
 * ---------------------------------------------------------------------------------------------
 * Register order - the sketch must say, per probe
 *
 * Not every probe sold as "RS485 soil moisture" agrees on the order. The first one tried on
 * hardware (2026-11-28, a cheap unlabelled probe) put TEMPERATURE first: in air it read
 * raw=293,34, i.e. 29.3C beside an SHT at 30.6C and 3.4% moisture, and in warm water the moisture
 * landed in the temperature slot and failed validation. OSPIT's probes put moisture first.
 *
 * It cannot be detected. The two ranges (moisture 0..1000, temperature -400..850) overlap almost
 * entirely, so the numbers alone cannot say. And the probe cannot be asked: System_RS485::scan()
 * found only "illegal function" from both Modbus identification functions (0x11, 0x2B), and
 * nothing in its registers that identifies it. So the order is a constructor argument with NO default, and the
 * old constructor is deleted - a sketch that does not choose does not compile. It is per probe,
 * not a build flag, so a bus can mix the two kinds.
 *
 * To tell which you have, turn on SENSOR_SOILMODBUS_DEBUG and put the probe in water: the raw
 * value that heads towards 1000 (100%) is moisture. In air, the one close to the air temperature
 * (x10) is temperature.
 *
 * ---------------------------------------------------------------------------------------------
 * Baud rate - fixed on the way in
 *
 * Some probes ship at 4800 baud (a friend's Slicetex, 2026-12-02), and a bus at 9600 does not
 * hear them at all. So when provision() finds nothing at the factory id it tries again at
 * SENSOR_SOILMODBUS_SLOW_BAUD, and if a probe answers, sets it to 9600. Probes store the speed in
 * different places AND different encodings - OSPIT/Slicetex a code at 0x07D1 (2 = 9600), the cheap
 * one hex digits at 0x0031 (0x9600) - and writing one encoding into the other probe's register
 * would leave it at a speed nobody tries. So the register is chosen by READING it: the one that
 * says the speed the probe just answered at (1 or 0x4800) is the one, and that also confirms the
 * encoding. If neither does, nothing is written. Only for a bus configured at 9600, the one speed
 * whose encodings we know.
 *
 * ---------------------------------------------------------------------------------------------
 * Address register - found, not chosen
 *
 * Probe families also disagree on where they keep their own slave id. OSPIT's write it to 0x07D0
 * (SENSOR_SOILMODBUS_IDREGISTER). The cheap unlabelled one keeps it at 0x0030, with the baud rate
 * at 0x0031 stored as hex digits (9600 reads 0x9600) - found with scan() on 2026-12-02 after a
 * manual for it turned up; 0x07D0 answers "illegal address". Unlike the register order this CAN
 * be detected: an unprovisioned probe is answering to the factory id, so its address register is
 * the one that reads back as the factory id. provision() tries 0x07D0 then 0x0030, and falls back
 * to 0x07D0 if neither reads back.
 *
 * One instance per probe, each with its own slave id, all sharing one System_RS485 - which is the
 * point of RS485 being multi-drop. That differs from Sensor_UltrasonicModbus, which is enabled by
 * SENSOR_ULTRASONIC_SLAVE_ID because a node has one of those; here a node has one per irrigation
 * sector, so the ids are constructor arguments and SENSOR_SOILMODBUS_WANT turns the class on.
 *
 *   System_RS485* rs485 = new System_RS485(&Serial2);
 *   frugal_iot.sensors->add(new Sensor_SoilModbus("soilmodbus1", "Sector 1", 2, Sensor_SoilModbus::MOISTURE_FIRST, rs485, true));
 *   frugal_iot.sensors->add(new Sensor_SoilModbus("soilmodbus2", "Sector 2", 3, Sensor_SoilModbus::TEMP_FIRST, rs485, true));
 *
 * A probe that does not answer publishes "nan" on both outputs rather than leaving stale readings
 * standing - see "Invalid readings" in CLAUDE.md. That is the same signal OSPIT carries as -127,
 * and it is what lets a control skip a sector whose probe is missing by asking isValid() rather
 * than comparing against a magic number. The bus's retry backoff means an absent probe costs one
 * 2s stall per SYSTEM_MODBUS_RETRY_CYCLES cycles, not one every cycle.
 *
 * ---------------------------------------------------------------------------------------------
 * Slave addresses, and why they cannot be discovered
 *
 * This is the opposite problem to the DS18B20's. A 1-Wire probe carries a factory-unique 64-bit
 * ROM id and the bus has a search primitive, so ids are DISCOVERED and can never collide. A
 * Modbus slave address is ASSIGNED, every probe ships with the same one (1), and there is no
 * enumeration and no readable unique id. Three fresh probes therefore all answer address 1, reply
 * on top of each other, and produce CRC failures rather than three readings.
 *
 * So the addresses have to be written, one probe at a time, and SENSOR_SOILMODBUS_AUTOPROVISION
 * does that automatically - see provision(). Note the consequence for the ids you choose:
 *
 *   DO NOT GIVE A PROBE THE FACTORY DEFAULT ADDRESS. Number them from 2 upward and leave 1
 *   meaning "not yet provisioned", or a provisioned probe is indistinguishable from a new one.
 *
 * Build flags:
 *   SENSOR_SOILMODBUS_WANT      - REQUIRED. Enables this class, and SYSTEM_MODBUS_WANT with it.
 *   SENSOR_SOILMODBUS_REGISTER  (0x0000) - first of the two registers
 *   SENSOR_SOILMODBUS_AUTOPROVISION - opt in to automatic address assignment (see provision())
 *   SENSOR_SOILMODBUS_FACTORY_ID (1) - the address an unprovisioned probe answers to
 *   SENSOR_SOILMODBUS_IDREGISTER (0x07D0) - holding register holding the probe's own address
 *   SENSOR_SOILMODBUS_IDREGISTER_ALT (0x0030) - the other place a probe may keep it - see above
 *   SENSOR_SOILMODBUS_SLOW_BAUD (4800) - the other speed provision() looks for a probe at
 *   SENSOR_SOILMODBUS_GAP_MS (1000) - quiet time before each request while provisioning
 *   SENSOR_SOILMODBUS_DEBUG     - Serial debug output
 * Bus wiring and the SYSTEM_RS485_* flags are documented in system/modbus.h.
 *
 * Outputs published to MQTT:
 *   <id>/humidity     - volumetric water content, %
 *   <id>/temperature  - degrees C
 */

#ifndef SENSOR_SOILMODBUS_H
#define SENSOR_SOILMODBUS_H

#include "_settings.h"

#ifdef SENSOR_SOILMODBUS_WANT

#include "sensor/sensor.h"
#include "system/modbus.h"

#ifndef SENSOR_SOILMODBUS_REGISTER
  #define SENSOR_SOILMODBUS_REGISTER 0x0000
#endif
#ifndef SENSOR_SOILMODBUS_FACTORY_ID
  #define SENSOR_SOILMODBUS_FACTORY_ID 1
#endif
#ifndef SENSOR_SOILMODBUS_IDREGISTER
  // Where this class of probe keeps its own slave address. Same register OSPIT writes in
  // modb-set-nodeid.lua ("local TARGET_REG = 0x07D0", function code 0x06).
  #define SENSOR_SOILMODBUS_IDREGISTER 0x07D0
#endif
#ifndef SENSOR_SOILMODBUS_GAP_MS
  /* Between the transactions of provision() and fixBaud(). The cheap probe ignores any request
   * that arrives too soon after its own reply: ~15ms at 9600, but MORE than 100ms at 4800
   * (2026-12-02) - which looked for four rounds of diagnostics like "ignores writes at 4800".
   * Both run only when a probe is being fitted, so a generous gap costs nothing.
   */
  #define SENSOR_SOILMODBUS_GAP_MS 1000
#endif
#ifndef SENSOR_SOILMODBUS_SLOW_BAUD
  #define SENSOR_SOILMODBUS_SLOW_BAUD 4800
#endif
#ifndef SENSOR_SOILMODBUS_IDREGISTER_ALT
  // Where the cheap unlabelled probe keeps it (its manual, section 8.1; confirmed by scan())
  #define SENSOR_SOILMODBUS_IDREGISTER_ALT 0x0030
#endif

#include <vector>

class Sensor_SoilModbus : public Sensor {
  public:
    // Which of the probe's two registers holds which value - see "Register order" in the header comment
    enum Order : uint8_t { MOISTURE_FIRST, TEMP_FIRST };
    Sensor_SoilModbus(const char* const id, const char * const name, uint8_t slave_id, Order order,
      System_RS485* bus, const bool retain, uint16_t reg = SENSOR_SOILMODBUS_REGISTER);
    /* The constructor before 2026-11-28, without an Order. Deleted rather than defaulted: probes
     * disagree on the order, a cheap one cannot be asked, and the wrong guess publishes plausible
     * numbers. If the compiler sent you here, add Sensor_SoilModbus::MOISTURE_FIRST or
     * Sensor_SoilModbus::TEMP_FIRST after the slave id - the header comment says how to tell.
     */
    Sensor_SoilModbus(const char* const id, const char * const name, uint8_t slave_id,
      System_RS485* bus, const bool retain, uint16_t reg = SENSOR_SOILMODBUS_REGISTER) = delete;
    // Its own outputs rather than a shared temperature+humidity base - see "There is no
    // Sensor_HT" in CLAUDE.md
    OUTfloat* humidity;
    OUTfloat* temperature;
    /* Give the probe currently answering at the factory address THIS sensor's slave id.
     *
     * Returns false if nothing answered there, or the write failed. Safe to call at any time -
     * the transaction is addressed to the factory id, so a probe that already has its own address
     * is not touched.
     *
     * "Exactly one probe at the factory address" needs no counting: two probes sharing an address
     * answer simultaneously and wreck the frame, so a read that SUCCEEDS there is itself the proof
     * that only one is listening. That is why this starts with a read.
     */
    bool provision();
    /* Print everything the probe at this sensor's slave id says about itself - see
     * System_RS485::scan(). Blocking, ~25s: for a one-off after frugal_iot.setup(). A probe not
     * yet provisioned is still at the factory id, so scan the bus at that id instead.
     */
    void scan() { modbus.scan(); }
  protected:
    System_Modbus modbus; // This probe as an addressed slave on the shared bus
    // powerPins() applies to the shared RS485 bus, not to this slave - see system/interface.h
    System_Interface* powerInterface() override { return modbus.bus(); }
    uint8_t slave_id;     // Kept here too - provision() needs it, and it is what gets written
    Order order;
    uint16_t reg;
    /* Every probe constructed, in construction order - which is the order sectors were added, and
     * so the order a person plugs probes in. Only used by autoProvision().
     */
    static std::vector<Sensor_SoilModbus*> all;
    static uint8_t provision_countdown; // Rate-limits the probe of the factory address
    /* Assign an address to at most one probe per call, to the FIRST sensor that has no probe.
     *
     * So the field procedure is "plug the probes in in order": connect sector 2's probe, wait,
     * connect sector 3's, wait. Replacing a failed probe works without thinking about it, because
     * a bus with one dead sector has exactly one sensor waiting and the new probe is the only one
     * at the factory address.
     *
     * Only compiled in under SENSOR_SOILMODBUS_AUTOPROVISION. It writes to the user's hardware,
     * and a node whose addresses were set deliberately should not have them changed behind its
     * back, so it is opt-in rather than opt-out.
     */
    static void autoProvision();
    uint16_t findIdRegister(); // Which register the probe at the factory id keeps its id in
    /* Look for a probe at the factory id at SENSOR_SOILMODBUS_SLOW_BAUD, and if one is there and
     * its baud register is one we recognise, set it to the bus's speed. True if it then answers
     * at the factory id at the bus's speed. See "Baud rate" in the header comment.
     */
    bool fixBaud();
    void setup() override;
    void readValidateConvertSet() override;
    bool validate(float humy, float temp);
    void dispatch(System_Message &msg) override;
    void captiveLines(AsyncResponseStream* response) override;
};

#endif // SENSOR_SOILMODBUS_WANT
#endif // SENSOR_SOILMODBUS_H
