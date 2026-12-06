/* Frugal IoT - Rain Sensor
 *
 * See sensor/rain.h for the accumulation approach and its limits.
 * 
 */

#include "_settings.h"  // Settings for what to include etc

#include <Arduino.h>
#include "sensor/rain.h"
#include "Frugal-IoT.h" // For frugal_iot

Sensor_Rain::Sensor_Rain(const char* const id, const char * const name, uint8_t p, float max, float s, const char* color, bool r)
  : Sensor_Analog(id, name, p, 2, DEFAULT_rain_rain_min, max, 0, s, color, r),
    accumulated(0.0),
    mm(new OUTfloat(id, "mm", "Accumulated mm", 0, 2, DEFAULT_rain_rain_min, max, color, false))
  {
    outputs.push_back(mm);
    takeMedian(SENSOR_RAIN_MEDIAN);
    setDefaultColor(DEFAULT_rain_rain_color);
  }

void Sensor_Rain::setup() {
  Sensor_Float::setup(); // Will readConfigFromFS and set offset and scale if persisted
  pinMode(pin, INPUT); //  INPUT if using the LM393 board INPUT_PULLUP if bare connection 
  if (!offset) { // Not read from FS and never tared - assume dry at first boot
    //offset = analogRead(pin); //TODO-230 propbably wrong, as not consistent solid reading
    offset = 4095;  // Most configurations will read the max when dry  - this may be different on boards with other than 12 bit ADC
  }
  last_read_ms = frugal_iot.powercontroller->sleepSafeMillis();
}

int Sensor_Rain::readInt() {
  const int raw = analogRead(pin); // Dry reads near ADC max, wetter reduces it
  return raw;
}
// raw is measured in some unit x (ADC counts of wetness here); accumulated is
// therefore in x-seconds, and scale is in mm per x-second, so the instantaneous
// rain rate in mm/hr is wetness * scale * 60 * 60.
float Sensor_Rain::convert(const int raw) {
  const unsigned long now = frugal_iot.powercontroller->sleepSafeMillis();
  const float dt_secs = (now - last_read_ms) / 1000.0;
  last_read_ms = now;
  const int wetness = offset - raw; // Assumed linear with rainfall rate - see rain.h
  float mm_per_hr = 0.0;
  if (wetness > 0) {
    accumulated += wetness * dt_secs;
    mm_per_hr = wetness * scale * 60 * 60;
  }
  mm->set(accumulated * scale);
  #ifdef SENSOR_RAIN_DEBUG
    // No F() in printf - ESP8266 has no printf(__FlashStringHelper*); see the note in mqtt.cpp
    Serial.printf("%s raw: %d offset %d scale %f dt %f acc %f mm/hr %f\n",
      id, raw, offset, scale, dt_secs, accumulated, mm_per_hr);
  #endif
  return mm_per_hr;
}


void Sensor_Rain::tare() {
  Sensor_Analog::tare(); // sets offset from readMedian() to reject noise
  accumulated = 0.0;
  mm->set(0.0);
  #ifdef SENSOR_RAIN_DEBUG
    Serial.print(F("Rain tare: offset=")); Serial.println(offset);
  #endif
}

void Sensor_Rain::calibrate(const float measured_mm) {
  if (accumulated != 0.0) { // Avoid divide by zero if calibrate is called before any rain has accumulated
    scale = measured_mm / accumulated;
  }
  #ifdef SENSOR_RAIN_DEBUG
    Serial.printf("Rain calibrate: measured=%f acc=%f scale=%f",
      measured_mm, accumulated, scale);
  #endif
}

void Sensor_Rain::captiveLines(AsyncResponseStream* response) {
  frugal_iot.captive->addButton(response, id, "output", "0", T->Tare);
  frugal_iot.captive->addNumber(response, id, "output", String(mm->floatValue(),3), T->Calibrate, 0, output->max);
}
