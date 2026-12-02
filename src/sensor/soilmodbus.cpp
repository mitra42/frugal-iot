/* Soil moisture and temperature probe over RS485 / Modbus RTU - see soilmodbus.h */

#include "sensor/soilmodbus.h" // Includes _settings.h, and is a no-op unless the WANT flag is set

#ifdef SENSOR_SOILMODBUS_WANT

#include <Arduino.h>
#include "Frugal-IoT.h" // For frugal_iot

#define SENSOR_SOILMODBUS_COUNT 2 // Moisture and temperature, consecutive - which first is `order`

Sensor_SoilModbus::Sensor_SoilModbus(const char* const id, const char * const name, uint8_t slave_id,
  Order order, System_RS485* bus, const bool retain, uint16_t reg)
  : Sensor(id, name, retain),
    humidity(new OUTfloat(id, "humidity", "Soil Moisture", 0, 1, IO_DEFAULTS(soilmodbus_humidity), false)),
    temperature(new OUTfloat(id, "temperature", "Soil Temperature", 0, 1,
      IO_DEFAULTS(soilmodbus_temperature), false)),
    modbus(slave_id, bus),
    slave_id(slave_id),
    order(order),
    reg(reg)
  {
    humidity->unit = "%";
    temperature->unit = "C";
    outputs.push_back(humidity);
    outputs.push_back(temperature);
    all.push_back(this); // Construction order is the order probes get provisioned - see the header
  }

std::vector<Sensor_SoilModbus*> Sensor_SoilModbus::all;
uint8_t Sensor_SoilModbus::provision_countdown = 0;

void Sensor_SoilModbus::setup() {
  Sensor::setup();
  modbus.initialize(); // Idempotent - every probe on this bus calls it
}

/* Plausibility only - the probe reports no status of its own, so a failed transaction is the
 * main signal and this catches a reply that arrived but cannot be real. Ranges come from the
 * schema rather than being invented here.
 */
bool Sensor_SoilModbus::validate(float humy, float temp) {
  return (humy >= 0.0f) && (humy <= 100.0f)
      && (temp >= -40.0f) && (temp <= 85.0f); // Datasheet operating range for this class of probe
}

/* Where the probe at the factory address keeps its own slave id.
 *
 * Probe families disagree (see "Address register" in the header), and the one that holds it is
 * the one that reads back as the factory id - the probe is, by definition, answering to that id
 * right now. Falls back to SENSOR_SOILMODBUS_IDREGISTER when none reads back, which is what
 * provision() did before there were two candidates, in case a family's register is write-only.
 */
uint16_t Sensor_SoilModbus::findIdRegister() {
  static const uint16_t candidates[] = { SENSOR_SOILMODBUS_IDREGISTER, SENSOR_SOILMODBUS_IDREGISTER_ALT };
  uint16_t found = SENSOR_SOILMODBUS_IDREGISTER;
  bool matched = false;
  for (uint8_t i = 0; (i < (sizeof(candidates) / sizeof(candidates[0]))) && !matched; i++) {
    delay(SENSOR_SOILMODBUS_GAP_MS); // Some probes ignore a request sent right after their reply
    if (modbus.bus()->readHoldingRegisters(SENSOR_SOILMODBUS_FACTORY_ID, candidates[i], 1)
        && (modbus.bus()->responseBuffer(0) == SENSOR_SOILMODBUS_FACTORY_ID)) {
      found = candidates[i];
      matched = true;
    }
  }
  #ifdef SENSOR_SOILMODBUS_DEBUG
    Serial.print(id); Serial.print(F(": address register 0x")); Serial.print(found, HEX);
    Serial.println(matched ? F("") : F(" (guessed - nothing read back the factory id)"));
  #endif
  return found;
}


/* This provisions a probe - it takes a probe at the default factory address of 1 and 
   sets it to this probe's id by trying the various registeres that get used for this.
   It will only work if there is exactly 1 probe attached still with the factory address (1)

   If you ever need to unset that address (e.g. for retesting)
   note it will report 0xE0 because the probe answers from its new address
   rs485->writeSingleRegister(2, 0x30, 1);  // Some probes use 0x30 as address
   rs485->writeSingleRegister(2, 0x7D0, 1); // Some use 0x7D0
*/

/* Where each family keeps its speed, what it reads at SENSOR_SOILMODBUS_SLOW_BAUD, and what to
 * write for 9600. A register is only written after reading back its `slow` value.
 */
struct SoilModbusBaudRegister { uint16_t reg; uint16_t slow; uint16_t fast; };
static const SoilModbusBaudRegister baud_registers[] = {
  { 0x07D1, 1, 2 },           // OSPIT/Slicetex: a code. 2 = 9600 from mbpoll notes; 1 = 4800 assumed
  { 0x0031, 0x4800, 0x9600 }, // The cheap probe: the digits of the speed, as hex (scan, 2026-12-02)
};

bool Sensor_SoilModbus::fixBaud() {
  bool fixed = false;
  System_RS485* bus = modbus.bus();
  if (bus->baud == 9600) { // The only speed whose encodings are in baud_registers
    bus->setBaud(SENSOR_SOILMODBUS_SLOW_BAUD);
    delay(SENSOR_SOILMODBUS_GAP_MS);
    if (bus->readHoldingRegisters(SENSOR_SOILMODBUS_FACTORY_ID, reg, SENSOR_SOILMODBUS_COUNT)) {
      Serial.print(id); Serial.print(F(": a probe is answering at ")); Serial.print(SENSOR_SOILMODBUS_SLOW_BAUD);
      Serial.println(F(" baud"));
      bool matched = false;
      for (uint8_t i = 0; (i < (sizeof(baud_registers) / sizeof(baud_registers[0]))) && !matched; i++) {
        delay(SENSOR_SOILMODBUS_GAP_MS);
        const bool read = bus->readHoldingRegisters(SENSOR_SOILMODBUS_FACTORY_ID, baud_registers[i].reg, 1);
        Serial.print(id); Serial.print(F(": baud register 0x")); Serial.print(baud_registers[i].reg, HEX);
        if (read && (bus->responseBuffer(0) == baud_registers[i].slow)) {
          matched = true;
          // Printed before the write, or SYSTEM_MODBUS_DEBUG's line lands in the middle of it
          Serial.print(F(" reads 0x")); Serial.print(baud_registers[i].slow, HEX);
          Serial.print(F(", setting it to 0x")); Serial.println(baud_registers[i].fast, HEX);
          delay(SENSOR_SOILMODBUS_GAP_MS);
          // Result ignored, as with the address: the acknowledgement may come at the NEW speed
          bus->writeSingleRegister(SENSOR_SOILMODBUS_FACTORY_ID, baud_registers[i].reg, baud_registers[i].fast);
        } else if (read) {
          Serial.print(F(" reads 0x")); Serial.print(bus->responseBuffer(0), HEX); Serial.println(F(" - not ours"));
        } else {
          Serial.println(F(" not readable"));
        }
      }
      if (!matched) {
        Serial.print(id); Serial.println(F(": no baud register we recognise, left it alone"));
      }
      bus->restoreBaud();
      if (matched) {
        delay(SENSOR_SOILMODBUS_GAP_MS);
        fixed = bus->readHoldingRegisters(SENSOR_SOILMODBUS_FACTORY_ID, reg, SENSOR_SOILMODBUS_COUNT);
        Serial.print(id);
        Serial.println(fixed ? F(": probe now answering at 9600 baud")
                             : F(": probe not answering at 9600 baud yet - it may need a power cycle"));
      }
    } else {
      bus->restoreBaud();
    }
  }
  return fixed;
}

bool Sensor_SoilModbus::provision() {
  bool done = false;
  if (slave_id == SENSOR_SOILMODBUS_FACTORY_ID) {
    // Nothing to do, and doing it would be indistinguishable from doing nothing - see the header
    Serial.print(id); Serial.println(F(": slave id is the factory default, cannot provision"));
  } else {
    // The read is the test for "exactly one probe is listening there" - two would collide
    // ... or, failing that, a probe still at its shipped speed that fixBaud() could bring to ours
    if (!modbus.bus()->readHoldingRegisters(SENSOR_SOILMODBUS_FACTORY_ID, reg, SENSOR_SOILMODBUS_COUNT)
        && !fixBaud()) {
      // fixBaud() has said what it found if it found anything; this is for a truly empty bus
      #ifdef SENSOR_SOILMODBUS_DEBUG
        Serial.print(id); Serial.println(F(": no probe to provision"));
      #endif
    } else {
      const uint16_t idreg = findIdRegister();
      delay(SENSOR_SOILMODBUS_GAP_MS);
      /* The write's own result is not the test. The cheap probe takes the new id at once and
       * acknowledges FROM it, so ModbusMaster - expecting the factory id - discards the reply as
       * 0xE0 (invalid slave id) although the write worked (2026-12-02). Others may only change
       * after a power cycle. So: write, then ask at the new id.
       */
      const bool written = modbus.bus()->writeSingleRegister(SENSOR_SOILMODBUS_FACTORY_ID, idreg, slave_id);
      const uint8_t write_result = modbus.bus()->lastResult(); // The read below overwrites it
      delay(SENSOR_SOILMODBUS_GAP_MS);
      done = modbus.bus()->readHoldingRegisters(slave_id, reg, SENSOR_SOILMODBUS_COUNT);
      Serial.print(id);
      if (done) {
        Serial.print(F(": provisioned a probe as slave ")); Serial.println(slave_id);
        // Read it next cycle, rather than sitting out the backoff from the reads that failed
        modbus.connected = true;
        modbus.retry_countdown = 0;
      } else if (written) {
        Serial.print(F(": a probe took slave id ")); Serial.print(slave_id);
        Serial.println(F(" but is not answering there yet - it may need a power cycle"));
      } else {
        Serial.print(F(": a probe answered at the factory address but would not take a new id, result 0x"));
        Serial.println(write_result, HEX);
      }
    }
  }
  return done;
}

#ifdef SENSOR_SOILMODBUS_AUTOPROVISION
void Sensor_SoilModbus::autoProvision() {
  if (provision_countdown) {
    // An unanswered read at the factory address costs a full ModbusMaster timeout, so do not pay
    // it every cycle just because a sector is empty - same reasoning as System_Modbus's backoff.
    provision_countdown--;
  } else {
    provision_countdown = SYSTEM_MODBUS_RETRY_CYCLES;
    for (Sensor_SoilModbus* s : all) {
      if (!s->modbus.connected) {
        s->provision(); // At most one per call - the first sector still waiting for a probe
        break;
      }
    }
  }
}
#endif // SENSOR_SOILMODBUS_AUTOPROVISION

/* The one button: hand the probe at the factory address this sector's id.
 *
 * The fallback for a bus that already has several probes on it at the factory default, where
 * autoProvision() correctly refuses to guess - unplug all but one and press.
 */
void Sensor_SoilModbus::captiveLines(AsyncResponseStream* response) {
  Sensor::captiveLines(response);
  response->print(String(F("<p>")) + name + F(": slave ") + slave_id
    + (modbus.connected ? F(" (answering)") : F(" (no reply)")) + F("</p>"));
  frugal_iot.captive->addButton(response, id, "provision", "1", "Assign to new probe");
}

void Sensor_SoilModbus::dispatch(System_Message &msg) {
  if (msg.isSet() && (msg.module() == id) && (msg.leaf() == "provision")) {
    provision(); // Deliberately not persisted - it is an action, not a setting
  } else {
    Sensor::dispatch(msg);
  }
}

void Sensor_SoilModbus::readValidateConvertSet() {
  uint16_t raw[SENSOR_SOILMODBUS_COUNT] = {0, 0};
  if (!modbus.readRegisters(reg, SENSOR_SOILMODBUS_COUNT, raw)) {
    // No answer. Say so rather than leaving the previous reading standing - a control deciding
    // whether to open a valve needs to know the difference between "still 40%" and "no idea".
    setOutputsInvalid();
    #ifdef SENSOR_SOILMODBUS_DEBUG
      // readRegisters() also returns false on the cycles it skips after a silent read. A read
      // that was actually tried and failed has just reset the countdown to its full value.
      Serial.print(id);
      if (modbus.retry_countdown == SYSTEM_MODBUS_RETRY_CYCLES) {
        Serial.println(F(": no reply"));
      } else {
        Serial.print(F(": not asked, retrying in ")); Serial.print(modbus.retry_countdown + 1);
        Serial.println(F(" cycles"));
      }
    #endif
    #ifdef SENSOR_SOILMODBUS_AUTOPROVISION
      // A sector with no probe is the only reason to go looking for an unprovisioned one
      autoProvision();
    #endif
  } else {
    // Both registers are scaled by ten. Temperature is signed two's complement - without the
    // correction a probe below freezing reads as about +6500C.
    const bool temp_first = (order == TEMP_FIRST);
    const float humy = raw[temp_first ? 1 : 0] / 10.0f;
    const int16_t t_signed = (int16_t)raw[temp_first ? 0 : 1];
    const float temp = t_signed / 10.0f;
    #ifdef SENSOR_SOILMODBUS_DEBUG
      Serial.print(id); Serial.print(F(" raw=")); Serial.print(raw[0]);
      Serial.print(F(",")); Serial.print(raw[1]);
      Serial.print(F(" -> ")); Serial.print(humy, 1); Serial.print(F("% "));
      Serial.print(temp, 1); Serial.println(F("C"));
    #endif
    if (validate(humy, temp)) {
      humidity->set(humy);
      temperature->set(temp);
    } else {
      setOutputsInvalid();
      #ifdef SENSOR_SOILMODBUS_DEBUG
        Serial.print(id); Serial.println(F(": reading failed validation"));
      #endif
    }
  }
}

#endif // SENSOR_SOILMODBUS_WANT
