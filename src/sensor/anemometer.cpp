/* Frugal IoT - Sensor_Anemometer - see sensor/anemometer.h */

#include "_settings.h"
#include <Arduino.h>
#include "sensor/anemometer.h"

Sensor_Anemometer::Sensor_Anemometer(const char* const id, const char* const name, const uint8_t pin, const bool retain)
: Sensor_Pulse(id, name, pin, LOW, SENSOR_ANEMOMETER_GAP_MS, SENSOR_ANEMOMETER_SCALE, false, retain) {
  addWindow("speed", "Wind speed", 1, DEFAULT_anemometer_speed_min, DEFAULT_anemometer_speed_max, DEFAULT_anemometer_speed_color,
    1000, SENSOR_ANEMOMETER_WINDOW_MS); // per second
  window->unit = "m/s";
}
