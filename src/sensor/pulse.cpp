/* Frugal IoT - Sensor_Pulse - see sensor/pulse.h */

#include "_settings.h"
#include <Arduino.h>
#include "sensor/pulse.h"
#include "Frugal-IoT.h" // frugal_iot, T
#ifdef ESP32
  #include "hal/gpio_ll.h" // gpio_ll_get_level() - inline, so usable from the ISR in IRAM
  #include "soc/gpio_struct.h"
#endif

// The three state words - see pulse.h
#define W_COUNT 0
#define W_LAST 1
#define W_INTERVAL 2

// Claims three RTC words (RAM if none left) for the count, so it survives deep sleep, and registers the pin to wake the node if `wake`.
Sensor_Pulse::Sensor_Pulse(const char* const id, const char* const name, const uint8_t pin, const uint8_t activeLevel,
  const uint16_t minGapMs, const float scale, const bool wake, const bool retain)
: Sensor(id, name, retain), pin(pin), activeLevel(activeLevel), minGapMs(minGapMs), wakes(wake), scale(scale),
  lastLevel(!activeLevel) {
  // Both here, not in setup(): after a deep sleep wokeByPin() is called before setup() - see System_Base
  const uint8_t i = frugal_iot.powercontroller->rtc_next(3);
  words = (i == SYSTEM_POWER_RTC_NONE) ? fallback : System_Power::rtc_word(i);
  if (wake) {
    frugal_iot.powercontroller->wakeOnPin(pin, activeLevel, this, CHANGE);
  }
}

// The three add*() below are called by the subclass's constructor, for whichever outputs it wants.
// total: scale * all pulses counted, e.g. mm of rain.
void Sensor_Pulse::addTotal(const char* leaf, const char* name, uint8_t width, float min, float max, const char* color) {
  total = new OUTfloat(id, leaf, name, 0, width, min, max, color, false);
  outputs.push_back(total);
}
// interval: scale per `per_ms` from the gap between the last two pulses, e.g. mm/h; 0 after `timeout_ms` with none.
void Sensor_Pulse::addInterval(const char* leaf, const char* name, uint8_t width, float min, float max, const char* color,
  const unsigned long per_ms, const unsigned long timeout_ms) {
  interval = new OUTfloat(id, leaf, name, 0, width, min, max, color, false);
  outputs.push_back(interval);
  interval_per_ms = per_ms;
  interval_timeout_ms = timeout_ms;
}
// window: scale per `per_ms` from the pulses in each `w_ms` window, e.g. wind speed in m/s.
void Sensor_Pulse::addWindow(const char* leaf, const char* name, uint8_t width, float min, float max, const char* color,
  const unsigned long per_ms, const unsigned long w_ms) {
  window = new OUTfloat(id, leaf, name, 0, width, min, max, color, false);
  outputs.push_back(window);
  window_per_ms = per_ms;
  window_ms = w_ms;
}

// Count one pulse at `now` (sleepSafeMillis), unless it is too soon after the last. From the ISR, so in IRAM.
void IRAM_ATTR Sensor_Pulse::pulse(const uint32_t now) {
  const uint32_t n = words[W_COUNT];
  if (n) {
    const uint32_t gap = now - words[W_LAST]; // unsigned, so fine across the 49 day wrap
    if (gap < minGapMs) {
      return;
    }
    words[W_INTERVAL] = gap;
  }
  words[W_LAST] = now;
  words[W_COUNT] = n + 1;
}

// Every edge. Counts one only if the pin was idle before it and nothing had happened for
// SENSOR_PULSE_QUIET_US - so the first edge of a press, never the chatter of a release.
void IRAM_ATTR Sensor_Pulse::isr(void* arg) {
  Sensor_Pulse* p = (Sensor_Pulse*)arg;
  System_Power::pinFired(p->pin, CHANGE); // First - see power.h
  const uint32_t us = micros();
  #ifdef ESP32
    const uint8_t level = gpio_ll_get_level(&GPIO, p->pin); // digitalRead() is not in IRAM
  #else
    const uint8_t level = digitalRead(p->pin); // in IRAM on ESP8266
  #endif
  const bool quiet = (us - p->lastEdgeUs) >= SENSOR_PULSE_QUIET_US; // unsigned - fine across the wrap
  const bool wasIdle = (p->lastLevel != p->activeLevel);
  p->lastEdgeUs = us;
  p->lastLevel = level; // in a burst only the last read is reliable - and it is the one kept
  if (quiet && wasIdle) {
    // millis() is safe in an ISR, sleepSafeMillis() (gettimeofday) may not be - hence the offset
    p->pulse(millis() + p->clockOffset);
  }
}

/* lastLevel from the pin itself, once there has been no edge for a while. The ISR keeps it right
 * while awake, but a release while asleep raises no interrupt - without this the next press would
 * look like part of a release, and not be counted.
 */
void Sensor_Pulse::resyncLevel() {
  noInterrupts();
  if ((micros() - lastEdgeUs) >= 10 * SENSOR_PULSE_QUIET_US) {
    lastLevel = digitalRead(pin);
  }
  interrupts();
}

// A pulse woke the node. After a deep sleep this is before setup(): only `words` is ready, which is all it uses.
bool Sensor_Pulse::wokeByPin(const uint8_t p) {
  (void)p;
  const uint32_t now = frugal_iot.powercontroller->sleepSafeMillis();
  noInterrupts(); // Against the ISR, after a light sleep
  pulse(now);
  lastLevel = activeLevel; // pressed - so the release that follows is not counted
  lastEdgeUs = micros();
  interrupts();
  #ifdef SENSOR_PULSE_DEBUG
    Serial.print(id); Serial.print(F(" woken, count ")); Serial.println(count());
  #endif
  return true; // Back to sleep
}

// Pulses counted since power on - kept across deep sleep in the RTC words.
uint32_t Sensor_Pulse::count() {
  return words[W_COUNT];
}

// Called by System_Power early after a deep-sleep wake, so pulses during boot are caught.
void Sensor_Pulse::wakePinSetup(const uint8_t p) {
  (void)p;
  attach();
  #ifdef SENSOR_PULSE_DEBUG
    attachMs = millis(); // printed from loop() - a USB Serial is not up this soon after a wake
  #endif
}

// Normal setup: reads scale and tare from the FS, attaches the interrupt if the wake path did not.
// The first window opens at the first periodic read, straight after this.
void Sensor_Pulse::setup() {
  Sensor::setup(); // powerUp(), readConfigFromFS() - scale and tarecount
  if (!attached) { // Not registered for wake, or ESP8266 - nothing called wakePinSetup()
    attach();
    #ifdef SENSOR_PULSE_DEBUG
      attachMs = millis();
    #endif
  }
}

// Only `words` and the constructor's fields - this may run before setup(), see System_Base::wakePinSetup()
void Sensor_Pulse::attach() {
  #ifdef ESP32
    gpio_hold_dis((gpio_num_t)pin); // The IDF holds a deep-sleep wake pin (C3) - pinMode() would not take
    pinMode(pin, (activeLevel == LOW) ? INPUT_PULLUP : INPUT_PULLDOWN);
  #else
    pinMode(pin, (activeLevel == LOW) ? INPUT_PULLUP : INPUT); // ESP8266: no pull-downs but GPIO16
  #endif
  clockOffset = frugal_iot.powercontroller->sleepSafeMillis() - millis();
  lastLevel = digitalRead(pin); // after a deep-sleep wake the switch may still be closed
  lastEdgeUs = micros();
  attachInterruptArg(digitalPinToInterrupt(pin), isr, this, CHANGE);
  attached = true;
}

// Open this cycle's window for the window output, from now and the current count.
void Sensor_Pulse::startWindow() {
  windowStart = millis();
  windowStartCount = count();
  windowOpen = true;
}

// Just before a sleep. Pulses on a pin not woken for are not counted while asleep, so stop the ISR,
// and pull the pin to the level it is at - a closed switch then draws no current through the pull-up.
void Sensor_Pulse::prepare() {
  Sensor::prepare();
  #ifdef ESP32 // ESP8266 has no pull-downs (but GPIO16), so leave it as it is
    if (!wakes && attached) {
      detachInterrupt(digitalPinToInterrupt(pin));
      pinMode(pin, digitalRead(pin) ? INPUT_PULLUP : INPUT_PULLDOWN);
      attached = false;
    }
  #endif
}

// After a light sleep: re-attach a pin prepare() parked, re-align the ISR's clock and pin level, and drop a window the sleep cut short.
void Sensor_Pulse::recover() {
  Sensor::recover();
  if (!attached) {
    attach(); // Back to its normal pull, and the ISR
  }
  clockOffset = frugal_iot.powercontroller->sleepSafeMillis() - millis();
  resyncLevel();
  windowOpen = false; // Pulses during the sleep were not counted unless woken for, so it would read low; the next periodic read opens a new one
}

// Every pass: keeps the ISR's clock and pin level current, and publishes the window output once, when it ends.
void Sensor_Pulse::loop() {
  // Every pass, so the ISR's clock follows an NTP step within 10ms
  clockOffset = frugal_iot.powercontroller->sleepSafeMillis() - millis();
  resyncLevel();
  #ifdef SENSOR_PULSE_DEBUG
    if (attachMs && (millis() > 3000)) {
      Serial.printf("%s ISR attached %lu ms after boot, fast path at %lu ms\n", id, attachMs,
        frugal_iot.powercontroller->fastPathMs);
      #ifdef SYSTEM_POWER_DEBUG
        if (frugal_iot.powercontroller->fastPathCaught == 2) {
          Serial.println(F("Power: a pulse was found during this boot, and counted"));
        }
      #endif
      attachMs = 0;
    }
    if (count() != debugCount) { // Each pulse as it is counted - the ISR cannot print
      debugCount = count();
      Serial.printf("%s pulse %lu, %lu ms after the one before\n", id, (unsigned long)debugCount,
        (unsigned long)words[W_INTERVAL]);
    }
  #endif
  if (window && windowOpen) {
    const unsigned long elapsed = millis() - windowStart;
    if (elapsed >= window_ms) {
      const uint32_t c = count();
      window->set(scale * (float)(c - windowStartCount) * (float)window_per_ms / (float)elapsed);
      #ifdef SENSOR_PULSE_DEBUG
        Serial.printf("%s window: %lu pulses in %lu ms\n", id, (unsigned long)(c - windowStartCount), elapsed);
      #endif
      windowOpen = false; // Until the next periodic read - one message per cycle, not one per window
    }
  }
}

// Each periodic read: sets total from the count, interval (rate) from the last gap, decaying if overdue,
// and opens the window, which loop() publishes when it ends.
// No side effects - see System_Base::okToSleep(). recover() also drops a window, for a sleep that is not asked first.
bool Sensor_Pulse::okToSleep(const unsigned long ms, const uint16_t how) {
  (void)ms; (void)how;
  return !windowOpen;
}

void Sensor_Pulse::readValidateConvertSet() {
  const uint32_t c = count();
  if (total) {
    total->set(scale * (float)c);
  }
  if (interval) {
    float rate = 0.0;
    const uint32_t iv = words[W_INTERVAL];
    if (iv) { // 0 until there have been two pulses
      const uint32_t since = frugal_iot.powercontroller->sleepSafeMillis() - words[W_LAST];
      if (since < interval_timeout_ms) {
        rate = scale * (float)interval_per_ms / (float)((since > iv) ? since : iv); // Overdue - decaying
      }
    }
    interval->set(rate);
  }
  if (window) {
    startWindow();
  }
  #ifdef SENSOR_PULSE_DEBUG
    Serial.printf("%s count %lu interval %lu scale %f\n", id, (unsigned long)c, (unsigned long)words[W_INTERVAL], scale);
  #endif
}

// Handles scale, tare and calibrate (see pulse.h) from the portal or FS; anything else goes to Sensor.
void Sensor_Pulse::dispatch(System_Message &msg) {
  if (msg.isSet() && (msg.module() == id)) {
    const String leaf = msg.leaf();
    if (leaf == "scale") { // From the portal, or replayed from the FS
      const float v = msg.payload.toFloat();
      if (v > 0) {
        scale = v;
        msg.maybeWriteToFSandEcho();
      }
      return;
    } else if (leaf == "tarecount") { // Only from the FS - see tare
      tareCount = msg.payload.toInt();
      return;
    } else if (leaf == "tare") {
      tareCount = count();
      writeConfigToFS("tarecount", String(tareCount));
      return;
    } else if (leaf == "calibrate") {
      if (tareCount > count()) { // The count was lost to a power cut since the tare
        tareCount = 0;
      }
      const uint32_t pulses = count() - tareCount;
      const float v = msg.payload.toFloat();
      if (pulses && (v > 0)) {
        scale = v / pulses;
        writeConfigToFS("scale", String(scale, 6));
      }
      #ifdef SENSOR_PULSE_DEBUG
        Serial.printf("%s calibrate %f over %lu pulses: scale %f\n", id, v, (unsigned long)pulses, scale);
      #endif
      return;
    }
  }
  Sensor::dispatch(msg);
}

// Captive portal: the outputs, then scale, a tare button and the calibrate box.
void Sensor_Pulse::captiveLines(AsyncResponseStream* response) {
  Sensor::captiveLines(response); // The outputs
  frugal_iot.captive->addNumber(response, id, "scale", String(scale, 4), T->Scale, 0, 1000);
  frugal_iot.captive->addButton(response, id, "tare", "1", T->Tare);
  frugal_iot.captive->addNumber(response, id, "calibrate", "0", T->Calibrate, 0, 100000);
}
