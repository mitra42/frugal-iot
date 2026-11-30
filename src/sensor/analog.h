// Deep Sleep issues: none - the tare offset and calibration scale are persisted.
/*
 * Sensor Analog
 * Read from a pin and send message
 *
 * See https://docs.espressif.com/projects/arduino-esp32/en/latest/api/adc.html for lots more on ESP ADCs
 *
 * Configuration options.
 * Optional: SENSOR_ANALOG_REFERENCE for ESP8266 only  // TODO-141 phase out
 * Optional: SENSOR_ANALOG_ATTENTUATION // TODO-141 phase out
 * TODO: There is a lot more clever stuff on https://docs.espressif.com/projects/arduino-esp32/en/latest/api/adc.html
 * Its ESP32 specific, but looks like a range of capabilities that could be integrated.
 */

#ifndef SENSOR_ANALOG_H
#define SENSOR_ANALOG_H

 #include "sensor/sensor.h"
 #include "sensor/float.h"

/* Raw ADC, reported after a linear offset-and-scale.
 *
 * readInt() is analogRead(), i.e. RAW COUNTS with the ESP32 ADC's nonlinearity left in - the
 * error is S-shaped and worst near the ends of the range. Nothing here corrects for it, because
 * a soil probe or a tank sender is calibrated against its own two end points anyway (see tare()
 * and calibrate()), which absorbs a good deal of it.
 *
 * Sensor_Voltage is the exception: it overrides readInt() with analogReadMilliVolts(), which
 * applies the chip's factory calibration. If you are porting code that carries its own
 * correction curve, read the note in voltage.h before copying the constants - they may be
 * correcting something that has already been corrected.
 *
 * convert() is virtual, so a subclass whose transfer function is not a straight line can replace
 * it outright rather than trying to express the curve as an offset and a scale.
 */
class Sensor_Analog : public Sensor_Float {
  public:
    Sensor_Analog(const char* const id, const char * const name, const uint8_t pin, const uint8_t width, const float min, const float max, int offset, float scale, const char* color, bool retain);
    float readValidateConvert() override;
    /* Take n readings and report their median, for a noisy probe such as a resistive soil sensor.
     * Chainable, so it can be written in the sketch's add():
     *   frugal_iot.sensors->add((new Sensor_Soil(...))->takeMedian(7));
     * Applies to every read - periodic, tare() and calibrate(). Each sample is one readInt(), so a
     * subclass that overrides readInt() is sampled through its override. n is clamped to
     * SENSOR_ANALOG_MEDIAN_MAX; 1 (the default) is a single reading.
     */
    Sensor_Analog* takeMedian(uint8_t n);
  protected:
    uint8_t pin;    
    int offset;
    float scale;
    uint8_t medianCount = 1; // See takeMedian()
    int readMedian(); // readInt() once, or medianCount times and the median - what the reads call
    //Sensor_Analog(const uint8_t p);
    virtual void setup() override;
    virtual int readInt(); // Not overriding - its different return
    // The int versions below replace Sensor_Float's float chain rather than override it. These
    // using lines say the float versions are deliberately still there, so gcc's -Woverloaded-virtual
    // does not warn that they are hidden. readValidateConvert() passes an int, so picks the int ones.
    using Sensor_Float::validate;
    using Sensor_Float::convert;
    virtual bool validate(int v);
    virtual float convert(int v);
    virtual void tare();
    virtual void calibrate(float v);
    void dispatch(System_Message &msg) override;
}; // Class Sensor_Analog
#endif // SENSOR_ANALOG_H
