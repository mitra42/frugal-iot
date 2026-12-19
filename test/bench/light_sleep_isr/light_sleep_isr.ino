// Bench sketch for docs/PULSE_PLAN.md: when a GPIO wakes the chip from light sleep, does the pin's
// ISR (attached FALLING) also fire - once, never, or repeatedly while the pin is held?
// Standalone - no Frugal-IoT - so it shows the chip, not the library. ESP32 family only.
//
// Wire a switch (or a jumper) from LSISR_PIN to GND. Internal pull-up, as Sensor_Pulse would use.
// PlatformIO:  cd test/bench/light_sleep_isr && pio run -e fiot02 -t upload -t monitor
// Arduino IDE: open this folder, set LSISR_PIN below, upload, Serial Monitor at 115200.
//
// Each cycle: awake AWAKE_MS (presses here are the baseline - one ISR per press), then light sleep
// for up to SLEEP_MS with GPIO wake on LOW. Press during the sleep, both a short tap and a hold.
// After each wake it prints:
//   cause      TIMER or GPIO
//   isr@wake   ISR calls between going to sleep and the first instruction after the wake
//   isr+100ms  ISR calls in the next 100 ms - many while held means the wake left a LEVEL interrupt on
//   pin        level at the wake, and after the 100 ms
// Then RESTORE (0 or 1, toggled each cycle) decides whether gpio_wakeup_disable() and FALLING are
// put back before the awake window - shows whether the awake ISR still works without restoring.
//
// Expected answers, one of:
//   isr@wake 1, isr+100ms 0           - the ISR fires once; Power_Light needs no wake-cause check
//   isr@wake 0                        - it does not; the wake cause has to be checked
//   isr+100ms large while held        - gpio_wakeup_enable() switched the pin to level; must restore

#include <Arduino.h>
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "isr.h" // in its own file: the .ino prototype generator clashes with IRAM_ATTR

#ifndef LSISR_PIN
  #define LSISR_PIN 1
#endif
#define AWAKE_MS 5000
#define SLEEP_MS 15000
#ifndef FIX_IN_ISR
  #define FIX_IN_ISR 1 // 1: the ISR puts the edge back, as the library's pinFired() does. 0: the raw chip behaviour
#endif

const gpio_num_t gpin = (gpio_num_t)LSISR_PIN;
bool restore = true;
char last[120] = ""; // the last wake's result - printed again, in case the monitor was still reconnecting


void armFalling() {
  attachInterrupt(digitalPinToInterrupt(LSISR_PIN), onPulse, FALLING);
}

void setup() {
  Serial.begin(115200);
  delay(2000);
  pinMode(LSISR_PIN, INPUT_PULLUP);
  isrPin = LSISR_PIN;
  fixInIsr = FIX_IN_ISR;
  armFalling();
  Serial.printf("light_sleep_isr on GPIO%d, edge fixed in ISR: %d\n", LSISR_PIN, FIX_IN_ISR);
}

void loop() {
  uint32_t a = isrCount;
  uint32_t ag = gapCount;
  // restore has already been toggled for the next sleep, so the last wake's is its opposite
  Serial.printf("Awake %d ms - press now (last wake restored the edge: %s)\n", AWAKE_MS,
    last[0] ? (restore ? "no" : "yes") : "n/a");
  delay(AWAKE_MS);
  Serial.printf("  awake presses counted: %lu (with %dms gap: %lu)\n", (unsigned long)(isrCount - a), GAP_MS,
    (unsigned long)(gapCount - ag));
  if (last[0]) {
    Serial.printf("  (again) %s\n", last);
  }

  Serial.printf("Light sleep up to %d ms - press, or hold, now\n", SLEEP_MS);
  Serial.flush();
  gpio_wakeup_enable(gpin, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup((uint64_t)SLEEP_MS * 1000ULL);
  #if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
    Serial.end(); // USB Serial/JTAG does not survive light sleep - as System_Power::sleep()
  #endif
  const uint32_t before = isrCount;
  const uint32_t beforeGap = gapCount;
  esp_light_sleep_start();
  const uint32_t atWake = isrCount;      // first thing after the wake
  const uint32_t atWakeGap = gapCount;
  const int pinAtWake = digitalRead(LSISR_PIN);
  delay(100);
  const uint32_t after100 = isrCount;
  const int pinAfter = digitalRead(LSISR_PIN);
  const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  if (restore) {
    gpio_wakeup_disable(gpin);
    armFalling();
  }
  #if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
    Serial.begin(115200);
    delay(1500); // let the host re-enumerate
  #endif
  snprintf(last, sizeof(last), "cause %s  isr@wake %lu (gap %lu)  isr+100ms %lu  pin %d -> %d  restore=%d",
    cause == ESP_SLEEP_WAKEUP_GPIO ? "GPIO" : cause == ESP_SLEEP_WAKEUP_TIMER ? "TIMER" : "other",
    (unsigned long)(atWake - before), (unsigned long)(atWakeGap - beforeGap), (unsigned long)(after100 - atWake), pinAtWake, pinAfter, restore);
  Serial.printf("  %s\n", last);
  restore = !restore;
}
