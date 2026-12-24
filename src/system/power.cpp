/* Frugal IoT - System Power
 * Manage power and main loop 
 * 
 * This module manages power handling, it handles decisions about when and how to sleep, and what to do when returning. 
 * 
 * There is a bitmap that defines the details, and a set of constants that group them, not all options are tested on all 
 * devices, so if in doubt stick with:
 * - Power_Loop. - never sleep;
 * - Power_Light - shorter sleeps, memory retained
 * - Power_Deep  - sleep longer periods with - memory is cleared on recovery
 * 
 * An important distinction is millis() vs sleepSafeSecs(), the latter, apart from being in seconds, keeps track over Light and Deep Sleep periods
 * 
 * This module also handles low battery. On wakeup on a device with SENSOR_BATTERY_PIN a call to configure_battery will 
 * check for a dangerously low battery, and if seen will go into a deep sleep for a configurable period before checking again
 * This is to avoid the "brown-out" condition (bug) on some chips (especially ESP-C3) that below some point will wedge and can only 
 * be brought back by power going to zero and back again.  
 * 
 * Normal control flow is .... 
 * System_Frugal::loop calls maybeSleep which if its the right time calls prepare sleep recover 
 * Except ... Deep sleep starts from scratch, like a reboot - and calls recover from setup
 *
 * ESP32 has all of the modes. ESP8266 has Power_Deep (and Power_Panic) only - see TIMER_LENGTH below
 * for what it keeps across the sleep and how. Anything else runs as Power_Loop, see setMode().
 * 
 * Before any sleep every module is asked okToSleep() (System_Base), and any one can refuse.
 *
 * Power_Lora (ExternalSleepBit) works in two layers - see maybeSleep() and "External sleep" below:
 *   Peripherals - maybeSleep() runs prepare() at the end of wake_ms and recover() at the end of the
 *     cycle, but does not sleep: the node is "dormant" between them, with the CPU still running.
 *   CPU - LoRaMesher light-sleeps it between its own slots, asking first through
 *     externalSleepRequest(); allowed only while dormant, and only if it will wake before the cycle ends.
 * 
 * Required: None
 *
 * https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/sleep_modes.html
 */


#include <Arduino.h> // Required to get sdkconfig.h to get CONFIG_IDF_TARGET_xxx
#include <sys/time.h>        // gettimeofday()/settimeofday() - the sleep-safe clock, see sleepSafeSecs()
#ifdef ESP32 // Light sleep, and the ESP32's own deep sleep - the ESP8266's is in Esp.h via Arduino.h
  // Next three .h might or might not be needed
  #include "esp_pm.h"
  #include "esp_wifi.h"
  #include "esp_sleep.h"
  #include "driver/uart.h"   // To allow disabling UART
  // To allow printing task list - which doesnt work anyway!
  //#include "freertos/FreeRTOS.h"
  //#include "freertos/task.h"
#endif
#include "_settings.h"
#include "system/power.h"
#include "system/interface.h"
#include "misc.h" // pinsPowerUp / pinsPowerDown - System_Power is not a System_SensorActuator
#include <initializer_list> // for (pin : {SYSTEM_RELEASE_PINS})
#ifdef ESP32
  #include "driver/gpio.h" // gpio_deep_sleep_hold_en, gpio_wakeup_enable
  #include "soc/soc_caps.h"
  #include "hal/gpio_ll.h" // pinFired() - inline, so usable from an ISR in IRAM
  #include "soc/gpio_struct.h"
  #if SOC_PM_SUPPORT_EXT1_WAKEUP
    #include "driver/rtc_io.h" // The RTC pulls for an ext1 wake
  #endif
#endif
#include "system/frugal.h"

// Low battery configuration ======
#ifndef SYSTEM_POWER_LOW_MV
  #define SYSTEM_POWER_LOW_MV 3400.0
#endif
#ifndef SYSTEM_POWER_BAD_READING_MV
  // Any readings below this point are likely bad readings as device wouldnt be alive at 2.5V 
  // This may need tweaking with experience
  // A floating pin is caught before this on ESP32 (Sensor_Battery::floating); this still covers ESP8266 and input-only pins
  #define SYSTEM_POWER_BAD_READING_MV 2500.0
#endif
//#define SYSTEM_POWER_LOW_MS 10000
#ifndef SYSTEM_POWER_LOW_MS
  // Presume solar. 15 min, not an hour, so a node does not lose up to an hour of the morning once the panel
  // is charging - a check is a boot and an ADC read, small next to the deep sleep current between them
  #define SYSTEM_POWER_LOW_MS (15 * 60 * 1000) // TODO-194 try longer or shorter levels
#endif

#ifndef SYSTEM_POWER_LOCK_WAIT_MS
  // How long an external sleep request waits for loop() to finish its pass. Comes out of
  // LoRaMesher's wake guard (100ms by default), so keep it well under that.
  #define SYSTEM_POWER_LOCK_WAIT_MS 20
#endif
#ifndef SYSTEM_POWER_EXTERNAL_MARGIN_MS
  // An external sleep must end at least this long before the cycle does - the sleep starts a little
  // after it is allowed, and maybeSleep() must find the cycle over only once the CPU is awake again.
  #define SYSTEM_POWER_EXTERNAL_MARGIN_MS 100
#endif
#ifndef SYSTEM_POWER_MIN_SLEEP_MS
  // A sleep shorter than this is skipped - prepare() and recover() cost more than it saves, at
  // least SYSTEM_POWER_ON_DELAY plus a WiFi reconnect when PauseWiFiBit is set.
  #define SYSTEM_POWER_MIN_SLEEP_MS 100
#endif

/* Not using - without a better indicator it could just leave the chip in a deep-sleep state
#ifndef SYSTEM_POWER_PANIC_MV
  #define SYSTEM_POWER_PANIC_MV 3300.0 // Still droppong 
#endif
*/
// ===============
/*
// Wont work in Arduino framework 
void printTaskList() {
  char buf[1024];
  vTaskList(buf);
  Serial.println(F("Task Name\tStatus\tPrio\tStack\tNum"));
  Serial.println(buf);
}
*/

// ==== Setup a safe place in RTC memory to store timers we want to span sleep periods. 

#define TIMER_LENGTH 8 // Can make this longer (and add to initialization) if ever need >4 timers.
#ifdef ESP32
  // Timers stored in seconds; uint32_t rolls over at 136 years vs 49 days for millis-based unsigned long.
  RTC_DATA_ATTR uint32_t timers[TIMER_LENGTH] = {0,0,0,0,0,0,0,0}; // Array used by entities - currently using max four (OTA, Discovery, time, Watchdog)
#elif defined(ESP8266)
/* ESP8266: what deep sleep does to the timers and the clock.
 *
 * An ESP8266 keeps nothing through deep sleep but 512 bytes of RTC user memory - RAM is gone, and
 * the clock (micros64() plus an offset in RAM) is back at 1970. So the timers LIVE in that memory,
 * as they do in RTC_DATA_ATTR on an ESP32: word-sized accesses to RTC_USER_MEM are the memory, no
 * copying. What RTC_DATA_ATTR gets from the loader and this does not is zeroing on a cold boot -
 * the words hold whatever they held - so pre_setup() clears them on any boot that is not a
 * deep-sleep wake. The clock is written by sleep() as the time the wake is DUE and put back by
 * pre_setup() on the wake, so sleepSafeSecs() carries on roughly where it would have on an ESP32:
 * a few percent out per sleep (the ESP8266's RTC oscillator is not calibrated against anything),
 * which the relative timers do not mind and NTP corrects when there is any.
 *
 * A soft reset (OTA, system_restart) between sleeps is not a deep-sleep wake, so it clears the
 * timers and starts the clock over, which is what an ESP32 does on a power cycle.
 *
 * The user area is 128 4-byte words; this takes 10 from SYSTEM_POWER_RTC_OFFSET and the rest is
 * the sketch's. The core itself only uses the system area below it.
 *
 * Waking from deep sleep at all needs D0 (GPIO16) wired to RST - the chip pulses it when the timer
 * fires - and ESP.deepSleepMax() (about three and a half hours) is as long as the timer goes; a
 * longer sleep is cut to that, so a longer cycle just gets a wake it did not ask for.
 */
  #ifndef SYSTEM_POWER_RTC_OFFSET
    #define SYSTEM_POWER_RTC_OFFSET 96 // In words of the user area - the same units as ESP.rtcUserMemoryRead()
  #endif
  static_assert((SYSTEM_POWER_RTC_OFFSET + TIMER_LENGTH + 2) <= 128, "SYSTEM_POWER_RTC_OFFSET too high - the user area is 128 words");
  static volatile uint32_t* const timers = RTC_USER_MEM + SYSTEM_POWER_RTC_OFFSET; // TIMER_LENGTH words
  static volatile uint32_t* const wakeDueSecs = timers + TIMER_LENGTH; // Then two words of clock
  static volatile uint32_t* const wakeDueUsecs = timers + TIMER_LENGTH + 1;
#else
  uint32_t timers[TIMER_LENGTH] = {0,0,0,0,0,0,0,0}; // Array used by entities
#endif

/* Words for modules - see rtc_next() in power.h. Not shifted with the timers. On ESP8266 only RAM -
 * it has no GPIO wake, so a pulse count is only kept while awake anyway; RTC user memory would be
 * the place if that is ever wanted.
 */
#ifdef ESP32
  RTC_DATA_ATTR static uint32_t rtcWords[SYSTEM_POWER_RTC_WORDS] = {0};
  // When the current deep sleep is due to end, as sleepSafeMillis() - so a pin wake can sleep the rest
  RTC_DATA_ATTR static uint32_t rtcWakeDueMs = 0;
  // The wake pins armed - so idle - for the current deep sleep; 0 if none. See pinWakeCount().
  RTC_DATA_ATTR static uint64_t rtcArmedPins = 0;
#else
  static uint32_t rtcWords[SYSTEM_POWER_RTC_WORDS] = {0};
#endif
volatile bool System_Power::wakeRequested = false;
//TODO-23 think about roll-over of timers and routines that test against a number maybe not rolled over

// ======

/* Was an RTC_DATA_ATTR wake_count, incremented in a wake stub (esp_wake_deep_sleep) and tested
 * for non-zero. The chip records why it booted, which is the same fact without the stub, and the
 * ESP8266 records it too, so the test can be made everywhere rather than under #ifdef ESP32.
 */
bool System_Power::wokeFromDeepSleep() {
  #ifdef ESP32
    return (esp_reset_reason() == ESP_RST_DEEPSLEEP);
  #elif defined(ESP8266)
    return (ESP.getResetInfoPtr()->reason == REASON_DEEP_SLEEP_AWAKE);
  #else
    return false;
  #endif
}

// Very basic power constructor, power_configure does most of the work
System_Power::System_Power()
: System_Base("power", "Power Controller"),
  mode(Power_Loop),
  cycle_ms(10000),
  cycleStart(0L), // not sleepSafeSecs() as by definition dont sleep before this
  wake_ms(10000),
  timer_index(0)
{ }

// wake, cycle and mode are exactly what dispatch() below accepts and stores
void System_Power::statusLines(Print* out, bool full) {
  System_Base::statusLines(out, full);
  statusLine(out, "wake", String(wake_ms));
  statusLine(out, "cycle", String(cycle_ms));
  statusLine(out, "mode", String((int)mode));
}

// The power module can be configured - from the SPIFFS, Captive or MQTT 
// beware that changing power mode while running may not always do what is expected and a restart may be recommended. 
void System_Power::dispatch(System_Message &msg) {
  //TODO-23 allow changing type of power mgmt - e.g. from Deep to Loop
  if (msg.isSet() && (msg.module() == id)) {
    bool dispatched = false;
    float v = msg.payload.toFloat(); // Maybe NaN if string malformed
    if (msg.leaf() == "wake") {
      wake_ms = v;
      dispatched = true;
    } else if (msg.leaf() == "cycle") {
      cycle_ms = v;
      dispatched = true;
    } else if (msg.leaf() == "mode") {
      // TODO-23x this will almost certainly fail, switching modes isnt this easy!
      setMode((System_Power_Type)msg.payload.toInt());
      dispatched = true;
    } else {
      System_Base::dispatch(msg);
      // Drops through, dispatched=false
    }
    if (dispatched) {
      msg.maybeWriteToFSandEcho();
    }
  }
}

// Allow configuring via Captive - should probably do a device reset if change the mode (which is not currently supported here)
// TODO allow mode change from captive
void System_Power::captiveLines(AsyncResponseStream* response) {
  //TODO-23x add mode switch
  frugal_iot.captive->addNumber(response, id, "cycle", String(cycle_ms), T->CycleTime, 0, (60*60*1000));
  frugal_iot.captive->addNumber(response, id, "wake", String(wake_ms), T->WakeTime, 20000, cycle_ms);
}

// ================== manage a set of sleep-safe times - see control_blinken for example of usage =====================
// Return an index of an unused timer, note if timer_set not called it will initialize to 0L and trigger on next timer_expired
uint8_t System_Power::timer_next() {
  if (timer_index >= TIMER_LENGTH) { 
    Serial.println(F("ERROR - using too many timers"));
  }
  return timer_index++;
}
uint32_t System_Power::timer(uint8_t i) {
  return timers[i];
}
void System_Power::timer_set(const uint8_t i, const uint32_t t_secs) {
    timers[i] = sleepSafeSecs() + t_secs;
}
// Absolute form - see power.h. sleepSafeSecs() IS the epoch, so there is nothing to convert.
void System_Power::timer_set_to(const uint8_t i, const uint32_t t_secs_absolute) {
    timers[i] = t_secs_absolute;
}
bool System_Power::timer_expired(const uint8_t i) {
  return (timer(i) <= sleepSafeSecs());
}
// See power.h. A timer of 0 is left alone - that is the "never armed, fires on the first check"
// default, and shifting it would arm it.
void System_Power::timers_shift(const int64_t delta_secs) {
  for (uint8_t i = 0; i < TIMER_LENGTH; i++) {
    if (timers[i]) {
      const int64_t t = (int64_t)timers[i] + delta_secs;
      timers[i] = (t < 0) ? 0 : (uint32_t)t;
    }
  }
}
// Bound the damage from a clock step of unknown size. Nothing in the library arms a timer for
// more than SYSTEM_OTA_S (an hour), so anything further out than max_secs is not a real interval
// - it is an interval measured against a clock that has since moved. Re-arm it to fire now:
// firing one cycle early is recoverable, waiting years is not.
void System_Power::timers_clampFuture(const uint32_t max_secs) {
  const uint32_t now = sleepSafeSecs();
  for (uint8_t i = 0; i < TIMER_LENGTH; i++) {
    if (timers[i] > (now + max_secs)) {
      timers[i] = now;
    }
  }
}

// ================== RTC words and wake-on-pin - see power.h ==================

uint8_t System_Power::rtc_next(const uint8_t n) {
  if (((uint16_t)rtc_index + n) > SYSTEM_POWER_RTC_WORDS) {
    Serial.println(F("ERROR - SYSTEM_POWER_RTC_WORDS too small")); // From a constructor, so may be lost if Serial not started
    return SYSTEM_POWER_RTC_NONE;
  }
  const uint8_t i = rtc_index;
  rtc_index += n;
  return i;
}
volatile uint32_t* System_Power::rtc_word(const uint8_t i) {
  return (volatile uint32_t*)&rtcWords[i];
}

#ifdef ESP32
// The GPIO interrupt type for an attachInterrupt() mode. Inline, so pinFired() stays in IRAM.
static inline gpio_int_type_t intrTypeFor(const uint8_t mode) {
  return (mode == CHANGE) ? GPIO_INTR_ANYEDGE : (mode == RISING) ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE;
}
#endif

bool System_Power::wakeOnPin(const uint8_t pin, const uint8_t level, System_Base* module, const uint8_t mode) {
  #ifdef ESP32
    if (wakePinCount >= SYSTEM_POWER_WAKE_PINS) {
      Serial.println(F("ERROR - SYSTEM_POWER_WAKE_PINS too small"));
      return false;
    }
    wakePins[wakePinCount++] = { pin, level, mode ? mode : (uint8_t)((level == LOW) ? FALLING : RISING), module };
    #if SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP // C3, C6: a fixed set, GPIO0-5 on a C3
      return (SOC_GPIO_DEEP_SLEEP_WAKE_VALID_GPIO_MASK >> pin) & 1;
    #elif SOC_PM_SUPPORT_EXT1_WAKEUP      // ESP32, S2, S3: any RTC GPIO
      return rtc_gpio_is_valid_gpio((gpio_num_t)pin);
    #else
      return false;
    #endif
  #else // ESP8266 - no GPIO wake
    (void)pin; (void)level; (void)module; (void)mode;
    return false;
  #endif
}

void IRAM_ATTR System_Power::pinFired(const uint8_t pin, const uint8_t mode) {
  #ifdef ESP32
    // gpio_ll is inline, so this stays in IRAM; gpio_set_intr_type() is in flash
    gpio_ll_set_intr_type(&GPIO, pin, intrTypeFor(mode));
  #else
    (void)pin; (void)mode;
  #endif
}

void IRAM_ATTR System_Power::requestWake() {
  wakeRequested = true;
}

/* Wait up to wait_ms for each pin to be idle - a reed still closed from the pulse that woke us -
 * then arm it. A pin still held is left out of this sleep: armed, it would wake the chip at once,
 * over and over. The pulse that ends the hold is then missed, but not the next one.
 */
uint64_t System_Power::armWakePins(const bool deep, const unsigned long wait_ms) {
  uint64_t mask = 0;
  #ifdef ESP32
    #if SOC_PM_SUPPORT_EXT1_WAKEUP
      uint64_t ext1 = 0;
      uint8_t ext1Level = LOW; // ext1 has one level for all its pins - the first pin's, others of the other level are skipped
    #endif
    for (uint8_t i = 0; i < wakePinCount; i++) {
      const WakePin& w = wakePins[i];
      const unsigned long start = millis();
      while ((digitalRead(w.pin) == w.level) && ((millis() - start) < wait_ms)) {
        delay(1);
      }
      if (digitalRead(w.pin) == w.level) {
        continue;
      }
      if (deep) {
        #if SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
          if (!((SOC_GPIO_DEEP_SLEEP_WAKE_VALID_GPIO_MASK >> w.pin) & 1)) {
            continue;
          }
          // The IDF sets the pull to the opposite of the level, and holds the pin, as it sleeps
          esp_deep_sleep_enable_gpio_wakeup(1ULL << w.pin,
            (w.level == LOW) ? ESP_GPIO_WAKEUP_GPIO_LOW : ESP_GPIO_WAKEUP_GPIO_HIGH);
        #elif SOC_PM_SUPPORT_EXT1_WAKEUP
          if (!rtc_gpio_is_valid_gpio((gpio_num_t)w.pin) || (ext1 && (w.level != ext1Level))) {
            continue;
          }
          ext1Level = w.level;
          ext1 |= (1ULL << w.pin);
          // The digital pull-up is off in deep sleep - use the RTC one, and keep its domain powered
          if (w.level == LOW) {
            rtc_gpio_pullup_en((gpio_num_t)w.pin);
            rtc_gpio_pulldown_dis((gpio_num_t)w.pin);
          } else {
            rtc_gpio_pulldown_en((gpio_num_t)w.pin);
            rtc_gpio_pullup_dis((gpio_num_t)w.pin);
          }
        #else
          continue;
        #endif
      } else {
        gpio_wakeup_enable((gpio_num_t)w.pin, (w.level == LOW) ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
      }
      mask |= (1ULL << w.pin);
    }
    #if SOC_PM_SUPPORT_EXT1_WAKEUP
      if (ext1) {
        esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON); // For the RTC pulls
        #if CONFIG_IDF_TARGET_ESP32 // The original ESP32 has ALL_LOW but no ANY_LOW - the same for one pin
          esp_sleep_enable_ext1_wakeup(ext1, (ext1Level == LOW) ? ESP_EXT1_WAKEUP_ALL_LOW : ESP_EXT1_WAKEUP_ANY_HIGH);
        #else
          esp_sleep_enable_ext1_wakeup(ext1, (ext1Level == LOW) ? ESP_EXT1_WAKEUP_ANY_LOW : ESP_EXT1_WAKEUP_ANY_HIGH);
        #endif
      }
    #endif
    if (!deep && mask) {
      esp_sleep_enable_gpio_wakeup();
    }
  #else
    (void)deep; (void)wait_ms;
  #endif
  return mask;
}

// After a light sleep. gpio_wakeup_enable() left the interrupt on the LEVEL - put the edge back,
// whether or not the ISR has already done so through pinFired().
void System_Power::disarmWakePins() {
  #ifdef ESP32
    for (uint8_t i = 0; i < wakePinCount; i++) {
      const WakePin& w = wakePins[i];
      gpio_wakeup_disable((gpio_num_t)w.pin);
      gpio_set_intr_type((gpio_num_t)w.pin, intrTypeFor(w.mode));
    }
  #endif
}

bool System_Power::wokeByPins(const uint64_t mask) {
  bool sleepAgain = true;
  for (uint8_t i = 0; i < wakePinCount; i++) {
    const WakePin& w = wakePins[i];
    if ((mask >> w.pin) & 1) {
      #ifdef SYSTEM_POWER_DEBUG
        Serial.print(F("Power: woken by pin ")); Serial.println(w.pin);
      #endif
      if (!w.module->wokeByPin(w.pin)) {
        sleepAgain = false;
      }
    }
  }
  if (wakeRequested) {
    wakeRequested = false;
    sleepAgain = false;
  }
  return sleepAgain;
}

/* See power.h. pre_setup() has run - Serial, the rail, the battery check, the filesystem - but no
 * module's setup(), and not WiFi. Going back to sleep here costs a boot, a rail switch and its
 * SYSTEM_POWER_ON_DELAY: a fraction of a second, a few hundred times an hour in heavy rain.
 */
void System_Power::pinWakeFastPath() {
  fastPathMs = millis(); // printed later by Sensor_Pulse under SENSOR_PULSE_DEBUG - USB is not up yet
  pinWakeCount(); // Does not return if back to sleep
  // After the count: the ISR attached sooner might take the release of the pulse that woke it
  for (uint8_t i = 0; i < wakePinCount; i++) {
    wakePins[i].module->wakePinSetup(wakePins[i].pin);
  }
}

void System_Power::pinWakeCount() {
  #ifdef ESP32
    if (!wakePinCount || !wokeFromDeepSleep()) {
      return;
    }
    uint64_t mask = 0;
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    #if SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
      if (cause == ESP_SLEEP_WAKEUP_GPIO) {
        mask = esp_sleep_get_gpio_wakeup_status();
      }
    #endif
    #if SOC_PM_SUPPORT_EXT1_WAKEUP
      if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        mask = esp_sleep_get_ext1_wakeup_status();
      }
    #endif
    for (uint8_t i = 0; i < wakePinCount; i++) {
      gpio_hold_dis((gpio_num_t)wakePins[i].pin); // Held through the sleep by the IDF (C3) - free it to be read
    }
    /* A timer wake, but a pin that was idle when it went to sleep is active now: the pulse began
     * during the boot, before anything could see it - the wake source is not armed while booting,
     * and the ISR not attached yet. Treat it as a pin wake, except for going back to sleep. Not a
     * pin that was not armed - a bucket resting on the reed would be counted on every wake.
     * Measured on fiot02: the fast path runs \~115ms after the app starts, and a reed is closed
     * for 75-210ms per tip, so most pulses in the boot are still in progress here.
     */
    bool duringBoot = false;
    if (!mask && (cause == ESP_SLEEP_WAKEUP_TIMER) && rtcArmedPins) {
      for (uint8_t i = 0; i < wakePinCount; i++) {
        const WakePin& w = wakePins[i];
        if ((rtcArmedPins >> w.pin) & 1) {
          pinMode(w.pin, (w.level == LOW) ? INPUT_PULLUP : INPUT_PULLDOWN);
          if (digitalRead(w.pin) == w.level) {
            mask |= (1ULL << w.pin);
          }
        }
      }
      if (mask) {
        // Not a filter capacitor still charging through the pull-up (\~4.5ms on fiot02 SENS2)
        delay(SYSTEM_POWER_BOOT_PULSE_SETTLE_MS);
        for (uint8_t i = 0; i < wakePinCount; i++) {
          const WakePin& w = wakePins[i];
          if (((mask >> w.pin) & 1) && (digitalRead(w.pin) != w.level)) {
            mask &= ~(1ULL << w.pin);
          }
        }
      }
      duringBoot = (mask != 0);
    }
    rtcArmedPins = 0;
    #ifdef SYSTEM_POWER_DEBUG
      fastPathCaught = duringBoot ? 2 : mask ? 1 : 0;
    #endif
    if (!mask) {
      return; // The timer - a normal wake
    }
    const bool sleepAgain = wokeByPins(mask);
    if (duringBoot) {
      return; // The timer woke it - the cycle is due anyway
    }
    const long remaining = (long)(rtcWakeDueMs - sleepSafeMillis());
    #ifdef SYSTEM_POWER_DEBUG
      Serial.print(F("Power: pin wake, ")); Serial.print(sleepAgain ? F("back to sleep for ") : F("staying awake, cycle had "));
      Serial.println(remaining);
    #endif
    if (sleepAgain && (remaining >= (long)SYSTEM_POWER_MIN_SLEEP_MS)) {
      pinsPowerDown(SYSTEM_POWER3v3_PIN, SYSTEM_POWER0_PIN); // pre_setup() turned the rail on
      sleep(Power_Deep, (unsigned long)remaining);           // Does not return
    }
    // Else stay awake: a normal boot from here, as if the timer had woken it - a new cycle starts
  #endif
}


// ================== setup =========== called from main.cpp::setup ========
// Board level power - a board with one pin gating its peripherals sets SYSTEM_POWER3v3_PIN (see
// power.h); the LilyGo HiGrow's POWER_CTRL is wired to it there and no longer #ifdef-ed here.

// Check level on the battery if possible, take actions to handle low battery to avoid brown out (see notes at top of file)
/* Re-check the battery once per wake cycle - see the note on checkLevel() in power.h.
 *
 */
void System_Power::periodically() {
  checkLevel();
}

void System_Power::checkLevel() {
  // Note Serial is not enabled at this point
  // No battery measurement possible - a floating pin - reads as NAN, which no comparison below is true for
  if (frugal_iot.battery) {
    const float vv = frugal_iot.battery->readValidateConvert(); // Millivolts
    #ifdef SYSTEM_POWER_DEBUG
      Serial.print(F("Checking power at startup ")); Serial.println(vv);
      if (isnan(vv)) Serial.println(F("Battery: no reading, pin floating - not sleeping on it"));
    #endif
    #ifdef SYSTEM_POWER_PANIC_MV // Not currently using
      if ( (vv > 1.0) && (vv < SYSTEM_POWER_PANIC_MV)) { // If its less than 1 (typically 0) then its a bad reading, ignore it
        // Low enough to risk RTC brownout and not coming back, deep sleep hard, only come back when voltage recovers
        // Not clear what happens if device just sits here at e.g. 3.1V then comes up slowly
        sleep(Power_Panic); // Power Panic is a deep sleep with no timer wakeup.
      } else 
    #endif // SYSTEM_POWER_PANIC_MV
    #ifdef SYSTEM_POWER_LOW_MV
      if ( (vv > SYSTEM_POWER_BAD_READING_MV) && (vv < SYSTEM_POWER_LOW_MV)) {
        Serial.print(vv); Serial.println("mv low voltage going go sleep");
        // options here could be .... send readings, but with long gaps; just deep sleep now for longer time (SYSTEM_POWER_LOW_MS, then check for power back)
        /* NO prepare() here, deliberately - do not "fix" this.
         *
         * checkLevel() exists to get to deep sleep FAST when the battery is low, before the rail
         * collapses far enough that the board browns out and never comes back. An ESP32-C3 in
         * particular will grey out and simply not reboot. maybeSleep() is the orderly path, where
         * there is time to power sensors down and hold pins; this one is the emergency, and
         * anything done on the way is time the battery does not have.
         *
         * The cost is that the pins are released on this path, so an output goes wherever the
         * board's pulls take it - see Actuator::preserveDuringSleep. Holding them would only be a
         * few register writes, but it would also hold a valve OPEN on a flat battery, so it is
         * not obviously the safer choice and has not been done.
         */
        sleep(Power_Deep, SYSTEM_POWER_LOW_MS, false); // Not woken by pins - nothing should spend the battery
      }
    #endif
  }
}

/* Turn on board level power to peripherals - the outermost of the three power levels.
 *
 * Called from System_Frugal::pre_setup() BEFORE checkLevel() reads the battery, because on a board
 * where one pin gates everything that pin may gate the battery divider too, and a reading taken
 * with it off would be a reading of nothing.
 *
 * The buses inside it are brought up in System_Frugal::setup(), and each sensor's own pin by its
 * setup(). See SYSTEM_POWER3v3_PIN in power.h.
 */
void System_Power::pre_setup() {
  #ifdef SYSTEM_RELEASE_PINS // See power.h - pins left driven by e.g. the ROM, that would back-power a rail
    for (const uint8_t pin : {SYSTEM_RELEASE_PINS}) {
      #ifdef ESP32
        pinMode(pin, INPUT_PULLDOWN);
      #else
        pinMode(pin, INPUT); // ESP8266 has no pull-downs, except on GPIO16
      #endif
    }
  #endif
  #ifdef ESP8266 // The timers and the clock across deep sleep - see TIMER_LENGTH above
    if (wokeFromDeepSleep()) {
      struct timeval tv; // The clock, from the time the wake was due
      tv.tv_sec = *wakeDueSecs;
      tv.tv_usec = *wakeDueUsecs;
      settimeofday(&tv, NULL);
    } else { // The RTC words hold whatever they held - zero them, as the loader does RTC_DATA_ATTR on an ESP32
      for (uint8_t i = 0; i < TIMER_LENGTH; i++) {
        timers[i] = 0;
      }
    }
  #endif
  if (pinsPowerUp(SYSTEM_POWER3v3_PIN, SYSTEM_POWER0_PIN)) {
    delay(SYSTEM_POWER_ON_DELAY); // Nothing may be read until this rail is up
  }
  #ifdef ESP32
    // Whatever the mode, since the mode can be changed later. A take and give per loop() pass is
    // all it costs when nothing else ever asks for it.
    if (!loopLock) {
      loopLock = xSemaphoreCreateMutex();
    }
  #endif
}
void System_Power::setup() {
  // Config first: recover() and LightWifi_setup() use mode, and recover() reports wake_ms - which,
  // read after, was the compiled-in value on every wake whatever power/wake had been set to
  readConfigFromFS(); // Reads config (mode, wake, cycle) and passes to our dispatch
  #ifdef SYSTEM_POWER_DEBUG
    Serial.printf("Setup %s: %lu of %lu\n", name.c_str(), wake_ms, cycle_ms);
  #endif
  if (wokeFromDeepSleep()) {
    // Only a deep sleep reboots - recovering from other modes doesn't run setup() at all.
    Serial.println(F("Power: Waking from deep"));
    // For Deep, millis is ~0 - and the sleep lasted exactly the rest of the last cycle, so a new one starts now
    cycleStart = millis(); // not sleepSafeSecs() as by definition dont deep sleep before this

    recover(); 
  } else {
    #ifdef ESP32 // LightWiFi is ESP32 only
      if (mode & DelaySleepBit) { // We'll use conditions to auto enter sleep (doesnt work yet)
        LightWifi_setup();
      }
    #endif
  }
  // esp_log_level_set("*", ESP_LOG_DEBUG); // Optional aggressive debugging! 
}

#ifdef ESP32 // LightWiFi sleep mode specific to ESP32
  // TODO Note this does not work well yet 
  void System_Power::LightWifi_setup() {
    // Note if it you get an error with esp_pm_config_t its most likely because 
    // you are using an obsolete platform: line in your platform.ini defaulting to old version of Arduino core
    esp_pm_config_t pm_config = {
        .max_freq_mhz = 240,
        .min_freq_mhz = 80,
        .light_sleep_enable = true
    };
    esp_pm_configure(&pm_config);   // Automatic light sleep when CPU idle

    // Enable modem sleep (WiFi will automatically enter modem sleep when possible)
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM); // or WIFI_PS_MAX_MODEM for more savings
  }
#endif

/* Every path that sets mode comes through here.
 *
 * ESP32 has every mode. ESP8266 has deep sleep only - Power_Deep and Power_Panic - as the chip
 * has no light sleep worth the name and nothing here pauses its WiFi. Anywhere a mode is not
 * implemented the node runs Power_Loop whatever was asked for, keeping cycle_ms as the period
 * between readings. Forcing it here, rather than letting a sleeping mode run with a sleep() that
 * does nothing, means prepare() and recover() are not power-cycling sensors for no saving.
 */
void System_Power::setMode(System_Power_Type m) {
  if (dormant) { // recover() under the mode that was prepared, before that mode is forgotten
    recover();
    dormant = false;
  }
  #if defined(ESP8266)
    if ((m != Power_Loop) && !(m & DeepSleepBit)) {
      Serial.println(F("Power: only deep sleep is implemented on ESP8266 - using Power_Loop")); // Lost if Serial not yet started
      m = Power_Loop;
    }
  #elif !defined(ESP32)
    if (m != Power_Loop) {
      Serial.println(F("Power: sleep modes are ESP32 and ESP8266 only - using Power_Loop")); // Lost if Serial not yet started
    }
    m = Power_Loop;
  #endif
  mode = m;
}

void System_Power::configure(const System_Power_Type mode_init, const unsigned long cycle_ms_init, const unsigned long wake_ms_init) {
  // Default configuration (from main.cpp) note that this should be superceeded by any settings in SPIFFS. 
  setMode(mode_init);
  cycle_ms = cycle_ms_init;
  wake_ms = wake_ms_init;
  cycleStart = millis(); // not sleepSafeSecs() as by definition dont sleep before this
  /* Serial not enabled yet
  #ifdef SYSTEM_POWER_DEBUG
    Serial.printf("%s: %lu of %lu\n", name.c_str(), wake_ms, cycle_ms); 
  #endif
  */
}

// ================== prepare =========== called from maybeSleep ========= TO-ADD-POWERMODE

// prepare - just before sleeping  (loop->maybeSleep->prepare)
void System_Power::prepare() {
  if (mode) { // Not set here ! 
    #ifdef SYSTEM_POWER_DEBUG
      Serial.println(F("Power Management: preparing"));
    #endif
    /* Power down inside out: each device's own pin, then the buses they sit on, then the whole
     * node's rail. The reverse of recover() below, and the reason the bus pass is separate from
     * the sensor pass at all - see system/interface.h.
     */
    frugal_iot.sensors->prepare();
    /* And tell the actuators, which until now were never in the sleep lifecycle at all - which is
     * why deep sleep releasing their pins had gone unnoticed. See actuator/digital.h.
     */
    frugal_iot.actuators->prepare();
    System_Interface::powerDownAll(); // Every I2C, 1-Wire and RS485 bus - after the devices on them
    pinsPowerDown(SYSTEM_POWER3v3_PIN, SYSTEM_POWER0_PIN); // And the whole-node rail, outside those
    #ifdef ESP32 // ESP8266 does not define UART_NUM_0 may be different way to shut down if relevant
      if (mode & PauseUARTBit) {
        // Need to turn anything off that could keep it awake
        // So far that isn't working - on some boards and modes (sorry, cant remember which at the moment!), some background task I can't find is stopping it sleeping
        uart_driver_delete(UART_NUM_0); // Disable UART0 (Serial)
      }
    #endif
    #ifdef INTENTIONALLY_NOT_CALLED
      if (PauseMQTTBit) { 
        frugal_iot.mqtt->pause(); // New or old session
      }
    #endif
    #ifdef ESP32 // Not built yet to pause WiFi on ESP8266
      if (mode & PauseWiFiBit) { // Note thst currently Power_Deep does not bother to pause wifi
        frugal_iot.wifi->pauseWiFi();  // Disconnect WiFi gracefully - will lose it during sleep anyway
      }
    #endif
  }
  // TODO-23 will loop through sensors and actuators here are some pointers found elsewhere...
  // WIFI 
  // see https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/power_management.html for how to keep WiFi alive during sleep
  // esp_wifi_stop() // https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/sleep_modes.html
  // WiFi.mode(WIFI_MODE_NULL);
  // SPI.end();
}
// ================== sleep =========== called from maybeSleep ========= TO-ADD-POWERMODE

void System_Power::sleep(System_Power_Type forceMode, unsigned long sleep_millisecs, const bool wakePinsOn) {
  // forceMode and sleep_millisecs override default sleep - used for example to deep sleep for an hour when power low
  if (!forceMode) {
    forceMode = mode; 
  }
  if (!sleep_millisecs) { 
    sleep_millisecs = sleep_ms(); 
  };
  if (forceMode) { // != Power_Loop
    #ifdef ESP32
      if (forceMode & LightSleepBit) {
        /* A loop only for wakeOnPin() pins: a pin wake whose modules all want to sleep again goes
         * back to sleep for the rest of the time, rather than ending the cycle. millis() runs on
         * through a light sleep, so it measures what is left.
         */
        const unsigned long sleepStart = millis();
        unsigned long remaining = sleep_millisecs;
        bool again;
        do {
          again = false;
          if (forceMode & WakeOnTimerBit) {
            #ifdef SYSTEM_POWER_DEBUG
              Serial.print(F("Sleeping for ")); Serial.println(remaining);
            #endif
            // 64 bit: in 32, microseconds overflow for any sleep over ~71 minutes
            esp_sleep_enable_timer_wakeup((uint64_t)remaining * 1000ULL); // Wake on clock
          }
          if (forceMode & WakeOnWiFiBit) { // I don't think this is working yet
            esp_sleep_enable_wifi_wakeup();
          }
          const uint64_t armed = wakePinsOn ? armWakePins(false, SYSTEM_POWER_WAKE_RELEASE_MS) : 0;
          /* The sleep itself. This call went missing in January 2026 (45afe69) - the wakeups were still
           * armed but nothing slept, so Power_Light ran prepare() and recover() back to back.
           * Flush first: the UART stops with the clocks, cutting off whatever is still in its buffer.
           */
          Serial.flush();
          /* Serial on the chip's own USB (USB Serial/JTAG - e.g. C3 Pico), not a USB-UART chip, stops
           * answering the host while asleep and does not recover on its own: the port stays open on
           * the computer but nothing more arrives. So unplug it cleanly first - end() drives D+/D-
           * low, which the host sees as a disconnect - and re-attach after, so the host re-enumerates
           * and a monitor that reconnects (PlatformIO's does by default) picks it up again. The sleep
           * itself is the gap the host needs to notice, and the D+ pull-up is off meanwhile.
           * Note HWCDC::begin() has a re-enumeration of its own commented out, as it hung a terminal.
           */
          #if defined(ANY_DEBUG) && ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
            Serial.end();
          #endif
          // https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/sleep_modes.html#_CPPv421esp_light_sleep_startv
          esp_light_sleep_start();
          #if defined(ANY_DEBUG) && ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
            Serial.begin();
          #endif
          if (armed) {
            disarmWakePins();
            if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) {
              #if SYSTEM_POWER_LIGHT_WAKE_ISR // The ISRs have done the work - see power.h
                again = !wakeRequested;
                wakeRequested = false;
              #else // Ask the modules whose pins are still at their level
                uint64_t active = 0;
                for (uint8_t i = 0; i < wakePinCount; i++) {
                  if (((armed >> wakePins[i].pin) & 1) && (digitalRead(wakePins[i].pin) == wakePins[i].level)) {
                    active |= (1ULL << wakePins[i].pin);
                  }
                }
                again = wokeByPins(active);
              #endif
              const unsigned long slept = millis() - sleepStart;
              if (again && ((slept + SYSTEM_POWER_MIN_SLEEP_MS) <= sleep_millisecs)) {
                remaining = sleep_millisecs - slept;
              } else {
                again = false;
              }
            }
          }
        } while (again);
      }
    #endif
    #ifdef ESP32
      // TODO I don't think this works yet 
      if (forceMode & DelaySleepBit) {
        delay(sleep_millisecs); // Light sleep will be automatic
      }
    #endif
    #ifdef ESP32
      if (forceMode & DeepSleepBit) {
        /* Make the pin holds survive the sleep itself.
         *
         * gpio_hold_en() alone is dropped as the digital domain powers down; this is what carries
         * it through. Chip-wide rather than per-pin, so it belongs here rather than in the
         * actuator - and this is the only place that knows the sleep is really a deep one, since
         * checkLevel() forces one whatever `mode` says.
         *
         * Not on chips where each pin's own hold already lasts through deep sleep (the C6, H2 and
         * later - SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP). The IDF does not declare it there at all.
         */
        #if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
          gpio_deep_sleep_hold_en();
        #endif
        rtcArmedPins = 0;
        if (wakePinsOn && (forceMode & WakeOnTimerBit)) { // Not the Power_Panic sleep
          rtcArmedPins = armWakePins(true, SYSTEM_POWER_WAKE_RELEASE_MS);
          rtcWakeDueMs = sleepSafeMillis() + sleep_millisecs; // So a pin wake can sleep the rest - pinWakeFastPath()
        }
        if (forceMode & WakeOnTimerBit) {
          // millis() and esp_timer_get_time() both reset to 0 after deep sleep - see sleepSafeSecs().
          esp_deep_sleep((uint64_t)sleep_millisecs * 1000ULL); // 64 bit - see the light sleep above
          Serial.println(F("Power Management: failed to go into Deep Sleep - this should not happen!"));
        } else {  // Power_Panic
          // Currently this is just to avoid brownout - deep_sleep with no wakeup and is not used due to worries it will never come back from deep_sleep unless power drops to 0
          esp_deep_sleep_start();
        }
      }
    #endif
    #ifdef ESP8266
      if (forceMode & DeepSleepBit) { // The only sleep an ESP8266 gets - see setMode(), and TIMER_LENGTH above
        uint64_t sleep_us = 0; // ESP.deepSleep(0) is "until RST" - Power_Panic
        if (forceMode & WakeOnTimerBit) {
          sleep_us = (uint64_t)sleep_millisecs * 1000ULL;
          const uint64_t max_us = ESP.deepSleepMax();
          if (sleep_us > max_us) {
            Serial.print(F("Power: ESP8266 cannot sleep ")); Serial.print(sleep_millisecs);
            Serial.print(F("ms - the most is ")); Serial.print((unsigned long)(max_us / 1000ULL)); Serial.println(F("ms"));
            sleep_us = max_us;
            sleep_millisecs = (unsigned long)(max_us / 1000ULL);
          }
          #ifdef SYSTEM_POWER_DEBUG
            Serial.print(F("Deep sleeping for ")); Serial.println(sleep_millisecs);
          #endif
        }
        { // The clock, which RAM will not keep - the time this wake is due. The timers are already in RTC memory
          struct timeval tv;
          gettimeofday(&tv, NULL);
          const uint64_t due_us = ((uint64_t)tv.tv_sec * 1000000ULL + tv.tv_usec) + ((uint64_t)sleep_millisecs * 1000ULL);
          *wakeDueSecs = (uint32_t)(due_us / 1000000ULL);
          *wakeDueUsecs = (uint32_t)(due_us % 1000000ULL);
        }
        Serial.flush(); // The UART stops with the chip, cutting off whatever is still in its buffer
        ESP.deepSleep(sleep_us); // Does not return - the chip restarts when D0 pulses RST
      }
    #endif
  }
}

// ================== recover =========== called from maybeSleep ========= TO-ADD-POWERMODE
// This should undo anything done in prepare - e.g. turning devices back on
// It also has to setup the nextSleepTime - which varies from mode to mode. 

void System_Power::recover() {

  if (mode) {
    if (mode & PauseUARTBit) { // TODO not sure this works yet
      frugal_iot.startSerial(); // Note turned UART off in prepare or sleep
    }
    /* Power up outside in - the mirror of prepare(). The whole-node rail first, because it feeds
     * the buses; then the buses, because they feed the devices; then each device's own pin below.
     * Nothing is talked to until the settle delay at the end.
     */
    pinsPowerUp(SYSTEM_POWER3v3_PIN, SYSTEM_POWER0_PIN);
    System_Interface::powerUpAll();
    #ifdef SYSTEM_POWER_DEBUG
      Serial.print(F("Waking for ")); Serial.println(wake_ms);
      #ifdef ACTUATOR_OLED_WANT // Maybe comment out once working
        frugal_iot.oled->display.setCursor(0,40);
        frugal_iot.oled->display.print("Recovering from Sleep");  
        frugal_iot.oled->display.display();
      #endif
    #endif
    #ifdef ESP32 // The only chip that pauses WiFi - see wifi.h
      // Restore comms: Power_Loop & Power_Modem do not need it; and Power_Deep does it in setup
      bool WiFiOK = true;
      if (mode & PauseWiFiBit) {
        WiFiOK = frugal_iot.wifi->recoverWiFi();
      }
      if (WiFiOK && (mode & PauseMQTTBit)) { // Note MQTT not being explicitly paused. Was `WiFiOK & PauseMQTTBit` - a bool & 2, never true
        frugal_iot.mqtt->recover(); // New or old session
      }
    #endif
    if (mode & DeepSleepBit) { // ESP32 and ESP8266
      // Memory will have been wiped by the sleep, what can we assume?
      // Note if required - can store stuff in RTC memory or on disk, but careful about overusing (writes) flash
      // Note this is called from setup() after deep sleep, which will also call other sensors & actuators to repeat setup()
      // TODO-23 test and add a note here about order - what is this before/after ? 
      #ifdef SYSTEM_POWER_DEBUG
        Serial.println(F("Power Management: recovering from Deep Sleep"));
      #endif
      // TODO-23 be smarter about doneFullAdvertise, for example could have powered up, failed to get comms, then slept. 
      frugal_iot.discovery->doneFullAdvertise = true; // Assume did this before sleep
    }
    // Power up sensors after sleep
    frugal_iot.sensors->recover();
    frugal_iot.actuators->recover(); // Release the pin holds and re-assert - see prepare()
    delay(SYSTEM_POWER_ON_DELAY); // Allow power to sensors and actuators to stabilize
    /* Now the rails are up and settled, begin() any bus that lost power - its pins, its UART, its
     * enumeration of what is on it all went away with it. A no-op on a bus that is not switched,
     * since initialize() is idempotent and only powerDown() clears the flag it tests.
     *
     * After the delay, deliberately: a 1-Wire scan and an RS485 begin() both talk to hardware that
     * has to be awake to answer, which is the same reason Sensor_INA219::powerUp() defers its
     * register writes rather than doing them here.
     */
    System_Interface::initializeAll();
  }
}

// ================== maybeSleep =========== called from main::loop() = doesnt return if deep-sleep ===
/* Returns true when it is time to run periodically() again - NOT an indicator that sleep occurred.
 *
 * Each cycle is awake for wake_ms from cycleStart, then asleep for whatever is left of cycle_ms.
 * Before sleeping every module is asked frugal_iot.okToSleep() - see System_Base::okToSleep(). A
 * refusal is asked again on the next loop(), and the sleep that finally happens is only for the
 * time still remaining, so cycles keep to their schedule. If the cycle ends without any sleep -
 * Power_Loop, or every attempt refused - periodically() still runs on time.
 *
 * With ExternalSleepBit (Power_Lora) there is no sleep() here: prepare() runs and the node goes
 * dormant - sensors off, WiFi paused, CPU running - until the cycle ends, when recover() runs here
 * rather than straight after. Whether the CPU sleeps meanwhile is up to LoRaMesher.
 *
 * Times are compared as millis() - cycleStart, which is safe across the 49 day millis() rollover.
 */
bool System_Power::maybeSleep() {
  bool periodicDue = false;
  const unsigned long elapsed = millis() - cycleStart;
  if (dormant) {
    if (elapsed >= cycle_ms) { // End of the dormant part of a Power_Lora cycle
      recover();
      dormant = false;
      periodicDue = true;
    }
  } else if (elapsed >= cycle_ms) {
    periodicDue = true; // Cycle over without sleeping
  } else if (mode && (elapsed >= wake_ms)) {
    const unsigned long remaining = cycle_ms - elapsed;
    // ExternalSleepBit is not ours to apply - the CPU keeps running - so do not ask about it
    if ((remaining >= SYSTEM_POWER_MIN_SLEEP_MS) && sleepPermitted(remaining, mode & ~ExternalSleepBit)) {
      prepare(); // Get sensors ready, turn off their individual power and/or buses (I2C etc) and/or global peripheral power.
      if (mode & ExternalSleepBit) {
        dormant = true; // recover() when the cycle ends - top of this function
      } else {
        sleep(mode, remaining);
        recover(); // Never gets here in deep sleep - in that case recover is called from setup
        periodicDue = true;
      }
    }
    // else refused, or too short to be worth it - ask again next loop(), the cycle end does not move
  }
  if (periodicDue) {
    cycleStart += cycle_ms; // Anchored to the schedule, not to now - no drift
    /* Resync if that is not now within the cycle: either more than a cycle behind (e.g. a long
     * blocking periodically()), or in the future because a sleep returned early, e.g. on
     * WakeOnWiFiBit.
     */
    const long late = (long)(millis() - cycleStart);
    if ((late < 0) || ((unsigned long)late >= cycle_ms)) {
      cycleStart = millis();
    }
  }
  return periodicDue;
}

/* ================== External sleep ========== LoRaMesher's OnSleep / OnWakeUp ==================
 *
 * LoRaMesher light-sleeps the CPU itself, from its own task, between the slots of its superframe:
 * OnSleep is called once per SLEEP slot, and if allowed it then calls esp_light_sleep_start(),
 * which stops BOTH cores - loop() freezes wherever it is. OnWakeUp follows the first non-SLEEP slot
 * after a run of them, and only if at least one OnSleep in that run allowed it.
 *
 * Two things make that safe:
 *  - okToSleep() below allows it only while dormant (peripherals already off - so no prepare() or
 *    recover() is needed here, which LoRaMesher wants fast) and only if it will wake before the
 *    cycle ends, so the last slot or so of each dormant period is refused and loop() is free to
 *    recover() on time.
 *  - loopLock. loop() holds it for its whole body and lets go only around its delay(10), so an
 *    allowed sleep can never land part way through anything - a sensor read, a bus transaction,
 *    maybeSleep() recovering. The request takes it, waiting up to SYSTEM_POWER_LOCK_WAIT_MS for the
 *    current pass to finish (LoRaMesher's task outranks loopTask, so it gets it as soon as it is
 *    given), and keeps it across the whole run of sleep slots, so loop() waits in lockLoop() until
 *    OnWakeUp or a refusal. A FreeRTOS mutex must be given by the task that took it - which holds,
 *    as LoRaMesher calls both callbacks from its protocol task.
 *
 * Holding the lock also makes it safe for every module's okToSleep() to read its own state from
 * this other task: loop(), the only thing that changes that state, is held off meanwhile.
 */
bool System_Power::externalSleepRequest(const unsigned long ms) {
  bool allow = false;
  #ifdef ESP32
    if (!externalHold && loopLock) { // Already held if an earlier slot in this run was allowed
      externalHold = (xSemaphoreTake(loopLock, pdMS_TO_TICKS(SYSTEM_POWER_LOCK_WAIT_MS)) == pdTRUE);
    }
    if (externalHold) {
      allow = sleepPermitted(ms, ExternalSleepBit | LightSleepBit | WakeOnTimerBit);
      if (allow) {
        /* Armed for every slot: an ISR that fired between slots set its pin back to the edge
         * (pinFired()), which would not wake it. No waiting for a held pin - LoRaMesher wants this
         * fast - so it is left out of this slot. Nothing asks wokeByPin(): the pin is on its LEVEL
         * while armed, so the ISR fires as soon as the CPU is awake, and does the work.
         */
        armWakePins(false, 0);
      } else { // Let loop() go now - OnWakeUp may never come, and if it does externalWake() copes
        externalHold = false;
        xSemaphoreGive(loopLock);
      }
    }
    // else loop() is in a long pass, e.g. periodically() - refuse, the next slot will ask again
  #endif
  return allow;
}
void System_Power::externalWake() {
  #ifdef ESP32
    disarmWakePins();
    if (externalHold) {
      externalHold = false;
      xSemaphoreGive(loopLock);
    }
  #endif
}
void System_Power::lockLoop() {
  #ifdef ESP32
    if (loopLock) {
      xSemaphoreTake(loopLock, portMAX_DELAY);
    }
  #endif
}
void System_Power::unlockLoop() {
  #ifdef ESP32
    if (loopLock) {
      xSemaphoreGive(loopLock);
    }
  #endif
}
/* Power's own say in okToSleep(). ExternalSleepBit in `how` means the request is from an external
 * sleeper - see above. Refused outright unless this is a mode that expects one: on a node in
 * Power_Loop - a gateway, typically - LoRaMesher would otherwise light-sleep the CPU and drop WiFi.
 */
bool System_Power::okToSleep(const unsigned long ms, const uint16_t how) {
  bool ok = true;
  if (how & ExternalSleepBit) {
    ok = (mode & ExternalSleepBit) && dormant
      && (((millis() - cycleStart) + ms + SYSTEM_POWER_EXTERNAL_MARGIN_MS) <= cycle_ms);
  }
  return ok;
}

/* frugal_iot.okToSleep(), plus - with SYSTEM_POWER_DEBUG - saying who refused. Only when that
 * changes: a refusal is asked again every loop() pass, so printing each one would be a line every
 * 10ms for as long as it lasts. Called from loop() and from the external sleeper's task, but never
 * both at once - see "External sleep" above.
 */
bool System_Power::sleepPermitted(const unsigned long ms, const uint16_t how) {
  #ifdef SYSTEM_POWER_DEBUG
    System_Group::refusedBy = nullptr;
  #endif
  const bool ok = frugal_iot.okToSleep(ms, how);
  #ifdef SYSTEM_POWER_DEBUG
    // One per caller - loop() and the external sleeper are usually refused by different modules, and
    // sharing one would print both lines alternately on every request instead of each once
    static const char* lastRefusedBy[2] = {nullptr, nullptr};
    const char*& last = lastRefusedBy[(how & ExternalSleepBit) ? 1 : 0];
    if (System_Group::refusedBy != last) {
      if (System_Group::refusedBy) {
        Serial.print(F("Power: sleep refused by ")); Serial.print(System_Group::refusedBy);
        Serial.println((how & ExternalSleepBit) ? F(" (LoRaMesher request)") : F(""));
      }
      last = System_Group::refusedBy;
    }
  #endif
  return ok;
}

// Make the current cycle already over - see power.h. Unsigned arithmetic, so fine with millis() < cycle_ms.
void System_Power::wakeNow() {
  cycleStart = millis() - cycle_ms;
}

// sleepSafeSecs: esp_timer_get_time() resets to 0 on every deep sleep wake (deep sleep is a
// full chip restart, and the ESP Timer counter lives in the digital domain that loses power).
// gettimeofday() is anchored to the RTC domain instead, which stays powered through deep sleep,
// so it keeps advancing across sleep/wake cycles regardless of wake source or sleep duration.
// On ESP8266 the same clock is carried across the sleep by hand - see TIMER_LENGTH at the top.
uint32_t System_Power::sleepSafeSecs() {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (uint32_t)tv.tv_sec;
}
// sleepSafeMillis: same RTC-backed clock as sleepSafeSecs(), not millis() (which resets to 0
// on deep sleep and is on a different epoch than gettimeofday() anyway).
// Note tv_sec * 1000 does not fit in 32 bits, so this wraps every 49 days just as millis() does -
// compare two readings by subtracting them, never with < or >.
unsigned long System_Power::sleepSafeMillis() {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (unsigned long)tv.tv_sec * 1000UL + (unsigned long)(tv.tv_usec / 1000);
}
