/* Frugal IoT - Modbus RTU over RS485
 *
 * NOTE - AS OF 2026-09-19 THIS IS UNTESTED CODE AS WE DONT HAVE THE HARDWARE - 
 * BUG REPORTS OR CONFIRMATION THAT IT WORKS VERY WELCOME
 *
 * See system/modbus.h for the bus/device split, wiring, build flags and the retry strategy.
 */

#include "system/modbus.h" // Includes _settings.h, and is a no-op unless SYSTEM_MODBUS_WANT

#ifdef SYSTEM_MODBUS_WANT

#include <Arduino.h>

System_RS485* System_RS485::transacting = nullptr;

System_RS485::System_RS485(HardwareSerial* serial,
  uint8_t rx_pin, uint8_t tx_pin, uint8_t de_pin, uint8_t re_pin, uint32_t baud)
  : serial(serial),
    rx_pin(rx_pin),
    tx_pin(tx_pin),
    de_pin(de_pin),
    re_pin(re_pin == PIN_NONE ? de_pin : re_pin), // PIN_NONE means the breakout ties RE to DE
    baud(baud)
  {
    powerPins(SYSTEM_RS485_POWER3v3_PIN, SYSTEM_RS485_POWER0_PIN);
  }

// Drive the transceiver into transmit (on) or receive (off).
// DE is active HIGH, RE is active LOW, so both follow the same level - and when the
// breakout ties them together this just writes the one pin twice.
// de_pin PIN_NONE means the transceiver handles direction itself, so there is nothing to drive.
void System_RS485::txEnable(bool on) {
  if (de_pin != PIN_NONE) {
    digitalWrite(re_pin, on ? HIGH : LOW);
    digitalWrite(de_pin, on ? HIGH : LOW);
  }
}
void System_RS485::preTransmission() {
  if (transacting) {
    transacting->txEnable(true);
  }
}
void System_RS485::postTransmission() {
  if (transacting) {
    transacting->txEnable(false);
  }
}

/* Called from the setup() of every device on this bus, so it has to be idempotent - and called
 * AGAIN, through System_Interface::initializeAll(), after the bus has been through a power cycle:
 * the transceiver comes back with its direction pins released and the slaves with their UARTs
 * re-started, so both ends have to be set up from scratch.
 *
 * powerUp() first for the same reason as System_I2C_Bus::initialize().
 */
void System_RS485::initialize() {
  if (!initialized) {
    initialized = true;
    powerUp();
    if (de_pin != PIN_NONE) { // PIN_NONE - transceiver switches direction on its own, leave its pins alone
      pinMode(de_pin, OUTPUT);
      pinMode(re_pin, OUTPUT);
      txEnable(false); // Idle listening
    }
    #ifdef ESP8266
      // ESP8266 UART pins are fixed in hardware (no arbitrary rx/tx remap like ESP32);
      // rx_pin/tx_pin are ignored here - use HardwareSerial::swap() for the alternate pair.
      serial->begin(baud, SERIAL_8N1);
    #else
      serial->begin(baud, SERIAL_8N1, rx_pin, tx_pin);
    #endif
    node.preTransmission(preTransmission);
    node.postTransmission(postTransmission);
    #ifdef SYSTEM_MODBUS_DEBUG
      Serial.print(F("RS485 rx=")); Serial.print(rx_pin);
      Serial.print(F(" tx=")); Serial.print(tx_pin);
      Serial.print(F(" de=")); Serial.print(de_pin);
      Serial.print(F(" re=")); Serial.print(re_pin);
      Serial.print(F(" baud=")); Serial.println(baud);
    #endif
  }
}

/* Before sleep (System_Power::prepare -> System_Interface::powerDownAll), after the devices on the bus.
 * Stops the UART and lets go of its pins, pulled down so nothing feeds the transceiver - on a board
 * whose rail is switched (e.g. the Frugal-IoT sensor board V0.2) a TX idling HIGH held the "off"
 * rail at 2.28V. initialized = false even with no power pins of our own, because the UART has to be
 * started again: recover() -> initializeAll() -> initialize() does that, and drives DE/RE again.
 */
bool System_RS485::powerDown() {
  const bool any = System_Interface::powerDown();
  serial->end();
  #ifdef ESP32 // On ESP8266 the UART pins are fixed and there are no pull-downs
    pinMode(tx_pin, INPUT_PULLDOWN);
    pinMode(rx_pin, INPUT_PULLDOWN);
  #endif
  initialized = false;
  return any;
}

void System_RS485::setBaud(uint32_t b) {
  initialize(); // The UART has to be running to change its speed
  serial->flush(); // Let anything in flight go out at the old speed
  serial->updateBaudRate(b);
  #ifdef SYSTEM_MODBUS_DEBUG
    Serial.print(F("RS485 baud=")); Serial.println(b);
  #endif
}

// Blocks until the slave answers or ModbusMaster's 2 s timeout expires - see "Timing" in the .h
bool System_RS485::readHoldingRegisters(uint8_t slave_id, uint16_t reg, uint16_t count) {
  node.begin(slave_id, *serial); // Re-bind the slave; does not disturb the callbacks
  transacting = this;
  last_result = node.readHoldingRegisters(reg, count);
  transacting = nullptr;
  #ifdef SYSTEM_MODBUS_DEBUG
    Serial.print(F("Modbus slave=")); Serial.print(slave_id);
    Serial.print(F(" reg=0x")); Serial.print(reg, HEX);
    Serial.print(F(" result=0x")); Serial.println(last_result, HEX);
  #endif
  return last_result == ModbusMaster::ku8MBSuccess;
}

uint16_t System_RS485::responseBuffer(uint8_t i) {
  return node.getResponseBuffer(i);
}

// Modbus RTU CRC-16: poly 0xA001 (reflected 0x8005), init 0xFFFF, sent low byte first
static uint16_t modbusCRC(const uint8_t* buf, uint8_t len) {
  uint16_t crc = 0xFFFF;
  for (uint8_t i = 0; i < len; i++) {
    crc ^= buf[i];
    for (uint8_t b = 0; b < 8; b++) {
      crc = (crc & 1) ? ((crc >> 1) ^ 0xA001) : (crc >> 1);
    }
  }
  return crc;
}

uint8_t System_RS485::rawTransaction(uint8_t* frame, uint8_t len, uint8_t* resp, uint8_t maxlen,
  uint16_t timeout_ms) {
  const uint16_t crc = modbusCRC(frame, len);
  frame[len] = crc & 0xFF;
  frame[len + 1] = crc >> 8;
  while (serial->available()) { serial->read(); } // Drop anything left over from the last request
  txEnable(true);
  serial->write(frame, len + 2);
  serial->flush();  // Waits for the last bit to leave, so the bus is not turned round under it
  txEnable(false);
  uint8_t n = 0;
  const unsigned long start = millis();
  unsigned long last = start;
  bool done = false;
  while (!done) {
    if (serial->available()) {
      const int c = serial->read();
      if (n < maxlen) { resp[n++] = (uint8_t)c; }
      last = millis();
    } else if (n && ((millis() - last) > 10)) {
      done = true; // A frame ends with 3.5 character times of silence - 4ms at 9600, so 10 is generous
    } else if ((millis() - start) > timeout_ms) {
      done = true;
    } else {
      delay(1);
    }
  }
  delay(SYSTEM_MODBUS_SCAN_GAP_MS); // Some slaves ignore a request that follows their reply too closely
  return n;
}

static void printHex(const uint8_t* buf, uint8_t n) {
  for (uint8_t i = 0; i < n; i++) {
    if (buf[i] < 0x10) { Serial.print('0'); }
    Serial.print(buf[i], HEX);
    Serial.print(' ');
  }
}

static bool crcOk(const uint8_t* resp, uint8_t n) {
  return (n >= 5) && (modbusCRC(resp, n - 2) == (uint16_t)(resp[n - 2] | (resp[n - 1] << 8)));
}

// A well-formed exception reply - any function byte with the top bit set, see printException()
static bool isException(const uint8_t* resp, uint8_t n) {
  return crcOk(resp, n) && (n == 5) && (resp[1] & 0x80);
}

/* "exception N (meaning)". A cheap probe (2026-11-28) put the last byte of OUR request's CRC in
 * the function field, so any function byte is accepted and a wrong one is pointed out.
 */
static void printException(const uint8_t* resp, uint8_t fn) {
  Serial.print(F("exception ")); Serial.print(resp[2]);
  switch (resp[2]) {
    case 1: Serial.print(F(" (illegal function)")); break;
    case 2: Serial.print(F(" (illegal address)")); break;
    case 3: Serial.print(F(" (illegal value)")); break;
    case 4: Serial.print(F(" (device failure)")); break;
    case 6: Serial.print(F(" (busy)")); break;
    default: break;
  }
  if (resp[1] != (fn | 0x80)) {
    Serial.print(F(", function byte 0x")); Serial.print(resp[1], HEX); Serial.print(F(" - malformed"));
  }
}

// One identification request's line: the reply with any printable text, or why there is none
static void describeIdReply(const uint8_t* resp, uint8_t n, uint8_t fn) {
  if (n == 0) {
    Serial.println(F("no reply - not supported"));
  } else if (isException(resp, n)) {
    Serial.print(F("not supported - ")); printException(resp, fn); Serial.println();
  } else {
    printHex(resp, n);
    Serial.print(F(" \"")); // The objects are ASCII strings - show any printable part
    for (uint8_t i = 0; i < n; i++) {
      Serial.print(((resp[i] >= 0x20) && (resp[i] < 0x7F)) ? (char)resp[i] : '.');
    }
    Serial.println('"');
  }
}

// One register, one line: value (hex and decimal), the exception, "-" for silence, or the raw bytes
void System_RS485::scanOne(uint8_t slave_id, uint8_t fn, uint16_t reg) {
  uint8_t frame[8] = { slave_id, fn, (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF), 0, 1 };
  uint8_t resp[16];
  const uint8_t n = rawTransaction(frame, 6, resp, sizeof(resp));
  Serial.print(F("  ")); Serial.print(fn == 3 ? F("holding") : F("input  "));
  Serial.print(F(" 0x")); if (reg < 0x1000) { Serial.print('0'); } if (reg < 0x100) { Serial.print('0'); }
  if (reg < 0x10) { Serial.print('0'); } Serial.print(reg, HEX); Serial.print(F(": "));
  const bool crc_ok = crcOk(resp, n);
  if (n == 0) {
    Serial.println('-');
  } else if (crc_ok && (n == 7) && (resp[1] == fn) && (resp[2] == 2)) {
    const uint16_t v = (resp[3] << 8) | resp[4];
    Serial.print(F("0x")); Serial.print(v, HEX); Serial.print(F(" = ")); Serial.print(v);
    Serial.print(F(" (signed ")); Serial.print((int16_t)v); Serial.println(')');
  } else if (isException(resp, n)) {
    printException(resp, fn); Serial.println();
  } else {
    Serial.print(crc_ok ? F("unexpected: ") : F("bad CRC: ")); printHex(resp, n); Serial.println();
  }
}

void System_RS485::scan(uint8_t slave_id) {
  initialize(); // Idempotent - and the UART has to be running
  uint8_t frame[8];
  uint8_t resp[64];
  uint8_t n;
  Serial.print(F("RS485 scan of slave ")); Serial.println(slave_id);

  frame[0] = slave_id; frame[1] = 0x11; // Report Server ID
  n = rawTransaction(frame, 2, resp, sizeof(resp));
  Serial.print(F("  0x11 Report Server ID: "));
  describeIdReply(resp, n, 0x11);

  frame[0] = slave_id; frame[1] = 0x2B; frame[2] = 0x0E; frame[3] = 0x01; frame[4] = 0x00; // Basic ids from object 0
  n = rawTransaction(frame, 5, resp, sizeof(resp));
  Serial.print(F("  0x2B/0x0E Device Identification: "));
  describeIdReply(resp, n, 0x2B);

  for (uint16_t reg = 0x0000; reg < 0x0040; reg++) { scanOne(slave_id, 3, reg); } // 0x0030 is the address on at least one cheap probe (its manual), 0x0031 baud
  for (uint16_t reg = 0x0100; reg < 0x0108; reg++) { scanOne(slave_id, 3, reg); }
  for (uint16_t reg = 0x0200; reg < 0x0208; reg++) { scanOne(slave_id, 3, reg); }
  for (uint16_t reg = 0x07D0; reg < 0x07D8; reg++) { scanOne(slave_id, 3, reg); }
  for (uint16_t reg = 0x0000; reg < 0x0020; reg++) { scanOne(slave_id, 4, reg); }
  Serial.println(F("RS485 scan done"));
}

System_Modbus::System_Modbus(uint8_t slave_id, System_RS485* bus)
  : slave_id(slave_id), _bus(bus) { }

void System_Modbus::initialize() {
  _bus->initialize();
}

// A silent slave costs 2 s per attempt, so once one has failed we skip
// SYSTEM_MODBUS_RETRY_CYCLES read cycles before trying it again.
// Same connected/retry handling as readRegister - see the "Timing" note in modbus.h for why a
// silent slave must not be retried every cycle.
bool System_RS485::writeSingleRegister(uint8_t slave_id, uint16_t reg, uint16_t value) {
  node.begin(slave_id, *serial);
  transacting = this;
  last_result = node.writeSingleRegister(reg, value);
  transacting = nullptr;
  #ifdef SYSTEM_MODBUS_DEBUG
    Serial.print(F("Modbus WRITE slave=")); Serial.print(slave_id);
    Serial.print(F(" reg=0x")); Serial.print(reg, HEX);
    Serial.print(F(" value=")); Serial.print(value);
    Serial.print(F(" result=0x")); Serial.println(last_result, HEX);
  #endif
  return last_result == ModbusMaster::ku8MBSuccess;
}

void System_Modbus::scan() {
  _bus->scan(slave_id);
}

bool System_Modbus::readRegisters(uint16_t reg, uint16_t count, uint16_t* out) {
  bool ok = false;
  if (connected || (retry_countdown == 0)) {
    ok = _bus->readHoldingRegisters(slave_id, reg, count);
    if (ok) {
      for (uint16_t i = 0; i < count; i++) {
        out[i] = _bus->responseBuffer(i);
      }
    } else {
      retry_countdown = SYSTEM_MODBUS_RETRY_CYCLES;
      #ifdef SYSTEM_MODBUS_DEBUG
        Serial.print(F("Modbus slave=")); Serial.print(slave_id);
        Serial.print(F(" silent, skipping ")); Serial.print(SYSTEM_MODBUS_RETRY_CYCLES);
        Serial.println(F(" cycles"));
      #endif
    }
    connected = ok;
  } else {
    retry_countdown--;
  }
  return ok;
}

bool System_Modbus::readRegister(uint16_t reg, uint16_t* value) {
  bool ok = false;
  if (connected || (retry_countdown == 0)) {
    ok = _bus->readHoldingRegisters(slave_id, reg, 1);
    if (ok) {
      *value = _bus->responseBuffer(0);
    } else {
      retry_countdown = SYSTEM_MODBUS_RETRY_CYCLES;
      #ifdef SYSTEM_MODBUS_DEBUG
        Serial.print(F("Modbus slave=")); Serial.print(slave_id);
        Serial.print(F(" silent, skipping ")); Serial.print(SYSTEM_MODBUS_RETRY_CYCLES);
        Serial.println(F(" cycles"));
      #endif
    }
    connected = ok;
  } else {
    retry_countdown--;
  }
  return ok;
}

#endif // SYSTEM_MODBUS_WANT
