// Deep Sleep issues: none if constructed with wake - the count is in RTC words and a pulse wakes the node (System_Power::wakeOnPin). Without wake, pulses while asleep are not counted. Power loss loses the count.
/* Frugal IoT - Sensor_Pulse - base class for anything that sends pulses on a pin
 *
 * A tipping-bucket rain gauge (Sensor_Rain_Tipping), a cup anemometer (Sensor_Anemometer), a flow
 * meter. A switch (typically a reed) between the pin and GND, with the internal pull-up; or
 * activeLevel HIGH for a switch to 3V3 with the pull-down.
 *
 * Each pulse is counted by an ISR while awake. With `wake`, the pin is registered with
 * System_Power::wakeOnPin(), so a pulse also wakes the node from light or deep sleep, is counted,
 * and the node goes back to sleep - for pulses that are rare, like rain. Without it - too fast to
 * wake for each one, like wind - pulses are only counted while awake.
 *
 * Sleep, for any subclass:
 *   - okToSleep() refuses while a window (addWindow) is open, so a wake time shorter than the window
 *     delays the sleep by up to window_ms rather than losing the reading.
 *   - Without `wake`, prepare() detaches the ISR and pulls the pin towards the level it is at, so a
 *     switch left closed (e.g. a normally-closed anemometer reed) draws nothing through the pull-up
 *     (~73uA at 45k) while asleep. recover() puts both back. ESP32 only - ESP8266 has no pull-downs.
 *
 * The state is three words claimed with System_Power::rtc_next(), so it survives deep sleep:
 *   count     - pulses since power on
 *   last      - time of the last pulse, sleepSafeMillis()
 *   interval  - ms between the last pulse and the one before it, 0 until there have been two
 * The ISR is on CHANGE, and counts an edge only if the pin was idle before it and there had been
 * no edge for SENSOR_PULSE_QUIET_US. That rejects the burst on release - a filter capacitor and
 * the pull-up make a slow ramp, and an input without hysteresis chatters as it crosses the
 * threshold, 4-16 edges in under 100us on fiot03 (test/bench/edge_trace) - however long the
 * switch was closed. Then a pulse closer than minGapMs to the last one counted is not counted -
 * bounce, a magnet passing the reed twice, and the same pulse seen by both the ISR and wokeByPin().
 *
 * A subclass chooses its outputs, each `scale` units per pulse:
 *   addTotal()    - a. count * scale - never resets (power loss does, for now)
 *   addInterval() - b. rate from the interval: scale / interval, per `per_ms` (3600000 = per hour).
 *                   Decays once a pulse is overdue - the time since the last one is used when it is
 *                   longer than the interval - and is 0 after timeout_ms with none.
 *   addWindow()   - c. rate over a window of window_ms: pulses in it * scale, per per_ms. One window
 *                   per cycle: it opens at the periodic read and is published once, when it ends. A
 *                   sleep before then drops it, as pulses during a sleep are not counted without
 *                   `wake` - so in a sleeping mode set the wake time longer than window_ms.
 *
 * Calibration (captive portal, or set/<id>/...):
 *   scale      - units per pulse, directly
 *   tare       - mark the count now: start of a calibration
 *   calibrate  - the true amount since the tare, e.g. mm from a manual gauge, or ml poured / funnel
 *                area in cm2 * 10: scale = amount / pulses since the tare
 *
 * Configuration: SENSOR_PULSE_DEBUG
 */
#ifndef SENSOR_PULSE_H
#define SENSOR_PULSE_H

#include "_settings.h"
#include <Arduino.h>
#include "sensor/sensor.h"

// An edge counts only after this long with no edge - see above. Release chatter is microseconds apart.
#ifndef SENSOR_PULSE_QUIET_US
  #define SENSOR_PULSE_QUIET_US 1000
#endif

class Sensor_Pulse : public Sensor {
  public:
    Sensor_Pulse(const char* const id, const char* const name, uint8_t pin, uint8_t activeLevel,
      uint16_t minGapMs, float scale, bool wake, bool retain);
    bool wokeByPin(uint8_t pin) override;
    void wakePinSetup(uint8_t pin) override; // attach() early - see System_Base
    bool okToSleep(unsigned long ms, uint16_t how) override; // not while a window is open
  protected:
    const uint8_t pin;
    const uint8_t activeLevel;
    const uint16_t minGapMs;
    const bool wakes; // registered with wakeOnPin() - see prepare()
    float scale;
    uint32_t tareCount = 0; // count at the last tare - persisted, see dispatch()
    OUTfloat* total = nullptr;
    OUTfloat* interval = nullptr;
    OUTfloat* window = nullptr;
    unsigned long interval_per_ms = 0;
    unsigned long interval_timeout_ms = 0;
    unsigned long window_per_ms = 0;
    unsigned long window_ms = 0;
    unsigned long windowStart = 0; // millis()
    uint32_t windowStartCount = 0;
    bool windowOpen = false; // from the periodic read until loop() publishes it, or a sleep drops it
    void addTotal(const char* leaf, const char* name, uint8_t width, float min, float max, const char* color);
    void addInterval(const char* leaf, const char* name, uint8_t width, float min, float max, const char* color,
      unsigned long per_ms, unsigned long timeout_ms);
    void addWindow(const char* leaf, const char* name, uint8_t width, float min, float max, const char* color,
      unsigned long per_ms, unsigned long window_ms);
    uint32_t count(); // pulses since power on
    void setup() override;
    void loop() override; // publishes the window when it ends
    void prepare() override; // without wake, parks the pin - see above
    void recover() override; // re-attaches a parked pin, drops a window the sleep cut short
    void readValidateConvertSet() override; // total and interval, and opens the window, each cycle
    void dispatch(System_Message &msg) override;
    void captiveLines(AsyncResponseStream* response) override;
  private:
    volatile uint32_t* words; // count, last, interval - RTC words, or `fallback` if there were none
    uint32_t fallback[3] = {0, 0, 0};
    volatile uint32_t clockOffset = 0; // sleepSafeMillis() - millis(), so the ISR can use millis()
    volatile uint32_t lastEdgeUs = 0;  // micros() of the last edge, counted or not
    volatile uint8_t lastLevel;        // the pin's level read after that edge - idle, or activeLevel
    void resyncLevel();                // lastLevel from the pin, once it has been quiet a while
    bool attached = false;
    void attach();                     // the pin and its ISR - from wakePinSetup(), else setup()
    #ifdef SENSOR_PULSE_DEBUG
      uint32_t debugCount = 0;         // last count printed by loop()
      unsigned long attachMs = 0;      // millis() when setup() attached the ISR, until loop() prints it
    #endif
    void pulse(uint32_t now);
    static void isr(void* arg);
    void startWindow();
};

#endif // SENSOR_PULSE_H
