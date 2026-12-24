// Deep Sleep issues: none - see sensor/pulse.h. A tip wakes the node, is counted, and it sleeps again.
/* Frugal IoT - Sensor_Rain_Tipping - a tipping-bucket rain gauge
 *
 * A reed switch closes as the bucket tips - wire it between the pin and GND. Each tip is
 * SENSOR_RAIN_TIPPING_MM of rain: 0.2 is common, many cheap gauges are 0.2794 (0.011 in). Check
 * your gauge, or calibrate it (see sensor/pulse.h).
 *
 * Outputs:
 *   mm   - accumulated rainfall since power on (power loss resets it, for now)
 *   rate - mm/hour, from the time between the last two tips; decays while no tip comes, 0 after
 *          SENSOR_RAIN_TIPPING_TIMEOUT_MS
 *
 * A tip wakes the node from light or deep sleep - pick a pin that can (System_Power::wakeOnPin()):
 * on an ESP32-C3 only GPIO0-5.
 *
 * Configuration: SENSOR_RAIN_TIPPING_MM, SENSOR_RAIN_TIPPING_GAP_MS, SENSOR_RAIN_TIPPING_TIMEOUT_MS, SENSOR_PULSE_DEBUG
 */
#ifndef SENSOR_RAIN_TIPPING_H
#define SENSOR_RAIN_TIPPING_H

#include "_settings.h"
#include "sensor/pulse.h"

#ifndef SENSOR_RAIN_TIPPING_MM
  #define SENSOR_RAIN_TIPPING_MM 0.2 // mm per tip - until calibrated
#endif
#ifndef SENSOR_RAIN_TIPPING_GAP_MS
  #define SENSOR_RAIN_TIPPING_GAP_MS 250 // A bucket cannot tip faster than this; closer pulses are the reed bouncing
#endif
#ifndef SENSOR_RAIN_TIPPING_TIMEOUT_MS
  #define SENSOR_RAIN_TIPPING_TIMEOUT_MS (60UL * 60 * 1000) // No tip for an hour: rate 0
#endif
// Until these are in the server's modules.yaml, and so generated into defaults.h
#ifndef DEFAULT_raintipping_mm_color
  #define DEFAULT_raintipping_mm_color "#0000ff"
  #define DEFAULT_raintipping_mm_min 0
  #define DEFAULT_raintipping_mm_max 500
#endif
#ifndef DEFAULT_raintipping_rate_color
  #define DEFAULT_raintipping_rate_color "#4040ff"
  #define DEFAULT_raintipping_rate_min 0
  #define DEFAULT_raintipping_rate_max 100
#endif

class Sensor_Rain_Tipping : public Sensor_Pulse {
  public:
    Sensor_Rain_Tipping(const char* const id, const char* const name, uint8_t pin, bool retain);
};

#endif // SENSOR_RAIN_TIPPING_H
