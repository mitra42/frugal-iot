/*
 * Sensor_Sampled - see sensor/sampled.h
 */

#include "_settings.h"  // Settings for what to include etc
#include <Arduino.h>
#include "sensor/sampled.h"
#include "misc.h" // For shouldBeDefined()

Sensor_Sampled::Sensor_Sampled(const char* const id, const char * const name, uint8_t width, float min, float max, const char* color, bool retain)
  : Sensor_Float(id, name, width, min, max, color, retain)
  { }

Sensor_Sampled* Sensor_Sampled::takeMedian(uint8_t w, uint16_t m, uint16_t g) {
  wanted = w ? w : 1;
  maxReads = (m < wanted) ? wanted : m;
  gapMs = g;
  delete[] samples; // A second call replaces the buffer - no-op on nullptr
  samples = (wanted > 1) ? new int[wanted] : nullptr;
  return this;
}

// Every subclass overrides this - see the vtable note on Sensor_Float::readFloat()
bool Sensor_Sampled::readRaw(int &raw) { shouldBeDefined(); return false; }

float Sensor_Sampled::convert(int raw) {
  return raw;
}

bool Sensor_Sampled::readMedian(int &result) {
  int one;                                     // wanted == 1 needs no buffer
  int* const buf = samples ? samples : &one;
  uint8_t n = 0;                               // Good readings kept, sorted
  uint16_t reads = 0;
  #ifdef SENSOR_SAMPLED_DEBUG
    Serial.print(id); Serial.print(F(":"));    // Each subclass's readRaw() prints its readings after this
  #endif
  while ((n < wanted) && (reads < maxReads)) {
    if (reads && gapMs) {
      delay(gapMs); // Not sleepSafeMillis as this is a sub-second wait
    }
    int raw;
    if (readRaw(raw)) {                        // Bad ones are dropped, not folded into the median
      uint8_t j = n++;
      while (j && (buf[j - 1] > raw)) {        // Insertion sort, as they arrive
        buf[j] = buf[j - 1];
        j--;
      }
      buf[j] = raw;
      #ifdef SENSOR_SAMPLED_DEBUG
        Serial.print(F("=")); Serial.print(raw); // After whatever readRaw() printed, e.g. HC-SR04's us
      #endif
    } else {
      #ifdef SENSOR_SAMPLED_DEBUG
        Serial.print(F("=bad")); // Not raw - readRaw() need not have set it
      #endif
    }
    reads++;
  }
  if (n) {
    result = (n & 1) ? buf[n / 2] : (buf[n / 2 - 1] + buf[n / 2]) / 2; // Even: mean of the middle two, rounded down
  }
  #ifdef SENSOR_SAMPLED_DEBUG
    Serial.print(F(" - ")); Serial.print(n); Serial.print(F(" good of ")); Serial.print(reads);
    if (n) {
      Serial.print(F(", median ")); Serial.print(result);
    }
  #endif
  return n > 0;
}

float Sensor_Sampled::readValidateConvert() {
  float vv = NAN;
  int raw;
  if (readMedian(raw)) {
    const float v = convert(raw);
    if (validate(v)) {
      vv = v;
    }
  }
  #ifdef SENSOR_SAMPLED_DEBUG
    Serial.print(F(" -> ")); Serial.println(vv);
  #endif
  return vv;
}
