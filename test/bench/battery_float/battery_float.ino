// Behind the battery-floating thresholds in src/sensor/battery.h: what a battery pin reads, plain and under each internal pull.
// Standalone - no Frugal-IoT - so it shows the chip, not the library. ESP32 family only.
//
// Run on a C3 Pico with nothing on pin 3, then on a board with a battery and divider.
// Arduino IDE: open this folder, pick the board, upload, Serial Monitor at 115200.
// PlatformIO:  cd test/bench/battery_float && pio run -e c3_pico -t upload -t monitor
//
// Every row is one round, all millivolts at the pin (before any divider):
//   plain     analogReadMilliVolts with no pull - what Sensor_Battery reads today
//   dn0 dn100 dn10k  pull-down set with gpio_pulldown_en after the pin is attached, read at once,
//                    after 100 us, after 10 ms
//   up0 up100 up10k  the same with the pull-up
//   after            plain read once both pulls are off again - does the test leave the pin biased?
// A floating pin should follow a pull at once; a divider with a capacitor should barely move in 100 us.
// Every ROUNDS rounds a summary gives min and max of each column.

#include <Arduino.h>
#include "driver/gpio.h"

#ifndef BATTERY_FLOAT_PIN
  #define BATTERY_FLOAT_PIN 3   // C3 Pico's battery pin; -D BATTERY_FLOAT_PIN=n for another board
#endif
#define ROUNDS 30
#define ROUND_MS 2000           // well apart, as the variation on a floating pin is between reads, not within one

const gpio_num_t gpin = (gpio_num_t)BATTERY_FLOAT_PIN;
enum { PLAIN, DN0, DN100, DN10K, UP0, UP100, UP10K, AFTER, COLS };
const char* names[COLS] = { "plain", "dn0", "dn100", "dn10k", "up0", "up100", "up10k", "after" };
int lo[COLS], hi[COLS];
int round_n = 0;

void pullsOff() {
  gpio_pulldown_dis(gpin);
  gpio_pullup_dis(gpin);
}

int readWithPull(bool up, uint32_t settle_us) {
  analogReadMilliVolts(BATTERY_FLOAT_PIN);   // attach to the ADC first, as it turns the pulls off when it does
  pullsOff();
  if (up) gpio_pullup_en(gpin); else gpio_pulldown_en(gpin);
  if (settle_us >= 1000) delay(settle_us / 1000); else if (settle_us) delayMicroseconds(settle_us);
  int mv = analogReadMilliVolts(BATTERY_FLOAT_PIN);
  pullsOff();
  return mv;
}

void resetSummary() {
  for (int c = 0; c < COLS; c++) { lo[c] = INT_MAX; hi[c] = INT_MIN; }
}

void setup() {
  Serial.begin(115200);
  delay(2000);                  // USB CDC on a C3 needs a moment before the first lines are seen
  analogSetAttenuation(ADC_11db);
  Serial.printf("\nbattery_float on pin %d\n", BATTERY_FLOAT_PIN);
  resetSummary();
  for (int c = 0; c < COLS; c++) Serial.printf("%s\t", names[c]);
  Serial.println();
}

void loop() {
  int v[COLS];
  v[PLAIN] = analogReadMilliVolts(BATTERY_FLOAT_PIN);
  v[DN0]   = readWithPull(false, 0);
  v[DN100] = readWithPull(false, 100);
  v[DN10K] = readWithPull(false, 10000);
  delay(200);                   // let a capacitor recover before the pull-ups, so each starts from the divider
  v[UP0]   = readWithPull(true, 0);
  v[UP100] = readWithPull(true, 100);
  v[UP10K] = readWithPull(true, 10000);
  v[AFTER] = analogReadMilliVolts(BATTERY_FLOAT_PIN);
  for (int c = 0; c < COLS; c++) {
    Serial.printf("%d\t", v[c]);
    lo[c] = min(lo[c], v[c]);
    hi[c] = max(hi[c], v[c]);
  }
  Serial.println();
  if (++round_n % ROUNDS == 0) {
    Serial.printf("--- %d rounds, min..max\n", round_n);
    for (int c = 0; c < COLS; c++) Serial.printf("%s %d..%d\n", names[c], lo[c], hi[c]);
    Serial.println("---");
    resetSummary();
  }
  delay(ROUND_MS);
}
