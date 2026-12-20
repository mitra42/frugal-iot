// Deep Sleep issues: pulses are only counted while awake - too fast to wake for each - so in a sleeping mode the speed is from the wake window only.
/* Frugal IoT - Sensor_Anemometer - a cup anemometer with a reed switch
 *
 * The reed closes once or more per turn - wire it between the pin and GND. Speed is
 * SENSOR_ANEMOMETER_SCALE (m/s) per pulse per second: 0.667 (2.4 km/h per Hz) is common on cheap
 * weather-station anemometers. Check yours, or calibrate it (see sensor/pulse.h).
 *
 * Output:
 *   speed - m/s, the mean over one SENSOR_ANEMOMETER_WINDOW_MS (3s is the WMO gust) each cycle, starting
 *           at the periodic read. Published as it ends, so in a sleeping mode set the wake time longer
 *           than the window.
 *
 * Configuration: SENSOR_ANEMOMETER_SCALE, SENSOR_ANEMOMETER_GAP_MS, SENSOR_ANEMOMETER_WINDOW_MS, SENSOR_PULSE_DEBUG
 */
#ifndef SENSOR_ANEMOMETER_H
#define SENSOR_ANEMOMETER_H

#include "_settings.h"
#include "sensor/pulse.h"

#ifndef SENSOR_ANEMOMETER_SCALE
  #define SENSOR_ANEMOMETER_SCALE 0.667 // m/s per Hz - until calibrated
#endif
#ifndef SENSOR_ANEMOMETER_GAP_MS
  #define SENSOR_ANEMOMETER_GAP_MS 5 // 200 pulses/s, ~130 m/s at the default scale
#endif
#ifndef SENSOR_ANEMOMETER_WINDOW_MS
  #define SENSOR_ANEMOMETER_WINDOW_MS 3000
#endif
// Until these are in the server's modules.yaml, and so generated into defaults.h
#ifndef DEFAULT_anemometer_speed_color
  #define DEFAULT_anemometer_speed_color "#008080"
  #define DEFAULT_anemometer_speed_min 0
  #define DEFAULT_anemometer_speed_max 40
#endif

class Sensor_Anemometer : public Sensor_Pulse {
  public:
    Sensor_Anemometer(const char* const id, const char* const name, uint8_t pin, bool retain);
};

#endif // SENSOR_ANEMOMETER_H
