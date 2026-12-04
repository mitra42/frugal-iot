# Battery pin floating - plan

A board with no battery fitted, whose battery pin is left floating, must neither report a battery
reading nor be sent to sleep by one.

## Status

B-0 to B-5 built (2026-12-04). B-0 measured cases a and b; B-5's suite passes on a C3 Pico with
the bridge open; B-1 to B-4 compile for C3 and classic ESP32. O1 decided. Cases c and d are reasoned, not measured.

---

## 1. What happens now

Seen on `dev/lotus/esp32-944104` (OTA key `bmpaht_c3_pico`, a C3 Pico with no battery), readings
of 2026-12-03:

- `Sensor_Battery` uses the board default, pin 3 on a C3 Pico (`battery.h`). Nothing is connected
  to it, so `analogReadMilliVolts` returns whatever charge the ADC's sampling capacitor holds:
  522 to 2490 mV, every 30 s, with no trend. The first reading after each wake is always the lowest
  (522-984).
- `System_Power::checkLevel()` sends the node into deep sleep for `SYSTEM_POWER_LOW_MS` (1 h)
  when a reading is between `SYSTEM_POWER_BAD_READING_MV` (2500) and `SYSTEM_POWER_LOW_MV` (3400).
  It runs in `pre_setup()` and again in `periodically()`.
- So the node stays awake until a reading happens to land in 2500..3400, then sleeps for an hour.
  Its awake spells were 1.5 to 9 minutes; its silences were all 58.5-58.9 minutes from its last
  reading. No reading of 2500 or more was ever published: the one that triggers the sleep is read
  by `checkLevel()`, which sleeps without publishing it.
- Side effects: the dashboard shows a believable-looking battery voltage that is noise; readings
  arrive in bursts with hour-long gaps; while awake the board warms its own AHT20 by about 1 °C.

The only way out today is `SENSOR_BATTERY_NONE` at compile time, which needs a build per board.

### Why not a median, or the spread of a few samples

A median of a floating pin is still a plausible-looking number - it gives the noise the
appearance of a reading. The spread of a quick burst of samples is not reliable either: over a few
milliseconds a floating pin can look steady, because the sampling capacitor holds its charge. The
variation we see is between readings 30 s apart.

---

## 2. The test: a brief pull both ways

*Revised after B-0:* a pull held for 10 ms takes any divider of 50 kΩ or more to the rails, the same
as a floating pin, so the test cannot be how far a pull moves the pin - it has to be **how fast**.

Read the pin straight after turning on the chip's internal pull-down (~45 kΩ), then straight after
the pull-up - microseconds, not milliseconds. A floating pin has only a few pF on it and follows a
pull at once. Anything else holds it:

| Board | Battery fitted | No battery |
|---|---|---|
| **a** C3 Pico, bridge made: 100k + 100k, 100 nF | the 100 nF holds the pin (τ ≈ 2-5 ms): barely moves | the charger holds the terminal at ~4.2 V: same, reads as full. Harmless - too high to sleep on |
| **b** C3 Pico, bridge open | (not possible) | **floating: follows each pull** |
| **c** Fiot02: 1M + 1M, 100 nF | the 100 nF holds it (τ ≈ 4 ms) | lower 1M takes the pin to 0, unless a charger holds it: already ignored as a bad reading |
| **d** e.g. supermini with the recommended pack: 100k + 100k on the pack, no capacitor | the divider holds it; a pull shifts it to ~0.5× / most of the way up, at once - the pull-down reading stays well clear of 0 | **floating: follows each pull** |

Floating = the pull-down reading is below `SENSOR_BATTERY_FLOAT_LOW_MV` **and** the pull-up reading
is above `SENSOR_BATTERY_FLOAT_HIGH_MV`, each read `SENSOR_BATTERY_FLOAT_SETTLE_US` after the pull is
turned on. Both are millivolts **at the pin**, before the divider. The pull-down reading is what
separates **d** with a battery from floating; the pull-up only tells a floating pin from one truly
at 0 V, which matters for what is published, not for sleep.

The ordinary reading is taken first and the test after it, ending on the pull-down: a pull left
behind would bias the next reading (a floating pin keeps it for seconds), and on a board with a
capacitor the ~35 mV an immediate pull moves it is gone in a few ms, long before the next read.

It is cheap enough to run on every read, including the one in `checkLevel()` before `setup()`. It
is not remembered: a battery may be fitted later, and a per-wake answer costs less than handling
that.

Not caught: **a** with no battery reports a full battery. That is a wrong reading, not a wrong
sleep, and left for another time.

---

## 3. Steps

**B-0 Bench check before writing it in.** On a C3 Pico with pin 3 floating, and on a board with a
battery and divider (a C3 Pico with the solder bridge and a cell, and ideally a LilyGo HiGrow,
whose divider is 6.6:1), log for each: a plain reading, the pull-down reading and the pull-up
reading, a few dozen times - `test/bench/battery_float`, a standalone sketch, prints these with
1 ms and 10 ms of settling, the `pinMode` way beside the ESP-IDF way, and a plain read after, with a
min..max summary every 30 rounds. This settles three things the code depends on:

*Run on one C3 Pico (2026-12-04), solder bridge made - divider 100k + 100k, 100 nF across the
lower resistor - on USB power:*

| mV at pin 3 | no battery | battery fitted |
|---|---|---|
| plain | 2111..2113 | 2005..2014 |
| pull-down 1 ms / 10 ms | 1448..1654 / 563..565 | 1356..1359 / 535..542 |
| pull-up 1 ms / 10 ms | 1526..1533 / 2796 | 1502..1510 / 2796 |
| `pinMode` down / up | 587..598 / 2796 | 565..576 / 2796 |
| plain straight after | 2796 | 2796 |

- **With the bridge made, the pin is never floating.** With no battery, the charger holds the
  battery terminal near 4.2 V, so the pin reads ~2.1 V - a believable full battery. The two
  columns differ only by that voltage.
- **So the pull test cannot tell "no battery" here** - both columns go to the rails under the pulls
  (the divider is 50 kΩ, about the same as the pulls, and the ADC tops out at 2796).
- The 100 nF is why the pulls take milliseconds and why a read straight after the test still shows
  the pull-up (τ = 50 kΩ × 100 nF = 5 ms): any test must leave it time to recover.
- Both ways of setting the pulls work - `pinMode` was not undone by the ADC.

`esp32-944104` has its bridge open (case **b** in section 2), on a laptop USB supply - truly floating.

*Case b, C3 Pico with the bridge open, 30 rounds - each pull read at once / after 100 µs / 10 ms:*
plain 18..2461 (the field node's noise, reproduced); pull-down 2..4 / 0..4 / 3..4; pull-up 2815 at
all three; plain straight after 2815. A floating pin reaches the rails before the first read - no
settle time is needed - and keeps the last pull's charge long after (plain is whatever is left of
2815 two seconds later). The ADC's top differs between boards (2796, 2815), so the high threshold
needs margin below it.

*Case a, the bridged C3 Pico with a battery, 30 rounds - at once / 100 µs / 10 ms:* plain
2051..2059; pull-down 2017..2026 / 1886..1888 / 546..554; pull-up 2079..2082 / 2169..2176 / 2796.
Read at once, the 100 nF lets the pin move ~35 mV; by 100 µs it has moved 170 mV, by 10 ms to the rail.

So the pull is read **at once** (`SENSOR_BATTERY_FLOAT_SETTLE_US` 0), and the thresholds are
`SENSOR_BATTERY_FLOAT_LOW_MV` 100 (floating: 0-4; case a: ~2020; case d with a battery, estimated:
~500 or more) and `SENSOR_BATTERY_FLOAT_HIGH_MV` 2500 (floating: the ADC's top, 2796-2815). Case d
is reasoned, not measured: the 45 kΩ pull-down against a 50 kΩ divider holds the pin at about half
its voltage - 0.5-1.0 V for a cell of 2-4.2 V.

1. **Do the pulls survive the ADC?** On arduino-esp32 3.x, attaching a pin to the ADC configures
   the GPIO with both pulls disabled, and `pinMode()` on an attached pin detaches it - so the pulls
   are probably set with ESP-IDF's `gpio_pulldown_en()` / `gpio_pullup_en()` *after* a first read
   has attached the pin, not with `pinMode(INPUT_PULLDOWN)`. Confirm by reading.
2. **The thresholds.** The ADC's top is not 3.3 V - on a C3 at full attenuation it is around
   2.5 V - so `SENSOR_BATTERY_FLOAT_HIGH_MV` comes from what a floating pin actually reads with
   the pull-up, with margin.
3. **A real divider is clear of both.** A high-impedance divider (several hundred kΩ) moves much
   further under a 45 kΩ pull; the readings on the battery boards show how much room there is.

**B-1 `Sensor_Battery::floating()`** (ESP32 only), in `battery.cpp`:
called after the ordinary reading, so the pin is attached to the ADC: pull up, read at once; pull
down, read at once; both pulls off. True if the pull-down reading is below the low threshold and
the pull-up reading above the high one. `SENSOR_BATTERY_FLOAT_LOW_MV`,
`SENSOR_BATTERY_FLOAT_HIGH_MV` and `SENSOR_BATTERY_FLOAT_SETTLE_US` are `#ifndef` defaults in
`battery.h`, from B-0. Any power pins gating the divider (`powerUp()`) are already on by then,
since `readInt()` turns them on.

**B-2 A floating pin reads as NaN.** `Sensor_Battery` overrides `readValidateConvert()`: NaN when
`floating()`, otherwise `Sensor_Voltage`'s reading. That one place covers both users:

- the published reading - `readValidateConvertSet()` publishes NaN as `IO_PAYLOAD_INVALID`, so the
  dashboard shows no reading instead of noise. Once, not every read: `OUTfloat::set` compares with
  `changed()`, which takes NaN as equal to NaN, so it publishes only when the pin starts floating -
  and again after each deep sleep, which is accepted rather than worked around (O1);
- `checkLevel()` - `vv > SYSTEM_POWER_BAD_READING_MV && vv < SYSTEM_POWER_LOW_MV` is false for NaN,
  so it does not sleep. No change to `power.cpp`'s logic; under `SYSTEM_POWER_DEBUG` it prints
  that the pin is floating.

**B-3 ESP8266: no change.** A0 has no internal pulls, so the test cannot be made there. The ESP8266
board with a battery default (D1 mini pro V2) has its divider permanently on A0, so a missing
battery reads near 0 and is already ignored as a bad reading.

**B-4 Comments.** `battery.h`'s note on `SENSOR_BATTERY_NONE` says when it is still wanted (a board
whose battery pin is used for something else); `power.cpp`'s `SYSTEM_POWER_BAD_READING_MV` comment
and the `TODO-194` line in `checkLevel()` say a floating pin is now caught before them.

**B-5 Test suite.** `test/suites/test_battery`, run on a C3 Pico with pin 3 floating: the battery
publishes `IO_PAYLOAD_INVALID`, and `checkLevel()` returns without sleeping. The board-with-battery
case stays a bench check (B-0's log), since the suites run on one board.

---

## 4. Open questions

- **O1** *Decided:* published once, as anything else is - only when it changes. Already what
  `OUTfloat::set` does with NaN; it is published again after a deep sleep, and that is fine.
- **O2** After this, is `SENSOR_BATTERY_NONE` still worth keeping? Yes for a board whose default
  battery pin is wired to something else (the C3 OLED 72x40 case already in `battery.h`) - there
  the pin is not floating, so the test would not catch it.
