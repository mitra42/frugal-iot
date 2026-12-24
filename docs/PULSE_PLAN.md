# Pulse sensors and wake-on-pin - plan

## Status

**First version written, compiles, not yet run on hardware** (2026-12-14). Compiles for fiot02,
fiot03, s2_mini (frugal-iot-weather) and nodemcu-32s, d1_mini (examples/sht). Issue: https://github.com/mitra42/frugal-iot-weather/issues/1.
Branch `1-rain-tipping` here and in `frugal-iot-weather`.

## Goal

- `Sensor_Rain_Tipping` - tipping-bucket rain gauge: accumulated mm, and rate in mm/h.
- `Sensor_Anemometer` - cup anemometer: wind speed. Built at the same time, to keep `Sensor_Pulse` generic.
- `Sensor_Pulse` - their common base class.
- Wake-on-pin in `System_Power` - generic, not rain-specific.
- Must work in Power_Loop, Power_Light, Power_Deep and Power_Lora, whether the node is awake or asleep when the pulse comes.

## Background

- fiot02 (ESP32-C3) runs Power_Deep: RAM lost, no interrupts while asleep. C3 has no PCNT and no ULP.
- C3: any GPIO interrupts while awake, and can wake from light sleep. Only GPIO0-5 wake from deep sleep.
  On fiot02 that is GPIO0, 1 (J2 SENS1, SENS2), 2 (strapping), 4 (J13); 3 is battery, 5 is the rail.
- S3 / S2: deep-sleep wake on RTC GPIO 0-21 via ext1.
- fiot03 runs Power_Lora: LoRaMesher calls `esp_light_sleep_start()` itself.
- Light and deep sleep GPIO wake are level-triggered, not edge.
- Sample code in issue comment 1: OK as a sketch; missing `IRAM_ATTR`; no rate; debounce should be a
  minimum gap between pulses, not just contact bounce.

## 1. System_Power: wake-on-pin

API (names to be confirmed):

- `powercontroller->wakeOnPin(pin, level, module)` - called from a module's `setup()`.
- `virtual bool System_Base::wokeByPin(uint8_t pin)` - module does its work; returns
  - `true` - go back to sleep for the rest of the cycle (rain tip),
  - `false` - stay awake, start a normal cycle (e.g. a button).
- Awake: the module's own ISR handles pulses. `wokeByPin()` is only for wakes from sleep.

Per mode:

- **Power_Loop** - never sleeps; the ISR only.
- **Power_Light** - in `sleep()`, `gpio_wakeup_enable()` + `esp_sleep_enable_gpio_wakeup()` for each pin.
  After `esp_light_sleep_start()` returns, if the cause is GPIO: call `wokeByPin()`, and if every
  caller returned true, sleep again for the rest of the cycle.
  - If the bench test below shows the ISR fires exactly once on a GPIO wake, the module's ISR has
    already counted: skip the wake-cause check for counting, and only ask whether to stay awake.
  - `gpio_wakeup_enable()` sets the pin's interrupt type to the wake LEVEL (from memory of the IDF
    source - the test confirms). So after a wake, `gpio_wakeup_disable()` and put the ISR's edge back,
    or a held switch interrupts continuously.
  - Bench test: `test/bench/light_sleep_isr` - one-off, prints ISR calls at the wake and in the
    100 ms after, short tap and hold, with and without restoring the edge.
- **Power_Lora** - arm the same GPIO wake once in `setup()`; check the cause in `OnWakeUp`.
  Test that LoRaMesher leaves the wake sources alone.
- **Power_Deep** - arm `esp_deep_sleep_enable_gpio_wakeup()` (C3) or `esp_sleep_enable_ext1_wakeup()` (S2/S3).
  - The wake is a restart. Keep the cycle's wake-due time (epoch) in `RTC_DATA_ATTR`.
  - Fast path at the start of `System_Frugal::setup()` - after the sketch has added modules (so they
    have registered), before any module's `setup()`, WiFi or MQTT: if woken by a pin, call
    `wokeByPin()`; if all true, deep sleep until the wake-due time.
  - Optimisation, later: skip the rail power-up and battery check in `pre_setup()` on a pin wake.
- **Level trigger** - before sleeping again, wait for the pin to return to its idle level (with a
  timeout). If it stays active - a bucket resting with the magnet on the reed - do not arm that pin
  for this sleep, or it wakes forever.
- **Pull-ups in sleep** - the internal pull-up has to stay on through deep sleep. Verify on C3
  (`gpio_sleep_set_pull_mode` / hold). External pull-ups on 3V3_SW are off while asleep.
- Double count on a light-sleep wake: settled by the bench test above, not by the gap filter.

## 1b. Sleep-safe storage: RTC words

- A separate array from the timers (which `timers_shift()` changes when the clock steps):
  `rtcWords[SYSTEM_POWER_RTC_WORDS]` (8), `RTC_DATA_ATTR` on ESP32.
- `rtc_next(n)` claims n consecutive words, from a constructor, so the claim is the same on every
  boot; `rtc_word(i)` is the word (volatile - an ISR writes it).
- ESP8266: plain RAM - no GPIO wake there, so nothing to keep across a sleep. RTC user memory if
  ever wanted.
- A pulse counter claims 3: count, time of the last pulse, interval before it. The interval is
  what the rate (b) needs at read time; it replaces "time of the one before", same one word.

## 1c. SYSTEM_POWER_LIGHT_WAKE_ISR

- What a light-sleep GPIO wake does to the ISR, which may differ by chip - set per board once
  `test/bench/light_sleep_isr` has been run:
  - 0 (default) - after a GPIO wake, modules whose pin is at its level are asked `wokeByPin()`.
    Safe whatever the chip does: a second count from the ISR is inside the minimum gap.
  - 1 - the ISR does the work; modules are not asked. A module can still keep the node awake with
    `requestWake()` from its ISR.
- Either way the ISR calls `System_Power::pinFired()` first, which puts the interrupt back to the
  edge (inline `gpio_ll`, safe in IRAM), so a held switch cannot interrupt continuously.

## 2. Sensor_Pulse (base class)

- Pin, idle level, internal pull-up; `IRAM_ATTR` ISR on the active edge.
- Minimum gap between counted pulses - per subclass (rain \~250 ms, anemometer \~5 ms).
- State in 3 RTC words claimed with `rtc_next(3)` (see 1b).
- `scale` - units per pulse; calibrated, persisted with `readConfigFromFS()` as other sensors.
- Three outputs, each switchable by the subclass:
  - **a. total** - running total `count * scale`, never resets. Power loss: later.
  - **b. interval** - rate from time between the last two pulses: `scale * 3600 / secs`.
    Decays: once time since the last pulse exceeds the last interval, use that instead; 0 after a
    timeout.
  - **c. window** - pulses in a configurable window, as a rate. Tumbling (published as each window
    ends), restarted after every sleep - not yet a true rolling window.
- Wake behaviour by subclass:
  - **event** (rain) - registers wake-on-pin; `wokeByPin()` counts and returns true.
  - **frequency** (anemometer) - too fast to wake per pulse; counts only while awake, so in a
    sleeping mode only during the wake window.
- Calibration in the captive portal: scale direct; or Tare (marks the count, persisted) then
  Calibrate with the measured amount (scale = measured / pulses since the tare).

## 3. Sensor_Rain_Tipping

- Sensor_Pulse, event wake, outputs a (mm) and b (mm/h).
- Default `SENSOR_RAIN_TIPPING_MM` 0.2 (many cheap gauges are 0.2794 mm, 0.011 in).
- Calibrate: measured mm, or ml poured / funnel area cm2 * 10.
- Existing `Sensor_Rain` (droplet board) stays as is.

## 4. Sensor_Anemometer

- Sensor_Pulse, frequency, output c (m/s); maybe b for gusts.
- Default scale: cheap reed anemometers 2.4 km/h per Hz = 0.667 m/s per Hz - check the one we buy.
- Wind vane is analog, needs another ADC pin - not in this issue.

## 5. frugal-iot-weather

- Pins in `platformio.ini` per env, then `scripts/generate_platform_h.bash`:

| env | `SENSOR_RAIN_TIPPING_PIN` | `SENSOR_ANEMOMETER_PIN` |
|---|---|---|
| fiot02 (C3) | 1 (SENS2, 100 nF debounce) | 0 (SENS1, 4.7k pull-up) |
| fiot03 (S3) | 5 (SENS2) | 4 (SENS1) |
| s2_mini | 5 (proposed) | 7 (proposed) |

- Add both sensors to `frugal-iot-weather.ino`.
- Build against the local library: `lib_deps =` in `platformio-local.ini`.

## 6. Testing

- Bench: switch to GND, pulse generator for the anemometer.
- Each of Loop / Light / Deep on fiot02, Lora on fiot03: pulses while awake and while asleep,
  counts match, no double counts, switch left closed does not wake-loop.
- Arduino IDE compile: `scripts/arduino_compile.bash`.

## Not done yet

- "Scale" label in the language tables.
- Fast path optimisation: skip the rail and battery check in `pre_setup()` on a pin wake.
- Wind vane (analog).
- Total across power loss.

## To test on hardware

- `test/bench/light_sleep_isr` done on fiot02 (C3) too, 2026-12-14: as the S3 - 12 tips, 12 GPIO
  wakes, ISR twice per wake (with the edge put back), 12 counted. `SYSTEM_POWER_LIGHT_WAKE_ISR` 1 for C3.
  Done on fiot03 (S3, 2026-12-14), with a tipping bucket on SENS2 - see "Bench results" below.
- C3 deep sleep: the IDF sets the wake pin's pull-up and holds it - from memory, verify the pin
  does not float (SENS1's 4.7k is on 3V3_SW, off in sleep).
- S3 ext1: RTC pull-up with RTC_PERIPH kept on - check the sleep current.
- Power_Lora: LoRaMesher keeps our GPIO wake sources, and its own DIO1 wake still works.
- Pin held closed (bucket resting on the magnet): no wake loop, no interrupt storm.

## Bench results: light_sleep_isr on fiot03 (ESP32-S3), 2026-12-14

- Run 1, ISR only counts (no pinFired()):
  - Every tip in light sleep woke it (cause GPIO), and the ISR ran 54k-255k times before
    `esp_light_sleep_start()` returned: `gpio_wakeup_enable()` leaves the pin on a LOW-level interrupt.
  - Not restoring the edge after the wake: the next awake tip gave ~95k ISR calls. Restoring it: 17-40
    (reed bounce).
- Run 2, ISR calls the equivalent of `pinFired()` and counts with a 250 ms gap: 12 tips, 12 GPIO
  wakes, ISR 2 calls per wake (+1 on release, bounce), gap count exactly 1 each - 12 counted.
- Run 3, jumper held ~3 s: once while asleep - woke, 2+27 calls, counted 1, nothing more while held;
  once while awake - 488 raw (jumper scraping), counted 1.
- So on S3: the wake reaches the ISR, `pinFired()` stops the storm, the gap filter does the rest.
  `SYSTEM_POWER_LIGHT_WAKE_ISR` is 1 for `CONFIG_IDF_TARGET_ESP32S3`, and Power_Lora (which relies
  on the ISR) counts tips while asleep.
- Not covered: the pin still held when the next sleep starts (armWakePins() skips it - untested).

## Bench results: edge_trace on fiot03, 2026-12-14

- SENS2 = GPIO5: C12 100 nF fitted, R17 not, so internal pull-up (\~45k): tau \~4.5 ms. Same on fiot02 SENS2.
- 7 tips, awake, every edge timestamped:
  - Close: always exactly one falling edge - the capacitor holds the pin low through the contact bounce.
  - Release, 75-210 ms later: a cluster of 4-16 edges within 12-65 us - the slow ramp crossing the
    threshold of an input without hysteresis, chattering on noise. Falling edges among them.
- The 250 ms gap rejects that cluster only because the reed was closed for less than 250 ms. A
  slower tip would count the release as a second pulse.
- Fixed: the ISR is on CHANGE and counts an edge only if the pin was idle before it and there had
  been no edge for `SENSOR_PULSE_QUIET_US` (1 ms) - see pulse.h. `wakeOnPin()`/`pinFired()` take the
  attach mode, so CHANGE is what is put back after a wake.
- Checked with the weather firmware on fiot03 (awake, captive period), `SENSOR_PULSE_DEBUG`:
  3 normal tips - 3 counted; 3 slow tips held midway \~1 s - 3 counted.
  A hand-held jumper to GND counts several per hold, 250 ms - 3 s apart: it makes and breaks
  contact, real closures by any rule. Not a stand-in for a reed - test with the gauge.

## Weather firmware on fiot02 (C3, Power_Deep, 15 s cycle / 10 s awake), 2026-12-14

- Run 1, \~16 tips: 14 counted. Tips in deep sleep woke it and were counted by the fast path, which
  slept again. One miss at a timer wake's boot: the ISR was attached in `setup()`, 466 ms after the
  app started (the fast path runs at 115 ms) - plus the bootloader, not measured.
- Fix 1: `System_Power::pinWakeFastPath()` calls the new `System_Base::wakePinSetup()` on each wake
  pin's module, after any count; `Sensor_Pulse` attaches its ISR there. Attached at 116 ms.
  Run 2: 16 tips, 15 counted, no gap in the intervals - the miss at the start or end.
- Fix 2: deep sleep keeps the armed (idle) wake pins in RTC (`rtcArmedPins`). On a timer wake, an
  armed pin active at the fast path - checked again after `SYSTEM_POWER_BOOT_PULSE_SETTLE_MS` -
  began during the boot, and is counted as a pin wake (without going back to sleep). A pin not
  armed - a bucket resting on the reed - is not.
  Run 3: 16 tips, 16 counted, 4 of them waking it from deep sleep; no false count on idle wakes.
  The boot check itself was not seen to fire - tipping exactly during a boot is hard to arrange.
- Left: a pulse that starts and ends inside the bootloader + \~115 ms.

## Weather firmware on fiot03 (S3, Power_Lora, a node below gateway A), 2026-12-14

- With the 15 s test cycle it barely slept: LoRaMesher asks for 6-16 s at a time and okToSleep()
  refuses a sleep that would run past the cycle - 2 sleeps of 1.9 s in 2.5 min. A Power_Lora node
  needs a cycle well over LoRaMesher's requests (the field's 5 min is fine). The weather .ino now
  takes `SYSTEM_POWER_CYCLE_MS` / `SYSTEM_POWER_WAKE_MS` from build flags for a test.
- 60 s cycle: 15 tips, all counted, 6 of them while light-sleeping (counted by the ISR as it woke).
  One extra count 405 ms after a tip, awake: the bucket bouncing back when tipped by finger. Kept
  `SENSOR_RAIN_TIPPING_GAP_MS` at 250 - rain tips the bucket gently (Mitra).

## Anemometer on fiot03 SENS1 (GPIO4, 4.7k R16 on 3V3_SW, no capacitor), 2026-12-14

- WH2081-type cups. The reed is closed most of the turn and opens as the magnet passes - idle LOW,
  the reverse of the usual. edge_trace (env fiot03_sens1, which turns 3V3_SW on): the opening is one
  clean edge, the closing 5-8 edges within \~40 us. The quiet rule counts the closing edge once,
  whatever the polarity.
- 10 slow turns: 20 counted - 2 pulses per turn. Spun by hand: windows of 19-33 pulses per 3 s,
  falling smoothly as it slowed.
- Scale: published WH2081 figures differ (2.4 km/h per Hz, or 1.2 km/h per Hz in a later revision,
  confirmed by one user driving with it). With 2 per turn, 0.333 m/s per Hz - set in
  frugal-iot-weather's platformio.ini (`SENSOR_ANEMOMETER_SCALE`); the library default stays 0.667.
- A normally-closed switch draws current through its pull-ups whenever it rests closed: \~0.7 mA
  through R16 while 3V3_SW is on, and the internal pull-up (\~70 uA) while asleep.

## Done since the first version

- Server: `raintipping` (mm, rate) and `anemometer` (speed) in frugal-iot-server's `modules.yaml`,
  branch `1-rain-tipping` there and in frugal-iot-logger (example copies); `defaults.h` regenerated
  (only those 9 macros added). The headers' own `DEFAULT_...` stay as `#ifndef` fallbacks.

## Open

- s2_mini pins (5, 7 used for now).
