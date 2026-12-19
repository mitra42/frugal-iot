/* Frugal IoT - Sensor_Rain_Tipping - see sensor/raintipping.h */

#include "_settings.h"
#include <Arduino.h>
#include "sensor/raintipping.h"

/* All the work is in Sensor_Pulse: this only says what kind of pulse it is, and which outputs it wants.
 * Arguments to Sensor_Pulse, in order:
 *   LOW                        - active level: the reed shorts the pin to GND, the internal pull-up holds it HIGH otherwise
 *   SENSOR_RAIN_TIPPING_GAP_MS - minimum time between tips; anything closer is reed bounce and ignored
 *   SENSOR_RAIN_TIPPING_MM     - scale: mm of rain per tip (changeable from the portal, or by calibrating)
 *   true                       - wake the node on each tip, so tips during sleep are counted
 */
Sensor_Rain_Tipping::Sensor_Rain_Tipping(const char* const id, const char* const name, const uint8_t pin, const bool retain)
: Sensor_Pulse(id, name, pin, LOW, SENSOR_RAIN_TIPPING_GAP_MS, SENSOR_RAIN_TIPPING_MM, true, retain) {
  // "mm": the running total - every tip since power on, times mm per tip
  addTotal("mm", "Rain", 1, DEFAULT_raintipping_mm_min, DEFAULT_raintipping_mm_max, DEFAULT_raintipping_mm_color);
  total->unit = "mm";
  // "rate": mm per hour (60*60*1000 ms), from the time between the last two tips.
  // While the next tip is overdue it decays as if one came now; after the timeout with no tip it is 0.
  addInterval("rate", "Rain rate", 1, DEFAULT_raintipping_rate_min, DEFAULT_raintipping_rate_max, DEFAULT_raintipping_rate_color,
    60UL * 60 * 1000, SENSOR_RAIN_TIPPING_TIMEOUT_MS);
  interval->unit = "mm/h";
}
