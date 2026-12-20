/* Frugal IoT - Sensor_Anemometer - see sensor/anemometer.h */

#include "_settings.h"
#include <Arduino.h>
#include "sensor/anemometer.h"

/* All the work is in Sensor_Pulse: this only says what kind of pulse it is, and which output it wants.
 * Arguments to Sensor_Pulse, in order:
 *   LOW                      - active level: the reed shorts the pin to GND, the internal pull-up holds it HIGH otherwise.
 *                              A normally-closed reed (e.g. WH2081) works too - each closing is still counted once.
 *   SENSOR_ANEMOMETER_GAP_MS - minimum time between pulses; anything closer is reed bounce and ignored
 *   SENSOR_ANEMOMETER_SCALE  - scale: m/s per pulse per second (changeable from the portal, or by calibrating)
 *   false                    - do not wake on pulses: in wind they come too fast, the node would never sleep
 */
Sensor_Anemometer::Sensor_Anemometer(const char* const id, const char* const name, const uint8_t pin, const bool retain)
: Sensor_Pulse(id, name, pin, LOW, SENSOR_ANEMOMETER_GAP_MS, SENSOR_ANEMOMETER_SCALE, false, retain) {
  // "speed": pulses counted in one SENSOR_ANEMOMETER_WINDOW_MS each cycle, as pulses per second (per 1000 ms), times the scale.
  // The window opens at the periodic read, and Sensor_Pulse::loop() publishes it once, when it ends.
  addWindow("speed", "Wind speed", 1, DEFAULT_anemometer_speed_min, DEFAULT_anemometer_speed_max, DEFAULT_anemometer_speed_color,
    1000, SENSOR_ANEMOMETER_WINDOW_MS);
  window->unit = "m/s";
}
