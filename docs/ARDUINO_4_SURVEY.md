# Arduino-ESP32 4.0.0 survey - results

2026-12-05. Branch `arduino-4` (b5eec87d), exported to a scratch copy; nothing applied to the real
checkout. Platforms: pioarduino `55.03.313` (Arduino 3.3.13, IDF 5.5.6) vs `61.04.00` (Arduino
4.0.0, IDF 6.1.1). 4.0 builds ran in an isolated `PLATFORMIO_CORE_DIR` in the scratchpad.

## Headline

- **Everything builds on 4.0 with no library changes needed to compile**: the test suites on all
  four test envs, `examples/all` on three chips, `loramesher` on three LoRa boards, and one ESP32 env
  of every other example (22 more). No warnings from library code under GCC 15.
- **One behavioural fix** is needed (`Actuator_Analog` full scale), in `arduino4.patch`, guarded so
  3.3.13 is unchanged. Verified: the macro is `(1 << 10)` on 4.0 and `((1 << 10) - 1)` on 3.3.13.
- **Flash grows ~3-6%** (+50 to +81 KB). Tightest env: `ttgo` at 86.5% of `min_spiffs`.
- **Both dependency blockers in the plan have cleared** - see "Blockers".
- **One repo change** outside `src/`: `test/` needs an empty `src/` directory (see below).

## Corrections to ARDUINO_4_PLAN.md

- **No PicolibC.** The Arduino 4.0 prebuilt libs are built with `CONFIG_LIBC_NEWLIB=y` (checked
  `sdkconfig` for esp32, esp32c3, esp32s3). So float `printf` is unchanged, and there is no PicolibC
  flash saving either - the plan's "two pulls in opposite directions" is really one pull, upwards.
- **OneWireNg is not a blocker**: 0.14.2 released 2026-12-04 with "ESP-IDF 6 support"; issue #84
  closed. It is what PlatformIO installed, and it builds.
- **RadioLib 8 is not a blocker**: LoRaMesher 1.0.0 pins `RadioLib ^7.1.2`, so it gets 7.8.1 and
  RadioLib 8.0.0 cannot reach it. Only matters if LoRaMesher moves to 8.
- **mbedTLS PSRAM hook**: `mbedtls_platform_set_calloc_free()` still exists in mbedTLS 4
  (TF-PSA-Crypto `platform.h`, under `MBEDTLS_PLATFORM_MEMORY`, which IDF 6.1.1 defines) - it
  compiles and links. Whether TLS really allocates from PSRAM under PSA crypto needs hardware.

## Build matrix

`pass` = builds; sizes are `firmware.bin`. "3.3.13+patch" is the patched library on the old core.

| Project | Env | 3.3.13 (pristine) | 4.0 | 3.3.13 + patch |
|---|---|---|---|---|
| test | c3_pico | pass | pass * | pass |
| test | supermini | pass | pass | - |
| test | s2_mini | pass | pass | - |
| test | nodemcu-32s | pass | pass | - |
| all | c3_pico | pass | pass | pass |
| all | s2_mini | pass | pass | pass |
| all | nodemcu-32s | pass | pass | pass |
| all | d1_mini (ESP8266) | - | n/a | pass ** |
| loramesher | ttgo-lora32-v21 | pass *** | pass | pass |
| loramesher | lilygo_t3_s3_sx127x | pass *** | pass | pass |
| loramesher | heltec_wifi_lora_32_V3 | pass | pass | pass |
| agri | c3_pico_2 | - | pass | pass |
| particulates | xiao_esp32c3-sds011 | - | pass | pass |
| bh1750, blinken, bme680, bmpaht, datalogger, ensaht, gsheets, lcd_ht, ms5803, power, rain, remotedisplay, sht, soil, ultrasonic | c3_pico | - | pass | - |
| commonroom, loadcell | s2_mini | - | pass | - |
| gps | heltec_wifi_lora_32_V4 | - | pass | - |
| lilygohigrow | lilygohigrow | - | pass | - |
| sonoff | r4 | - | pass | - |

\* First attempt failed: pioarduino 61.04.00's component manager writes `idf_component.yml` into the
project's `src_dir`, and `test/` has no `src/` - `FileNotFoundError`. An empty `test/src/` fixes
it; the file is not left behind afterwards, and no example folder got one (they use `src_dir = .`).
**Repo change needed: `test/src/.gitkeep`** (harmless on 3.3.13 - built with it).

\** The scratch copy points examples at the library with `symlink://../..` plus hand-listed
`ESP32Async/ESPAsyncWebServer` and `AsyncTCP`; ESP8266 needs `ESPAsyncTCP` instead, so d1_mini
needed its own `lib_deps` in the scratch copy only. Not an issue with the real examples, which take
the registry library.

\*** First attempt failed with `Adafruit_I2CDevice.h: No such file or directory` - `Adafruit BusIO`
is commented out in `lib_deps_lora_oled`. Uncommented in the scratch copy. Probably only bites with
a `symlink://` library (with the registry `Frugal-IoT@^2.0.20` something else may pull it in), but
worth checking: 20 example inis carry that commented line.

Warnings on 4.0: only RadioLib's own `#warning` about USB CDC debug output (T3-S3, Heltec V4).

## Flash

| Example | Env | Partition | 3.3.13 | % | 4.0 | % | Growth |
|---|---|---|---|---|---|---|---|
| all | c3_pico | min_spiffs | 1,519,424 | 77.3% | 1,583,568 | 80.5% | +64,144 (+4.2%) |
| all | s2_mini | min_spiffs | 1,373,568 | 69.9% | 1,454,176 | 74.0% | +80,608 (+5.9%) |
| all | nodemcu-32s | min_spiffs | 1,415,184 | 72.0% | 1,467,024 | 74.6% | +51,840 (+3.7%) |
| loramesher | ttgo-lora32-v21 | min_spiffs | 1,650,496 | 83.9% | 1,700,640 | 86.5% | +50,144 (+3.0%) |
| loramesher | lilygo_t3_s3_sx127x | min_spiffs | 1,590,848 | 80.9% | 1,669,888 | 84.9% | +79,040 (+5.0%) |
| loramesher | heltec_wifi_lora_32_V3 | default_8MB | 1,594,160 | 47.7% | 1,674,304 | 50.1% | +80,144 (+5.0%) |
| agri | c3_pico_2 | min_spiffs | 1,449,264 | 73.7% | 1,510,496 | 76.8% | +61,232 (+4.2%) |
| particulates | xiao_esp32c3-sds011 | min_spiffs | 1,419,200 | 72.2% | 1,483,008 | 75.4% | +63,808 (+4.5%) |
| test (test_battery) | c3_pico | min_spiffs | 1,417,491 † | | 1,476,971 † | | +59,480 (+4.2%) |

min_spiffs app = 1,966,080; default_8MB app = 3,342,336. † esptool "Total image size", not
`firmware.bin`. Patched 3.3.13 sizes are identical to pristine (the patch changes a constant).

Against the plan's suggested line (no env over 90%; `ttgo`/`t3s3` no more than 2-3 points up):
nothing is over 90%, but `ttgo` is up 2.6 points and `t3s3` **4.0 points**. Likely cause is the PSA
mbedTLS (Espressif quote +28-41 KB on their HTTP examples), not yet attributed - a section-by-section
comparison as in `FLASH_SIZE_RESULTS.md` would say.

## Blockers by dependency

| Dependency | Status |
|---|---|
| OneWireNg | **Cleared** - 0.14.2 (2026-12-04) builds. `library.json`/`library.properties` should require `>= 0.14.2` so Library Manager users on 4.0 do not get 0.14.1 |
| LoRaMesher / RadioLib | **Not blocking** - LoRaMesher 1.0.0 builds on 4.0 with RadioLib 7.8.1. Jamie's plans matter only for a future move to RadioLib 8 |
| AsyncTCP / ESPAsyncWebServer | Built: AsyncTCP 3.6.1, ESPAsyncWebServer 3.12.1. Runtime unproven (3.6.0 boot-looped; 3.6.1 is the fix) |
| Adafruit SSD1306/GFX/BusIO, hd44780, ModbusMaster, MQTT, TinyGPSPlus, Button2, HX711, DHTNEW, BH1750 | Build clean |
| Platform | All ESP32 board ids used exist in 61.04.00 (incl. `nologo_esp32c3_super_mini`); `heltec_wifi_lora_32_V4` is the project's own json and built |

No blocker to building. What remains is runtime.

## Needs hardware

In order of risk:

1. **Enrolment and OTA over HTTPS** against the real server - mbedTLS 4 drops non-forward-secret RSA
   and finite-field DHE; the server must offer ECDHE. Also check the enrolment failure text in the
   portal (`lastError()` codes may differ).
2. **Captive portal** - AsyncTCP 3.6.x was a large refactor: page, live values, WiFi switch, `/status`.
3. **PSRAM TLS hook** on a PSRAM board (T3-S3?): "TLS allocating from PSRAM" line, and free internal
   heap during a TLS connection.
4. **Sleep**: deep sleep with a held digital output (`gpio_hold_en`, `gpio_deep_sleep_hold_en`),
   light sleep, `Power_Lora` gateway and node.
5. **`Actuator_Analog`** on PWM (C3): 0 V and full scale at the filter output, on both cores.
6. Battery ADC, OLED, a 1-Wire probe (OneWireNg 0.14.2 is new), a Modbus probe, LoRaMesher join.
7. `pio test -e c3_pico` (both suites) on 4.0.

## Scratch-only changes (not in the patch)

- every `platformio.ini`: `platform_esp32` URL 55.03.313 → 61.04.00 (the real change, step 9)
- examples: `Frugal-IoT@^2.0.20` → `symlink://../..` + `ESP32Async/ESPAsyncWebServer` + `ESP32Async/AsyncTCP`
  (to build the scratch library); `Adafruit BusIO` uncommented; d1_mini given its own `lib_deps`
- `test/src/.gitkeep` - **this one belongs in the repo**

## Incident

The first 4.0 build ran with the shared `~/.platformio`, and installing 61.04.00 replaced
`framework-arduinoespressif32-libs` (5.5.0 → 6.1.1) and `toolchain-riscv32-esp` (14.4 → 15.2) there,
leaving 3.3.13 projects with a mixed install for ~15 minutes (about 11:43 onwards on 2026-12-05)
until a 55.03.313 build reinstalled them. Restored and checked; all later 4.0 builds used an isolated
`PLATFORMIO_CORE_DIR`. **When `arduino-4` is built for real, the same thing will happen to anything
else sharing `~/.platformio`** - pioarduino keeps one copy of each package, not one per platform -
so switching the demo between the two cores reinstalls packages each time.
