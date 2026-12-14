/* Frugal IoT - Sensor_Rain_Tipping - see sensor/raintipping.h */

#include "_settings.h"
#include <Arduino.h>
#include "sensor/raintipping.h"

Sensor_Rain_Tipping::Sensor_Rain_Tipping(const char* const id, const char* const name, const uint8_t pin, const bool retain)
: Sensor_Pulse(id, name, pin, LOW, SENSOR_RAIN_TIPPING_GAP_MS, SENSOR_RAIN_TIPPING_MM, true, retain) {
  addTotal("mm", "Rain", 1, DEFAULT_raintipping_mm_min, DEFAULT_raintipping_mm_max, DEFAULT_raintipping_mm_color);
  total->unit = "mm";
  addInterval("rate", "Rain rate", 1, DEFAULT_raintipping_rate_min, DEFAULT_raintipping_rate_max, DEFAULT_raintipping_rate_color,
    60UL * 60 * 1000, SENSOR_RAIN_TIPPING_TIMEOUT_MS); // per hour
  interval->unit = "mm/h";
}
