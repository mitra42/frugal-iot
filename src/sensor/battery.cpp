/*
 * Sensor Battery
 * Read from some internal setup - that is board specific and report millivolts
 * 
 * On:
 * ARDUINO_LOLIN_C3_PICO there is a solder jump to pin 3
 * ARDUINO_LOLIN_C3_MINI there is no battery pin
 * ESP8266 D1 shields can only use A0 as it is the only analog pin, D1 shields use this
 * LilyGo HiGrow uses pin 33
 * 
 * Heltec is complex - see https://digitalconcepts.net.au/arduino/index.php?op=Battery#wifilora3 and note V3 and v3.2 are different
 *
 */

#include "_settings.h"  // Settings for what to include etc
#include <Arduino.h>
#include "sensor/voltage.h"
#include "sensor/battery.h"
#ifdef ESP32
  #include "driver/gpio.h"
#endif

// Note voltage divider is board specific - known defaults in sensor_battery.h

Sensor_Battery::Sensor_Battery(const uint8_t pin_init, float voltage_divider, float min, float max)
: Sensor_Voltage("battery", "Battery", pin_init, voltage_divider, min, max, 0,
                 DEFAULT_battery_battery_color, true) //TODO-1
  {
      // Battery power pins are defined in battery.h, unlikely to be overridden in platformio.ini.
      // Some boards gate the divider to stop it draining the battery between readings.
      powerPins(SENSOR_BATTERY_POWER3v3_PIN, SENSOR_BATTERY_POWER0_PIN);
  }

#ifdef ESP32
float Sensor_Battery::readValidateConvert() {
  const float vv = Sensor_Voltage::readValidateConvert(); // Before floating(), which leaves the pin pulled down
  return floating() ? NAN : vv;
}

bool Sensor_Battery::floating() {
  const gpio_num_t g = (gpio_num_t)pin;
  if (!GPIO_IS_VALID_OUTPUT_GPIO(g)) return false; // Input-only pins (GPIO34-39 on an ESP32) have no pulls to test with
  // The pin is already on the ADC from the read before; attaching it would turn the pulls off
  gpio_pullup_en(g);
  if (SENSOR_BATTERY_FLOAT_SETTLE_US) delayMicroseconds(SENSOR_BATTERY_FLOAT_SETTLE_US);
  const int up = analogReadMilliVolts(pin);
  gpio_pullup_dis(g);
  gpio_pulldown_en(g); // Last, so a floating pin is left low rather than reading high next time
  if (SENSOR_BATTERY_FLOAT_SETTLE_US) delayMicroseconds(SENSOR_BATTERY_FLOAT_SETTLE_US);
  const int down = analogReadMilliVolts(pin);
  gpio_pulldown_dis(g);
  #ifdef SENSOR_ANALOG_DEBUG
    Serial.print(id); Serial.print(F(" pulled up:")); Serial.print(up); Serial.print(F(" down:")); Serial.println(down);
  #endif
  return (down < SENSOR_BATTERY_FLOAT_LOW_MV) && (up > SENSOR_BATTERY_FLOAT_HIGH_MV);
}
#endif

#if defined(SENSOR_BATTERY_VOLTAGE_DIVIDER) && defined(SENSOR_BATTERY_PIN)
  #ifdef ESP8266 // analogReadMilliVolts not available

    #define ANALOG_READ_RANGE 1024 // This can be board/chip specific, 
    #define VCC_MILLIVOLTS 1000.0 // Voltage at chip pin at which we get ANALOG_READ_RANGE
    // Note that on some boards -  the voltage divider for the battery is different than for pin A0
    // e.g. ARDUINO_ESP8266_WEMOS_D1MINIPRO (V2) - batt = (130+220+100)/100 while A0 is just (220+100)/100

    #ifndef SENSOR_BATTERY_SCALE
      #define SENSOR_BATTERY_SCALE (SENSOR_BATTERY_VOLTAGE_DIVIDER * VCC_MILLIVOLTS) / ANALOG_READ_RANGE 
    #endif

    // readInt() will default to read this pin
    // convert() will apply scale
  #else  // ESP32
    #if defined(SENSOR_BATTERY_VOLTAGE_DIVIDER) && !defined(SENSOR_BATTERY_SCALE)
      #define SENSOR_BATTERY_SCALE (SENSOR_BATTERY_VOLTAGE_DIVIDER)
    #endif
  #endif //ESP8266

#endif // SENSOR_BATTERY_VOLTAGE_DIVIDER && SENSOR_BATTERY_PIN
