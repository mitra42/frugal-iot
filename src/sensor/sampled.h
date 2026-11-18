// Deep Sleep issues: none - takeMedian() is called again by the constructor or sketch on every boot, and nothing is carried between reads.
/*
 * Sensor_Sampled - a Sensor_Float whose reading is the median of several raw int readings.
 *
 * Not instantiated directly. Base class of Sensor_Analog and Sensor_Ultrasonic (issue #236).
 *
 * A subclass supplies ONE reading, already sanity-checked:
 *   bool readRaw(int &raw) - false for a bad one (no echo, a pinned ADC, out of range ...).
 *                            It prints its own per-reading debug, as it is the only place that
 *                            knows why a reading was bad.
 * and optionally:
 *   float convert(int raw) - raw to the published value; the default is the raw value as a float
 *   bool validate(float v) - on the CONVERTED result; Sensor_Float's default rejects only NAN
 *
 * Each read is then:
 *   readRaw() up to maxReads times, gapMs apart, keeping the good ones, until `wanted` are kept
 *   -> median, as an int (for an even count the mean of the middle two, rounded down)
 *   -> convert() -> validate() -> published, or "nan" if no reading was good or validate() failed
 *
 * Range and sentinel checks belong in readRaw(), on each reading, not in validate(): the median
 * of in-range readings is always in range, so once each reading is checked there is nothing left
 * for a range check on the result to catch.
 *
 * takeMedian(wanted, maxReads = wanted, gapMs = 0) - chainable, so it can go in the sketch's add():
 *   frugal_iot.sensors->add((new Sensor_Soil(...))->takeMedian(7));
 *   ->takeMedian(5, 50, 60)  - 5 good readings, giving up after 50 tries, 60ms apart
 *   ->takeMedian(1, 10)      - no median, just retry until one reading is good
 * Without it a read is a single readRaw() - what Sensor_Float does, with the check in readRaw().
 * The buffer of `wanted` ints is allocated by takeMedian(), once, so there is no compile-time
 * maximum and nothing large on the stack.
 *
 * Build flags:
 *   SENSOR_SAMPLED_DEBUG - Serial: "<id>:" then each subclass's per-reading output, then a summary.
 *                          SENSOR_ANALOG_DEBUG and SENSOR_ULTRASONIC_DEBUG (and so all their
 *                          subclasses' flags) turn it on.
 */

#ifndef SENSOR_SAMPLED_H
#define SENSOR_SAMPLED_H

#include "_settings.h"  // Settings for what to include etc
#include "sensor/float.h"

class Sensor_Sampled : public Sensor_Float {
  public:
    Sensor_Sampled(const char* const id, const char * const name, uint8_t width, float min, float max, const char* color, bool retain);
    float readValidateConvert() override;
    // See the comment at the top. maxReads of 0, or less than wanted, means wanted.
    Sensor_Sampled* takeMedian(uint8_t wanted, uint16_t maxReads = 0, uint16_t gapMs = 0);
  protected:
    uint8_t wanted = 1;     // Good readings wanted per read
    uint16_t maxReads = 1;  // Give up after this many readRaw() calls
    uint16_t gapMs = 0;     // Between readRaw() calls
    int* samples = nullptr; // `wanted` ints, kept sorted - only allocated when wanted > 1
    virtual bool readRaw(int &raw); // One sanity-checked reading - see the comment at the top
    bool readMedian(int &result);   // The loop and the median; false if no reading was good
    // convert(int) sits beside Sensor_Float's convert(float) rather than replacing it, and the
    // using line says so, or gcc's -Woverloaded-virtual warns that the float one is hidden.
    using Sensor_Float::convert;
    virtual float convert(int raw);
};

#endif // SENSOR_SAMPLED_H
