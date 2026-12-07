# Moving to Arduino-ESP32 4.0.0 - plan

Status: **plan**, revised 2026-12-05 after review. Runs alongside the networking work (see
[NETWORK_ROUTING_PLAN.md](NETWORK_ROUTING_PLAN.md)) but independent of it: if it works and flash
does not grow too much it merges to `main` on its own.

**Backward compatibility is required.** App developers using Frugal-IoT may not have upgraded, and
are not to be forced to: the library keeps building and working on 3.3.13. 4.0 is an addition, not a
replacement.

**Expect to pause.** Push as far as possible, then park the branch if a dependency is not ready -
OneWireNg (no release that builds on 4.0 yet) or LoRaMesher (RadioLib 8.0.0 broke its API). Ask
Jamie (LoRaMesher) about plans for Arduino 4.0 and RadioLib 8.

## Why now

- Arduino-ESP32 4.0.0 was released 2026-11-19, on **ESP-IDF 6.1.1** (from 5.5 in 3.3.x).
  pioarduino released the matching platform the same day: **`61.04.00`**
  (`https://github.com/pioarduino/platform-espressif32/releases/download/61.04.00/platform-espressif32.zip`).
  We are on `55.03.313` (Arduino 3.3.13, IDF 5.5.6) since commit `d6600bb7`.
- The networking work writes new code against ESP-NOW, the WiFi driver and later BLE. Arduino 4.0
  **rewrote the BLE library** and IDF 6 changed some WiFi and ESP-NOW APIs, so knowing early what
  differs lets that code be written to build on both cores from the start.
- Keeping it on its own branch keeps the two kinds of breakage apart: a failure after the platform
  move is the platform, a failure after the router refactor is the refactor.

## Branch

Its own branch, **`arduino-4`** (created 2026-12-05 off `main` at `d6600bb7`) - not
`network-routing`, because it is meant to merge to `main` by itself. `network-routing` is rebased
onto `main` once it has, and is meant to build on both cores either way.

## What changes in 4.0 that touches this library

From the Arduino 3.x→4.0 and ESP-IDF 5.x→6.0 migration guides, checked against `src/` on
2026-12-04. The library uses **none** of the removed legacy drivers or headers (`driver/adc.h`,
`driver/rmt.h`, `driver/timer.h`, `sntp.h`, `esp_spi_flash.h`, `vTaskDelayUntil`,
`esp_deep_sleep_enable_gpio_wakeup` ...). What it does use:

| Change | Where we meet it | Action |
|---|---|---|
| `ledcWrite()` full scale is now `2^bits`, not `2^bits - 1` (values above are clamped) | `Actuator_Analog::act()` - `raw` tops out at `ACTUATOR_ANALOG_STEPS - 1` | On 4.x scale to `STEPS`, so full scale is 100% duty, not 1023/1024. Guard on `ESP_ARDUINO_VERSION_MAJOR`. `analogWrite()` (ESP8266 path) and `dacWrite()` are unchanged |
| `analogReadMilliVolts()` returns `int32_t`, was `uint32_t` | `sensor/voltage.cpp`, `sensor/battery.cpp` | Already assigned to `int`; check `readInt()`'s type, nothing else expected |
| mbedTLS 4.0, PSA crypto | `frugal.cpp` calls `mbedtls_platform_set_calloc_free()` to put TLS in PSRAM | **Check it still exists** under mbedTLS 4 / TF-PSA-Crypto. If not, find the IDF 6 way (`CONFIG_MBEDTLS_*_MEM_ALLOC`) or drop the hook on 4.x |
| mbedTLS error codes may differ | `mqtt.cpp`, `ota.cpp` print `lastError()` to the portal | Cosmetic; check the enrolment failure messages still read sensibly |
| TLS: no finite-field DHE, no non-forward-secret RSA key exchange, no curves < 250 bits | Enrolment (`mqtt.cpp`) and OTA (`ota.cpp`) over HTTPS | Our server's TLS config must offer ECDHE. **Test enrolment and OTA against the real server** |
| `HTTPClient::begin("https://...")` with no CA now fails instead of not verifying | `mqtt.cpp`, `ota.cpp`, `control/httppost.cpp` | Not affected: all three pass their own `WiFiClientSecure` with `setCACert()` or `setInsecure()`. `mdns.cpp` is plain HTTP |
| Newlib replaced by **PicolibC** (compat mode on by default) | any `printf("%f")` | Grep for float formats in `Serial.printf`/`snprintf`; `String(float)` uses Arduino's own `dtostrf` |
| GCC 15, new warnings | everything | Clean the library's own; note third-party ones |
| `esp_sleep_get_wakeup_cause()` deprecated | not used in `src/` (grep 2026-12-04) | - |
| BLE library rewritten (`BLE` object, lambdas, `BTAddress`) | not used yet | The BLE phase writes against 4.0 only |

## Third-party libraries

| Library | Risk | Check |
|---|---|---|
| **OneWireNg** (`pstolarz`) | ~~0.14.1 does not build on 4.0~~ - **0.14.2 builds on 4.0** (checked 2026-12-07, see "Found so far") | `library.json` (`^0.14.2`) and `library.properties` (`>=0.14.2`) already ask for it. No longer a merge blocker |
| **AsyncTCP / ESPAsyncWebServer** (`ESP32Async`) | Captive portal, mDNS. AsyncTCP 3.6.0/3.6.1 (Nov 2026) refactored, and 3.6.0 boot-looped | Build and run the portal; take 3.6.1 or later |
| **LoRaMesher** (upstream, or `mitra42` fork) | Its `extra_script.py` crashed on espressif32 8.0.0; it sits on **RadioLib, which released 8.0.0 with breaking API changes** (2026-11-07). Upstream main (`5bc0741`) pins RadioLib `^7.1.2`, so 8.0.0 is not pulled in, and builds on 4.0 for a Heltec V3 (2026-12-07) | Still build `ttgo`, `t3s3`; watch for LoRaMesher moving to RadioLib 8 |
| Adafruit SSD1306 / SSD1327 / GFX / BusIO | Low | Build the OLED boards |
| MQTT (256dpi), ModbusMaster, hd44780, TinyGPSPlus, Button2, HX711, DHTNEW, BH1750 | Low - plain Arduino APIs | Build `examples/all` |

## Found so far

2026-12-07, from the network-routing branch rather than `arduino-4`: a scratchpad copy of the demo
with `platform_esp32` pointed at `61.04.00` (Arduino 4.0.0), building against the `network-routing`
working tree. Nothing else in the plan has been done.

| Env | Result |
|---|---|
| `c3_pico_espnow` (C3, ESP-NOW, no LoRa) | Builds, no warnings from the library. 76.1% of `min_spiffs` by PlatformIO's line (which reads low on RISC-V), `firmware.bin` 1,508,320 bytes |
| `heltec_gateway_espnow` (S3, LoRa + ESP-NOW) | Builds, no warnings at all. 49.0% of `default_8MB` |

- OneWireNg 0.14.2 was installed and compiled; LoRaMesher came in at `5bc0741` with RadioLib 7.x.
- Not yet compared with the same envs on `55.03.313`, so nothing yet on flash growth (step 6).
- Not run on hardware.

## Steps

1. **Branch** `arduino-4` off `main`.
2. **Scratch build first.** An ini edit wipes every build dir (all envs share `project.checksum`), so
   the first round is in an rsync'd copy of the demo in the scratchpad, pointing `platform_esp32` at
   `61.04.00`, to find out how much breaks before touching the real tree.
3. **Boards exist.** Check every board id we use is in `61.04.00`'s `boards/`: `lolin_c3_mini`,
   `lolin_s2_mini`, `nodemcu-32s`, `ttgo-lora32-v21`, the T3-S3, `heltec_wifi_lora_32_V3` and the
   project's own `heltec_wifi_lora_32_V4` json, `nologo_esp32c3_super_mini` (missing from
   espressif32 8.0.0, so check), `esp32-c3-devkitm-1`, `xiao_esp32c3`, and fiot02's.
4. **Build matrix**, in this order, fixing as we go:
   - `test/` envs: `c3_pico`, `supermini`, `s2_mini`, `nodemcu-32s` (`pio test --without-uploading --without-testing`)
   - `examples/all` - the widest compile coverage
   - the LoRa examples: `loramesher` on `ttgo`, `t3s3`, `heltec`
   - every other example's envs (ESP8266 envs are unaffected - different platform - but build them
     to be sure nothing shared broke)
5. **Code changes** from the table above, each guarded so that **3.3.x still builds**: Library
   Manager users will not all move at once, and `frugal_iot_doctor.py` checks the core version.
   `#if ESP_ARDUINO_VERSION_MAJOR >= 4`.
6. **Flash.** `firmware.bin` for each env, before and after, measured the way
   `FLASH_SIZE_RESULTS.md` does (not PlatformIO's `Flash:` line, which reads ~64 KB low on RISC-V).
   Expect two pulls in opposite directions: PicolibC is smaller (Espressif quote ~20% on a small C3
   app), PSA mbedTLS bigger (+28-41 KB on their HTTP examples - we do HTTPS for enrolment and OTA).
   Results go into `FLASH_SIZE_RESULTS.md`.
7. **Run on hardware.** Needs a board plugged in - ask Mitra at that point.
   - `pio test -e c3_pico` (both suites)
   - WiFi join, MQTT, **enrolment over HTTPS**, **OTA over HTTPS**
   - captive portal: page, live values, WiFi switching, `/status`
   - deep sleep with a held digital output (`gpio_hold_en`, `gpio_deep_sleep_hold_en`), light sleep
   - `Power_Lora` on a LoRa board, gateway and node
   - battery ADC, `Actuator_Analog` on PWM at 0 V and full scale, OLED, a 1-Wire probe, a Modbus probe
8. **Arduino IDE: not yet.** The IDE (and arduino-cli, which shares its installed cores) stays on
   3.3.x, so nothing breaks there. Only once PlatformIO works on 4.0 is the IDE tried on it, and
   then by asking first. Meanwhile `arduino_compile.bash` on 3.3.x confirms the IDE build still
   works with the changes. Update `frugal_iot_doctor.py`'s core check when the IDE side is done.
9. **Pin** `61.04.00` in the demo, `test/`, and every example's `platformio.ini` (`platform_esp32`),
   keeping the 3.3.13 line commented as the way back, as is done now for 8.0.0. Do not regenerate
   `platform.h`.
10. **Docs**: CLAUDE.md (the core version, PicolibC, the `ledcWrite` change), the wiki page on
   installing, and README notes for Arduino IDE users on which core to pick.

## Done when

- Every ESP32 env in the demo, `test/` and the examples builds on `61.04.00`, and still builds on
  `55.03.313`.
- The hardware list in step 7 passes.
- Flash growth is acceptable (Mitra's call). Suggested line: no env over 90% of its partition, and
  `ttgo`/`t3s3` (the tightest, at ~83-85%) no more than 2-3 points up.
- OneWireNg has a release that builds on 4.0, or there is a decision on how to ship without one.

## If it stalls

Park the branch with a note of where it got to and what it waits for, and stay on 3.3.13 on `main`.
Phase 0 does not need 4.0. Later phases are written to build on both cores, so a stall here delays
nothing - it only means the new link code is tested on 3.3.13 first.
