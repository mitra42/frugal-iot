// Deep Sleep issues: `connected` and `retry_countdown` are lost, so a silent slave costs a full 2s timeout again on the first read after each wake.
/* Frugal IoT - Modbus RTU over RS485
 * 
 * NOTE - AS OF 2026-08-03 THIS IS UNTESTED CODE
 *
 * Two classes, split the same way as System_I2C is split from the TwoWire bus it is given:
 *
 *   System_RS485  - the physical connection: one UART, its rx/tx pins, and the half-duplex
 *                   transceiver's direction pins. Owns the single ModbusMaster instance.
 *                   One of these per transceiver; share it between every device on the bus.
 *   System_Modbus - one addressed slave on that bus. Holds the slave id, tracks whether the
 *                   device is answering, and is what a sensor keeps as a member - compare
 *                   Sensor_ms5803's `System_I2C interface;`.
 *
 * RS485 is multi-drop, so several System_Modbus (different slave ids) can share one
 * System_RS485. The slave id is re-bound before each transaction, which is cheap -
 * ModbusMaster::begin() only sets _u8MBSlave/_serial and leaves the callbacks alone.
 * Keeping one ModbusMaster per bus rather than per device also matters for RAM: each
 * instance carries two uint16_t[64] buffers, 256 bytes.
 *
 * Wiring:
 *   transceiver RO  -> SYSTEM_RS485_RX_PIN   (ESP receives)
 *   transceiver DI  -> SYSTEM_RS485_TX_PIN   (ESP transmits)
 *   transceiver DE  -> SYSTEM_RS485_DE_PIN   (driver enable,   active HIGH)
 *   transceiver RE  -> SYSTEM_RS485_RE_PIN   (receiver enable, active LOW)
 * Most breakouts tie DE and RE together - define DE only. Boards with automatic direction
 * control need neither: leave both undefined and no direction switching is done.
 *
 * Required library - this file is a thin wrapper around it, all the Modbus RTU framing, CRC
 * and timeout handling is theirs:
 *   https://github.com/4-20ma/ModbusMaster  - Copyright (c) Doc Walker, Apache-2.0 licence
 *   (also at https://registry.platformio.org/libraries/4-20ma/ModbusMaster)
 *
 * Build flags:
 *   SYSTEM_MODBUS_WANT           - REQUIRED. Derived in _settings.h from any sensor that
 *                                  needs Modbus (e.g. SENSOR_ULTRASONIC_SLAVE_ID).
 *   SYSTEM_RS485_RX_PIN          - REQUIRED, and
 *   SYSTEM_RS485_TX_PIN          - REQUIRED. Constructor defaults for the UART pins.
 *   SYSTEM_RS485_DE_PIN  (PIN_NONE)  - PIN_NONE = transceiver switches direction itself
 *   SYSTEM_RS485_RE_PIN  (PIN_NONE)  - PIN_NONE = tied to DE
 *   SYSTEM_RS485_BAUD    (9600)
 *   SYSTEM_MODBUS_RETRY_CYCLES (10) - see "Timing" below
 *   SYSTEM_MODBUS_DEBUG          - Serial debug output
 *
 * Timing
 * ──────
 * ModbusMaster's response timeout is `static const uint16_t ku16MBResponseTimeout = 2000`
 * - compile-time, with no setter - so a slave that does not answer costs a full 2 s inside
 * loop(). That is fine for a device that is really there (the watchdog is 180 s), but it
 * would be paid on every read cycle for a device that is absent or miswired.
 *
 * So System_Modbus tracks `connected`. After a failed transaction it skips the next
 * SYSTEM_MODBUS_RETRY_CYCLES read attempts entirely rather than blocking on each, then
 * tries once more. A device that is powered up later, or reconnected, is therefore picked
 * up automatically, at a cost of one 2 s stall per SYSTEM_MODBUS_RETRY_CYCLES cycles
 * instead of one per cycle.
 */

#ifndef SYSTEM_MODBUS_H
#define SYSTEM_MODBUS_H

#include "_settings.h"

#ifdef SYSTEM_MODBUS_WANT

#include <Arduino.h>
#include <ModbusMaster.h>  // https://registry.platformio.org/libraries/4-20ma/ModbusMaster
#include "system/interface.h"

#if !defined(SYSTEM_RS485_RX_PIN) || !defined(SYSTEM_RS485_TX_PIN)
  #error "Modbus is enabled but the RS485 UART pins are not set - define SYSTEM_RS485_RX_PIN and SYSTEM_RS485_TX_PIN in platformio.ini"
#endif

#ifndef SYSTEM_RS485_DE_PIN
  #define SYSTEM_RS485_DE_PIN PIN_NONE
#endif
#ifndef SYSTEM_RS485_RE_PIN
  #define SYSTEM_RS485_RE_PIN PIN_NONE
#endif
#ifndef SYSTEM_RS485_BAUD
  #define SYSTEM_RS485_BAUD 9600
#endif
#ifndef SYSTEM_MODBUS_RETRY_CYCLES
  #define SYSTEM_MODBUS_RETRY_CYCLES 10
#endif
#ifndef SYSTEM_MODBUS_SCAN_TIMEOUT_MS
  #define SYSTEM_MODBUS_SCAN_TIMEOUT_MS 200 // Per request in System_RS485::scan() - a reply at 9600 baud is ~10ms
#endif
#ifndef SYSTEM_MODBUS_SCAN_GAP_MS
  // Between requests in scan(). A cheap soil probe (2026-11-28) ignored every request sent ~15ms
  // after its last reply, so every second register in a sweep came back silent.
  #define SYSTEM_MODBUS_SCAN_GAP_MS 100
#endif

/* The pins that switch power to the bus - the transceiver and, on most installations, the probes
 * on it too. An RS485 probe is typically fed from the same pair of wires that carry the data, so
 * there is one rail for the whole bus rather than one per slave; a board that really does switch
 * each probe separately should leave these undefined and use each sensor's own powerPins().
 */
#ifndef SYSTEM_RS485_POWER3v3_PIN
  #define SYSTEM_RS485_POWER3v3_PIN PIN_NONE
#endif
#ifndef SYSTEM_RS485_POWER0_PIN
  #define SYSTEM_RS485_POWER0_PIN PIN_NONE
#endif

// One physical RS485 connection - UART plus transceiver. Share between devices on the bus.
class System_RS485 : public System_Interface {
  public:
    System_RS485(HardwareSerial* serial,
      uint8_t rx_pin = SYSTEM_RS485_RX_PIN, uint8_t tx_pin = SYSTEM_RS485_TX_PIN,
      uint8_t de_pin = SYSTEM_RS485_DE_PIN, uint8_t re_pin = SYSTEM_RS485_RE_PIN,
      uint32_t baud = SYSTEM_RS485_BAUD);
    void initialize() override;  // Idempotent - every device on the bus calls it from its own setup()
    /* Also releases the UART pins, and always reports the bus as needing initialize() again.
     * With the transceiver on a switched rail, a TX idling HIGH (and a pulled-up RX) would
     * back-power it through its input diodes while the rail is "off" - see SYSTEM_RELEASE_PINS in
     * system/power.h for the same problem on a board not using RS485.
     */
    bool powerDown() override;
    // Blocking. Returns true on success, after which responseBuffer() holds the values.
    bool readHoldingRegisters(uint8_t slave_id, uint16_t reg, uint16_t count);
    /* Modbus function 0x06, write one holding register. Blocking, true on success.
     *
     * Deliberately on the BUS rather than on System_Modbus: the one thing anybody writes to a
     * probe of this kind is its own slave address, and that transaction is addressed to whatever
     * the probe answers to now, not to the id it is about to have. See
     * Sensor_SoilModbus::provision().
     */
    bool writeSingleRegister(uint8_t slave_id, uint16_t reg, uint16_t value);
    uint16_t responseBuffer(uint8_t i);
    uint8_t lastResult() { return last_result; }
    /* Print everything a slave will say about itself - for identifying an unlabelled probe.
     *
     * Tries the two standard identification functions (0x11 Report Server ID, 0x2B/0x0E Read
     * Device Identification), which ModbusMaster does not implement, then reads holding registers
     * 0x0000-0x003F, 0x0100-0x0107, 0x0200-0x0207 and 0x07D0-0x07D7 and input registers 0x0000-0x001F one at a time, printing
     * the value, the exception, or "-" for silence. The pattern of which registers exist is a
     * fingerprint for telling probe families apart when there is no model number to read.
     *
     * Sends its own frames with a SYSTEM_MODBUS_SCAN_TIMEOUT_MS wait, rather than going through
     * ModbusMaster, whose fixed 2s timeout would make a sweep of mostly-silent registers take
     * minutes. Blocking - for a one-off in setup(), not for loop().
     */
    void scan(uint8_t slave_id);
    /* Talk at another speed for a while, e.g. to rescue a probe that shipped at 4800 - see
     * Sensor_SoilModbus::fixBaud(). The configured `baud` is untouched, so a power cycle of the
     * bus (initialize() again) comes back at it; restoreBaud() goes back to it without one.
     */
    void setBaud(uint32_t b);
    /* One raw request/response, bypassing ModbusMaster: appends the CRC (frame needs len+2 bytes
     * of room), returns the bytes received (0 = silence). For scan(), and public for diagnosing
     * a probe ModbusMaster cannot - it discards a reply it does not understand, so a probe
     * answering at another speed looks the same as one that ignored us.
     */
    uint8_t rawTransaction(uint8_t* frame, uint8_t len, uint8_t* resp, uint8_t maxlen,
      uint16_t timeout_ms = SYSTEM_MODBUS_SCAN_TIMEOUT_MS);
    void restoreBaud() { setBaud(baud); }
    uint32_t baud; // The configured speed - public so a probe can check what it should be set to
  protected:
    ModbusMaster node; // One per bus - re-bound to a slave id before each transaction
    HardwareSerial* serial;
    uint8_t rx_pin;
    uint8_t tx_pin;
    uint8_t de_pin;
    uint8_t re_pin;
    uint8_t last_result = 0;
    void txEnable(bool on);
    void scanOne(uint8_t slave_id, uint8_t fn, uint16_t reg);
    // ModbusMaster's callbacks are plain void(*)() with nowhere to pass an instance, so the
    // bus currently mid-transaction is parked in a static that the two trampolines read.
    // Safe with more than one bus because readHoldingRegisters() sets it around each - and
    // only each - blocking transaction.
    static System_RS485* transacting;
    static void preTransmission();
    static void postTransmission();
};

// One addressed slave on a System_RS485. Held by value as a member of the sensor that uses it.
class System_Modbus {
  public:
    System_Modbus(uint8_t slave_id, System_RS485* bus);
    void initialize();  // Brings up the underlying bus
    // True while the slave is answering. False suppresses most transactions - see "Timing".
    bool connected = false;
    // Cycles still to skip before retrying a silent slave. Set to SYSTEM_MODBUS_RETRY_CYCLES by
    // a failed read, so a caller can tell "asked, no answer" from "not asked this cycle".
    uint8_t retry_countdown = 0;
    // Read one holding register into *value. False if the read failed or was skipped.
    bool readRegister(uint16_t reg, uint16_t* value);
    /* Read `count` consecutive holding registers into out[0..count-1].
     *
     * One transaction, not `count` of them - which matters beyond speed when the registers are
     * related: reading a probe's humidity and temperature separately can pair a value from one
     * moment with a value from another, and doubles the bus time on a multi-drop line.
     * `count` is bounded by ModbusMaster's 64-register response buffer.
     */
    bool readRegisters(uint16_t reg, uint16_t count, uint16_t* out);
    /* The shared bus this slave sits on.
     *
     * Exposed because a transaction addressed to something OTHER than this slave id is
     * occasionally the point - Sensor_SoilModbus::provision() talks to whatever answers at the
     * factory address in order to turn it into this slave.
     */
    System_RS485* bus() { return _bus; }
    void scan(); // System_RS485::scan() of this slave's id
  protected:
    uint8_t slave_id;
    System_RS485* _bus;
};

#endif // SYSTEM_MODBUS_WANT
#endif // SYSTEM_MODBUS_H
