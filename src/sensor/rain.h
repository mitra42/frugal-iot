/* Frugal IoT - Rain Sensor
 *
 * Reads a "droplet sensor" rain board, 
 * these have a resistance between ~10k (wet) and 2M (dry).
 * 
 * They are often sold with an LM393-based board. That board is only
 * really needed for digital on/off applications, and you'll get identical 
 * results with:
 * One side of resistor to ground
 * Other side of sensor to a pin capable of analog input
 * 10K resistor from input pin to 3.3V.
 * Instead of directly connecting to 3.3V we recommend using a digital pin for power 
 * this will significantly reduce corrosion as well as power usage.
 * 
 * The board accumulates rainfall, it is calibrated using the mobile app
 * connecting to the board's captive portal and entering the amount of actual rain
 * in millimeters while the board has been operating
 *
 * There's no trustworthy published calibration curve - and big droplets may for
 * example register a higher, or lower, number compared to the real rainfall.
 * More details will be added as discovered in practice.
 *
 * The sensor publishes two outputs:
 * - "output" (from Sensor_Float) - the instantaneous rain rate in mm/hr
 * - "mm" - the total accumulated rainfall in mm since the last tare()
 *
 * Usage: call tare() (or send "0" to the "output" topic, e.g. via the captive portal Tare
 * button) while the board is dry, to learn the dry baseline and zero the accumulated total.
 * Then, once you know the real rainfall over the same period (e.g. from a manual gauge
 * alongside), call calibrate(mm) (or send mm to "output") to set the scale.
 *
 * TODO-230 add mechanism for emptying to captive portal
 *
 * Note: accumulated total is a plain member, not RTC_DATA_ATTR - it resets on reboot/deep
 * sleep, same as it would with a physical gauge if power-cycled. Fine for Power_Loop; if used
 * with Power_Deep this will need revisiting.
 *
 * Configuration: SENSOR_RAIN_DEBUG, SENSOR_RAIN_MEDIAN, SENSOR_RAIN_SCALE
 * 
 */
#ifndef SENSOR_RAIN_H
#define SENSOR_RAIN_H

#include "_settings.h"  // Settings for what to include etc
#include "sensor/analog.h"

// Default power control pins - can be overridden via constructor parameters
#ifndef SENSOR_RAIN_POWER0_PIN
  #define SENSOR_RAIN_POWER0_PIN 0xff
#endif
#ifndef SENSOR_RAIN_POWER3v3_PIN
  #define SENSOR_RAIN_POWER3v3_PIN 0xff
#endif
// Can put a default here, or override in platformio.ini - will be overridden later by calibration
#ifndef SENSOR_RAIN_SCALE
  #define SENSOR_RAIN_SCALE 0.01 // Just at first start - this will be calibrated against a manual gauge
#endif
// Every read - periodic and tare() - is the median of this many samples, as a droplet board is noisy.
// A sketch can still override it with ->takeMedian(n); clamped to SENSOR_ANALOG_MEDIAN_MAX (15)
#ifndef SENSOR_RAIN_MEDIAN
  #define SENSOR_RAIN_MEDIAN 5
#endif

class Sensor_Rain : public Sensor_Analog {
  public:
    Sensor_Rain(const char* const id, const char * const name, uint8_t pin, float max, float scale, const char* color, bool retain);
  protected:
    int readInt() override;
    // Updates accumulated (raw wetness*seconds total) and mm (accumulated converted to mm),
    // and returns the instantaneous rain rate in mm/hr for the caller to store in
    // Sensor_Float's "output".
    float convert(const int raw);
    void setup() override;
    void tare() override;
    void calibrate(float measured_mm) override;
    void captiveLines(AsyncResponseStream* response) override;
    // Note Analog.offset is the dry baseline,
    // Analog.scale is in mm per x-second (see rain.cpp) and is set by calibrate()
    float accumulated;      // Running raw wetness*seconds total since last tare() - internal, not published
    OUTfloat* mm;            // Total accumulated rainfall in mm since last tare() - published as its own output
    unsigned long last_read_ms;
}; // Class Sensor_Rain
#endif // SENSOR_RAIN_H
