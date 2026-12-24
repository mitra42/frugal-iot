# Frugal-IoT Library

A platform for affordable, easily built sensor networks running on ESP32/ESP8266 microcontrollers.
Library version: 2.0.0. MIT licence. Author: Mitra Ardron.

Wiki: https://github.com/mitra42/frugal-iot/wiki
Repo: https://github.com/mitra42/frugal-iot

## Compatibility

Every example `.ino` file must work in **both**:
- **Arduino IDE** — open the `.ino` directly; dependencies installed via Library Manager
- **PlatformIO** — referenced via `lib_deps = Frugal-IoT@^2.0.0` in `platformio.ini`

And on **both ESP32 cores**:
- **Arduino-ESP32 3.3.13** (pioarduino `55.03.313`, ESP-IDF 5.5) is the default. It is the
  `platform_esp32` line that is on in every `platformio.ini`.
- **4.0.0** (pioarduino `61.04.00`, ESP-IDF 6.1) is the commented-out line beside it. It builds
  everywhere, but has not yet been run on hardware - issue #238.
- Code that differs between the two is guarded with `#if ESP_ARDUINO_VERSION_MAJOR >= 4`, so 3.3.13
  is unchanged (`actuator/analog.h`).
- pioarduino keeps one copy of each package in `~/.platformio`. A 4.0 build replaces the framework
  libs and toolchain that 3.3.13 projects use, and switching back reinstalls them, so give 4.0
  experiments their own `PLATFORMIO_CORE_DIR`.

Each example directory contains a `platform.h` file alongside the `.ino`. This file is
**auto-generated** from the example's `platformio.ini` by running `scripts/prerelease.bash`
(which calls `scripts/generate_platform_h.py`). It holds **only what PlatformIO would pass as
`-D`**: each `[env:]`'s `build_flags` with every `${common.x}` reference followed and `extends =`
honoured, as `#define` lines - a commented-out `;-D` as `// #define`, so a user can switch it on -
inside an `#if` on that board's `ARDUINO_*` macro. Flags every env shares are written once at the
top. A `-D` in the env's `build_unflags` is left out, matched as PlatformIO does (`-D X` drops X
whatever its value, `-D X=1` only that), which is how an example turns a flag on for every board
but a few: `SYSTEM_ESPNOW_WANT` is in `build_flags_library` and `build_unflags_esp8266` takes it
off the ESP8266 envs, as `system/espnow.h` `#error`s there. A commented-out `;-D` that an unflag
matches is left out as well, so `;-D SYSTEM_WIFI_LR_WANT` is not offered on ESP8266. Nothing else from the `.ini` (`lib_deps`, `platform`, `board`, the prose) is copied in: the
first version echoed the whole file as comments, which made a 400-line `platform.h` nobody could
follow and leaked `build_flags_loramesher` onto every board.

- **PlatformIO** reads flags directly from `platformio.ini`; `platform.h` is not used.
- **Arduino IDE** picks `platform.h` up because `_settings.h` includes it when `PLATFORMIO` is
  undefined — the `.ino` does not need to (and on ESP8266 could not; see below).

Do not hand-edit `platform.h` or `X_<sketch>.ino.globals.h`. **Do not regenerate them
during development either** — don't run `scripts/prerelease.bash` or `generate_platform_h.py` after
changing `platformio.ini`. They are rebuilt at release time; regenerating them in between only
clutters the repo with diffs. Leave them stale.

`arduino_compile.bash` (below) regenerates `platform.h` as a side effect. If you use it, restore the
generated files afterwards (`git checkout -- 'examples/*/platform.h' 'examples/*/X_*.ino.globals.h'`) so
they don't end up in a commit.

### Diagnosing someone else's setup: `scripts/frugal_iot_doctor.py`

A single standard-library Python file (3.6+) meant to be **sent to a user** and run in their
project or sketch folder; it only reads, and prints OK/INFO/WARN/FAIL lines with a fix under each.
It runs the PlatformIO checks when there is a `platformio.ini`, the Arduino IDE checks when there is
a `.ino` or neither, and **both** in an example folder, which has both. Each check is a failure seen
in beta testing - `src_dir = .` with a clone in `lib/` (every symbol defined twice), a `lib_deps`
spec that lib/'s copy does not satisfy, a dependency that failed to install once and is never
retried, two copies of the library in the sketchbook, `#define` in `build_opt.h`. It also checks
the uncommitted settings files - `platformio-secrets-local.ini`, `platformio-local.ini`,
`platform-secrets-local.h` - for being missing, misnamed (`.ini.txt`), still holding the template's
placeholder, or setting one key in both `*-local.ini` files. It reports whether the enrolment
secret is set and **never prints it**, since the output is pasted into chats; keep it that way.

The templates for those files are in `templates/`, named `*.template` so that neither
`extra_configs = *-local.ini` nor `.gitignore`'s `*-local.ini`/`*-local.h` matches them - a template
named like the real file would be loaded as config, and be invisible to git. When a new one
turns up, add a check there rather than diagnosing it over chat again. It reads the LoRa board list
from `_settings.h` the same way `generate_platform_h.py` does; `OLDEST_SUPPORTED` wants raising
when a release breaks the examples for older installs.

### Test-compiling an example for Arduino

`scripts/arduino_compile.bash <example> <env>` compiles an example exactly as the Arduino IDE
would, from the command line via `arduino-cli` (same cores, libraries and sketchbook as the IDE —
nothing needs opening). Run it from the `scripts` directory:

```
cd lib/Frugal-IoT/scripts
./arduino_compile.bash commonroom nodemcu_tambak
./arduino_compile.bash sht s2_mini_4x -D SENSOR_SHT_DEBUG   # extra defines, repeatable
./arduino_compile.bash --list          # every example and its environments
./arduino_compile.bash --install-deps  # core + library.properties deps (ESP32 core is >1GB)
```

`-D` goes in through `compiler.{c,cpp,S}.extra_flags`, which is the one slot that is **empty in
both cores** and named in all three compile recipes, so it reaches every translation unit and
displaces nothing. `build.extra_flags` is the trap: it looks like the obvious place and on ESP32
already carries `-DESP32`, `-DCORE_DEBUG_LEVEL` and the per-MCU USB defines, which overriding
would silently remove. The IDE's own equivalents, for a user without this script, are a
`build_opt.h` beside the `.ino` (ESP32 - `platform.txt`'s prebuild hook copies it into the build
and every recipe passes it as `@build_opt.h`) and a `/*@create-file:build.opt@ ... */` block in
`<sketch>.ino.globals.h` (ESP8266 - `mkbuildoptglobals.py` lifts it out into
`{build.path}/core/build.opt`). Both hold **flags, not C** - see the table under "Several envs on
one board".

It passes `--library ..` so the **working tree** is compiled, not whatever stale copy sits in
`~/Documents/Arduino/libraries`. It regenerates `platform.h` first, and checks two things a bare
"exit 0" would hide:

- **Extra `.cpp` in the sketch folder that also defines `setup()`.** Arduino compiles *every*
  source file in a sketch directory, so that is a duplicate-symbol link error.
- **That the `ARDUINO_*` macro `platform.h` guards the env with is the one the core really
  defines.** If not, the whole `#ifdef` block is skipped, none of the env's flags reach the build,
  and the sketch compiles with library defaults — green, but meaningless. The expected macro is
  obtained by importing `generate_platform_h.py`, so the two cannot drift apart.

`generate_platform_h.py`'s guards must therefore be the **Arduino** macro, not the one PlatformIO
passes as `-D`. Find it with:

```
arduino-cli board details -b <fqbn> --show-properties | grep '^build.board='   # guard is ARDUINO_<that>
```

Its `env_defines` (checked before `board_defines`) exists for envs whose Arduino board differs from
their PlatformIO one — `c3_pico` is `board = lolin_c3_mini` in PlatformIO, which has no C3 Pico
definition, but Arduino has a real `esp32:esp32:lolin_c3_pico` defining `ARDUINO_LOLIN_C3_PICO`
natively. Some boards also need a menu option: TTGO LoRa32-OLED picks its variant through
`Revision=TTGO_LoRa32_v21new`, and without it you silently get the V1 default.

### Releasing OTA firmware: `scripts/OTA_RELEASE.md`

How firmware for the keys an organization's nodes run is built and published: `ota_keys.py` and
`ota_upload.py` (in the demo's `scripts/`) and `ota_build.py` (here). It has the runbook and why
builds are staged outside the library tree.

### Tests: `test/`, on a board, through messages

`cd test && pio test -e c3_pico`. Each `test/suites/test_*` folder is one firmware/node built
from the working tree (`symlink://..`), with `Sensor_Fake` for readings. Tests talk to it only
through messages: `inject()` in, `System_Messages::outgoing` out (public for this reason). The
board's LittleFS is **formatted** by every suite. ESP32 envs only. See `test/README.md` for the
helpers and the PlatformIO quirks. When adding a module, add a suite for its message behaviour.

### Partitions: getting min_spiffs in the Arduino IDE

Why this is needed: these boards' default partition scheme (`default.csv`) gives **1,310,720
bytes** of app space, and a full Frugal-IoT build is around 1.36 MB — so it overflows with
*"text section exceeds available space in board"*, which does not obviously point at partitions.
`min_spiffs.csv` gives **1,966,080 bytes** and, importantly, still has both `app0` and `app1`,
so **OTA keeps working**.

The menu is **Tools > Partition Scheme**, and the option, where it exists, is labelled exactly:

> **Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)**

**But most of this project's boards do not offer it.** The core ships `min_spiffs.csv` and 264
board definitions expose it, yet only two of ours do:

| Board (Arduino name) | Used by env | `Minimal SPIFFS` in the menu? |
|---|---|---|
| ESP32C3 Dev Module | `c3_wedoo` | **yes** — just select it |
| LilyGo T3-S3 | `lilygo_t3_s3_*` | **yes** — just select it |
| LOLIN C3 Pico | `c3_pico` | no |
| LOLIN C3 Mini | — | no |
| LOLIN S2 Mini | `s2_mini*` | no |
| NodeMCU-32S | `nodemcu_tambak` | no |
| TTGO LoRa32-OLED | `ttgo-lora32-v21` | no |
| Heltec WiFi LoRa 32(V3) | `heltec_wifi_lora_32_V3*` | no |
| T-Beam | `tbeam*` | no |

#### How this is shipped

Every example directory contains a copy of **`min_spiffs.csv`**, taken from the ESP32 core
(and byte-identical to PlatformIO's copy, so both toolchains use the same table). It is
deliberately named `min_spiffs.csv` and **not** `partitions.csv`, because a file called
`partitions.csv` would override the menu for *every* board — including the 8 MB Heltec boards,
whose `default_8MB.csv` already gives ~3.3 MB and is fine as-is. Left under its own name it is
inert (the IDE does not compile `.csv` files), and the user activates it only if they need it.

Precedence comes from the core's `platform.txt`: *"first and higher priority overwrites it:
build.partitions < variant < source"* — a `partitions.csv` in the sketch directory beats the menu.

#### Text for the user documentation / wiki

> **If compiling gives "text section exceeds available space in board"**
>
> Your board's default flash layout does not leave enough room for this sketch. Two steps:
>
> 1. **Sketch > Show Sketch Folder**, and rename `min_spiffs.csv` to `partitions.csv`.
> 2. **Tools > Partition Scheme >** choose **"No OTA (2MB APP/2MB SPIFFS)"**.
>
> Compile again and it will fit.
>
> Despite that menu option's name, **over-the-air updates still work.** Step 1 is what sets the
> real flash layout, and it keeps both OTA slots. The menu choice only raises the size limit the
> IDE checks your sketch against — every other option on these boards caps it too low to allow a
> sketch this size, even though it fits.
>
> Shortcut: if your board's Partition Scheme menu already lists **"Minimal SPIFFS (1.9MB APP with
> OTA/128KB SPIFFS)"**, just select that and skip step 1 entirely.
>
> If you never see the error, do nothing — boards with more flash (such as the 8 MB Heltec V3)
> have room with their default settings.

One caveat for us rather than the user: with "No OTA (2MB)" selected the IDE's limit
(2,097,152) is slightly above the real `app0` (1,966,080), so a sketch between those two sizes
would pass the check yet not fit. Worth watching the reported percentage.

#### The script does this for you

`arduino_compile.bash` needs neither step and writes nothing into the example directory. It
prefers the menu option when the board has one, and otherwise overrides both properties
directly, reading the app size from the largest `app` partition in the core's own CSV:

```
--build-property build.partitions=min_spiffs --build-property upload.maximum_size=1966080
```

### ESP8266: `X_<sketch>.ino.globals.h`, a shim that ships with an X_

The `platform.h` mechanism relies on a library header (`_settings.h`) being able to
`#include "platform.h"` from the *sketch* directory. That works on ESP32 only because its
`compiler.cpreprocessor.flags` carries `"-I{build.source.path}"`. **ESP8266's does not** — so
there `platform.h` is unreachable from library sources, and in fact from the `.ino` too. The
`#include` is wrapped in `__has_include` for exactly that reason, so it does not break the build;
it just silently contributes nothing.

The one mechanism that does reach library sources on ESP8266 is
**`<sketch>.ino.globals.h`**: the core copies it into the build and `-include`s it into every
translation unit (measured: all 48 library TUs). ESP32 has no equivalent — its `build_opt.h` is a
flat compiler response file and cannot hold `#ifdef` — which is why both files exist.

**All the settings are in `platform.h`, for both chips; the globals file only passes it on.** The
core copies the globals file to `{build}/core/` before force-including it, and arduino-cli has
already copied the sketch folder to `{build}/sketch/`, so the shim is two lines:

```c
#define FRUGAL_IOT_GLOBALS_FOUND // Tells the library this file reached the build
#include "../sketch/platform.h"
```

Tested: settings reach the ESP8266 build, and editing `platform.h` alone triggers a rebuild.
`_settings.h`'s own `__has_include("platform.h")` still finds nothing on ESP8266, which is fine,
as the file has already arrived and its guard would make a second include a no-op. A generated
`platform.h` also includes `platform-secrets-local.h` - a quoted include searches the including
file's directory first, `{build}/sketch/` here - so the enrolment secret works on ESP8266 too, and
it defines `FRUGAL_IOT_SECRETS_CHECKED` so `_settings.h` does not include it a second time on ESP32.
Until 2.0.13 the ESP8266 settings were generated into the globals file itself, separately from
`platform.h`, and the secret had to be pasted into it by hand.

**But that filename hides the example from the Arduino IDE.** arduino-cli — which Arduino IDE 2
embeds — refuses to recognise a folder as a sketch if it contains *any* file named
`<sketch>.ino*` besides the sketch itself, and the example then disappears from **File >
Examples** with no error anywhere. Verified on arduino-cli 1.5.1:

| File alongside `soil.ino` | Listed in `lib examples`? |
|---|---|
| `soil.h`, `soil.cpp`, `globals.h`, `soil.globals.h` | yes |
| `other.ino.globals.h` | yes |
| `soil.ino.globals.h`, `soil.ino.h`, `soil.ino.txt` | **no** |
| `esp8266/soil.ino.globals.h` (subfolder) | yes |
| `X_soil.ino.globals.h` | yes |

The name is not negotiable at either end: the core resolves
`globals.h.source.fqfn={build.source.path}/{build.project_name}.globals.h` and `build.project_name`
includes the `.ino`, so `soil.globals.h` is ignored outright (measured: 0 TUs).

So the shim ships as **`X_<sketch>.ino.globals.h`**, and an ESP8266 IDE user removes the `X_` in
their saved copy (the README's "ESP8266: one extra step"). If they saved it under a new name, the
file takes that name: the core wants `{build.project_name}`. ESP32 and PlatformIO users ignore it.
It replaced an `esp8266/` subfolder holding the full settings, which the user had to move up -
which left two generated files of settings to keep in step, and a folder plus a README to explain.

Left with its `X_`, an ESP8266 IDE build gets none of the example's settings. Usually that is a
compile error in the sketch (`SENSOR_..._PIN was not declared`), which does not say what is wrong;
for a sketch that uses no example-specific macro it would be a green build on the library's
defaults. So the shim carries `#define FRUGAL_IOT_GLOBALS_FOUND`, and **`Frugal-IoT.h` `#error`s
without it** on `ESP8266 && !PLATFORMIO`, saying to remove the `X_`. That marker deliberately
means "the file got here", which is a different failure from "your board is covered" — the latter
is the `FRUGAL_IOT_BOARD_CONFIGURED` catch-all at the end of `platform.h`.

The check is in `Frugal-IoT.h`, which the sketch includes and which is compiled before any library
source; a failure there stops the build, so it prints once, ahead of the confusing errors. It used
to be in `system/frugal.cpp`, and was never reached - the sketch's own errors stopped the build
first (found 2026-11-15). Not `_settings.h`, which would print it once per translation unit.
`SYSTEM_OTA_PREFIX` looks like a tempting thing to test instead, but OTA is optional by design
(`frugal.h` and `ota.cpp` compile it out cleanly when either half is undefined), so requiring it
would break legitimate no-OTA builds.

Someone writing their own ESP8266 sketch copies an example's shim, named for their sketch, and
writes a `platform.h` beside it; happy with the defaults, a one-line `<sketch>.ino.globals.h`
holding just that define satisfies the check.

`arduino_compile.bash` needs no rename: it points the core's own `globals.h.source.fqfn` property at
the `X_` file as it ships, so the file goes through `mkbuildoptglobals.py` and gets the
same copy/`-include`/dependency handling it would have had sitting beside the `.ino`. (It borrows
the empty `compiler.c/cpp.extra_flags` slots too, but for `-D` arguments - see above.)

### Several envs on one board: selector macros

Nothing stops `platformio.ini` having two `[env:]` blocks on one `board =`. PlatformIO picks
between them by name; the Arduino IDE cannot, since it has only Tools > Board. So
`generate_platform_h.py` gives **every env a selector macro** - the env name uppercased, with
anything that is not `[A-Za-z0-9_]` turned into `_`:

```c
// A board with one env - the selector is an alternative to picking the board
// [env:c3_pico] - Tools > Board: LOLIN C3 Pico
#if defined(ARDUINO_LOLIN_C3_PICO) || defined(C3_PICO)

// A board with two - the default stands down when the other is asked for
#if (defined(S2_MINI) + defined(S2_MINI_4X)) > 1
  #error "S2_MINI, S2_MINI_4X are alternative settings for one board - define at most one"
#endif
// [env:s2_mini] - Tools > Board: LOLIN S2 Mini. The default of 2 for this board
#if (defined(ARDUINO_LOLIN_S2_MINI) && !defined(S2_MINI_4X)) || defined(S2_MINI)
...
// [env:s2_mini_4x] - Tools > Board: LOLIN S2 Mini, then -DS2_MINI_4X in a build_opt.h beside the .ino (see README.md)
#if defined(S2_MINI_4X)
```

**A selector that is a board's own name gets `_ENV` added**, so `[env:heltec_wifi_lora_32_V3]`'s is
`HELTEC_WIFI_LORA_32_V3_ENV`. The Heltec boards' `build.defines` end in `-D{build.board}`, so the
bare name is always defined on that board, and asking for the V3.2 env set off the "at most one"
`#error` (found 2026-12-11). `get_env_selector()` checks against the `board_defines` table.

Selecting a non-default env is then **one `#define`**, added at the top of the generated file
above the first `// [env:` block. It replaced a scheme where the non-default env was emitted
inside `#if 0` and choosing it meant editing two `#if` lines.

Four things about the shape that are not obvious:

- **A board with only one env gets a selector too**, even though its board macro alone would do.
  Without it, a name someone had defined would quietly stop working the day a second env for that
  board is added or removed - a change of behaviour rather than a build error. The selector is the
  stable way to name an env, whatever the `.ini` does around it.
- **The default's guard has to stand down for each sibling.** The board macro comes from
  Tools > Board and stays defined whichever env is wanted, so a bare
  `defined(BOARD) || defined(S2_MINI)` would leave *both* blocks firing when `S2_MINI_4X` is
  defined. Where the two envs share a setting that is a macro-redefinition warning; where they do
  not it is silent.
- **Defining two selectors is an `#error`**, for the same reason. `defined(X)` is 1 or 0 in an
  `#if` expression, so the count is just a sum.
- **The define has to reach every translation unit, so it does not go in the sketch.**
  `_settings.h` pulls `platform.h` into *every* translation unit, the library's own `.cpp` files
  included, so a `#define` in the `.ino` reaches only the sketch's - leaving the rest of the
  library built against the default env's settings, which is worse than not trying.

Three ways to do that, and they are not interchangeable:

| | Where | Form | Survives regeneration |
|---|---|---|---|
| ESP32 | `build_opt.h` beside the `.ino` | `-DS2_MINI_4X` | **yes** |
| ESP8266 | `<sketch>.ino.globals.h`, above its `#include` | `#define D1_MINI_4X` | **yes** - the user's renamed copy is not regenerated |
| either | top of the generated header | `#define S2_MINI_4X` | no |

**`build_opt.h` is a gcc response file, not a header.** The `.h` is a lie the ESP32 core tells:
`platform.txt` passes it as `"@{build.opt.path}"`, so it holds compiler flags. A `#define` in it
is parsed as two filenames and the build stops with *no such file or directory* - verified, not
assumed. ESP8266's `/*@create-file:build.opt@ ... */` block is the same kind of thing, and there
`mkbuildoptglobals.py` *skips* lines starting with `#`, so a `#define` in that block is dropped in
silence - so it buys nothing over a plain `#define` above the shim's `#include`, which is what
the shim suggests.

The last row is a local edit to a generated file. `custom_arduino_default = yes`
on an `[env:]` in `platformio.ini` is the durable form: it makes that env the one needing no
define at all, and survives regeneration.

**`[env:x] ; PIO ONLY`** - a comment on the env's header line - marks an env the Arduino IDE cannot
build, typically because it needs `board_build.variants_dir` or a board JSON of its own. The
generator leaves it out of `platform.h` and the README's board table and names it as PlatformIO
only; if every env is marked, `platform.h` is just an `#error` saying so. `arduino_compile.bash`
leaves it out of `--list` and refuses it. Prefer avoiding the need: a board whose variant only
moves a few pins can use the stock variant plus a board macro, as `ARDUINO_SONOFF_BASICR4` does
in `_settings.h` and `actuator/ledbuiltin.h` (and `ARDUINO_FRUGAL_IOT_V02` for its LED).

**`-D ARDUINO_USB_CDC_ON_BOOT=1`** is not copied into `platform.h` as a `#define`: in the Arduino IDE
it is the **Tools > USB CDC On Boot** menu, compiled into the core before `platform.h` is read, so a
`#define` there changes nothing. The generator emits an `#if !ARDUINO_USB_CDC_ON_BOOT` / `#error`
telling the user to set the menu, and a README line saying so; `arduino_compile.bash` selects
`CDCOnBoot=cdc` for such an env. Menu options in an FQBN are comma-separated after the first -
use its `fqbn_add`, not another `:`.

**`arduino_compile.bash` passes the named env's selector automatically**, which is what makes it
able to test a non-default env at all. It takes an example and an env name and maps the env to an
FQBN - and an FQBN cannot tell two envs on one board apart, so before the selectors existed asking
it for `lilygo_t3_s3_sx127x_sht` compiled `lilygo_t3_s3_sx127x`'s settings and then reported
success under the name you typed. It also takes `-D NAME[=VAL]`, repeatable, for anything else you
want in front of the build.

## Directory Structure

```
Frugal-IoT/
├── Frugal-IoT.h           # Main include — include this and nothing else in user code
├── src/
│   ├── _settings.h        # Compile-time defaults and guards
│   ├── defaults.h         # Default values for all settings
│   ├── misc.h/cpp         # Shared helpers (e.g. StringF)
│   ├── system/            # Infrastructure: frugal (System_Frugal), wifi, mqtt, ota, power,
│   │                       #   fs, i2c, onewire, modbus, interface, spi, time, watchdog, base,
│   │                       #   group, io, message, discovery…
│   ├── sensor/            # One file pair per sensor type (sht, dht, soil, battery, bh1750,
│   │                       #   loadcell, ds18b20, ms5803, aht, ens160, bmx280, bme680, button,
│   │                       #   analog, float, uint16, health, gps, ultrasonic, ultrasonicmodbus,
│   │                       #   hcsr04, a01nyub, pm, sds011, hm3301, sensor [base class]…)
│   ├── actuator/          # LED, digital output, OLED, LCD (actuator.h is the base class)
│   └── control/           # Logic blocks (hysteresis, logger, logger_fs, blinken, carousel,
│                           #   oled, oled_ht, oled_network, httppost, gsheets, control.h [base class]…)
├── examples/              # One subdirectory per example application
│   ├── sht/             # Temperature + humidity with optional OLED
│   ├── loadcell/          # HX711 weight scale, with a local menu - buttons, OLED/LCD/portal
│   ├── soil/              # Soil moisture
│   ├── agri/              # Agricultural multi-sensor
│   ├── all/               # All sensors demo
│   ├── blinken/           # LED blink patterns
│   ├── bme680/            # BME680 temperature/humidity/pressure + gas resistance
│   ├── bmpaht/            # BMP280 pressure + AHT20 temperature/humidity
│   ├── datalogger/        # LittleFS data logging
│   ├── ensaht/            # ENS160 air quality + AHT21
│   ├── espnow/            # ESP-NOW relay, and a deep-sleeping node below it with no WiFi
│   ├── network/           # LoRa node/gateway showing its links (Control_Oled_Network), and a range test
│   ├── gps/               # GPS location via NMEA serial module + OLED
│   ├── gsheets/           # Google Sheets integration
│   ├── ultrasonic/        # Ultrasonic distance - any of the three drivers, by build flag
│   ├── particulates/      # Particulate matter (SDS011 or HM3301) + a humidity sensor, on deep sleep
│   ├── lcd_ht/           # HD44780 LCD showing a remote HT (e.g. SHT) node's readings over MQTT
│   ├── lilygohigrow/      # Plant watering (LilyGo HiGrow)
│   ├── ms5803/            # MS5803 pressure sensor
│   ├── power/             # Power mode demonstration
│   ├── remotedisplay/     # OLED showing a remote SHT node's readings over MQTT
│   └── sonoff/            # Sonoff relay module
└── test/
```

Each example directory contains a `.ino` file (the application), a `platform.h` (hardware
pin/address overrides, for every board) and a `README.md`, plus — for examples with ESP8266
environments — `X_<sketch>.ino.globals.h`, a two-line shim that passes `platform.h` on, which an
ESP8266 Arduino IDE user renames. See "ESP8266: `X_<sketch>.ino.globals.h`" above for why.

**The README is generated too**, by the same script, and says which Tools > Board to pick for each
`[env:]`, what to define for a board that has more than one, that `examples/all/platformio.ini`
has `[env:]` sections for boards the example does not list (examples keep only a few), the ESP8266
extra step and what to do when a build overflows the partition. Only the part between

```
<!-- BEGIN generated by scripts/generate_platform_h.py - do not edit inside -->
<!-- END generated -->
```

is rewritten: text above or below it is left alone, which is how `network/README.md` keeps its
hand-written walk instructions and still gets the board table. An example with no README
gets one whose title and description come from `[platformio] name`/`description`, outside the
markers so they stay editable. The board table is built from the same `group_envs()` `platform.h`
is, so it cannot name a different env as the board's default than the header actually configures.

A `README.md` in a sketch folder does **not** hide the example from **File > Examples** — only a
`<sketch>.ino*` file does (see above). Checked with `arduino-cli lib examples` against a throwaway
sketchbook: all 20 still listed.

## Component Architecture

Frugal-IoT uses four component groups managed by `System_Frugal`:

| Group | Class prefix | Purpose |
|-------|-------------|---------|
| `frugal_iot.sensors` | `Sensor_*` | Read hardware, publish values |
| `frugal_iot.actuators` | `Actuator_*` | Drive hardware outputs |
| `frugal_iot.controls` | `Control_*` | Logic: transform/route signals |
| `frugal_iot.system` | `System_*` | Infrastructure (WiFi, MQTT, OTA…) |

All components inherit from `System_Base` — `Sensor` and `Actuator` via the intermediate
`System_SensorActuator`, `Control` directly. `System_Group` is a separate `System_Base` subclass used as a
*container*: `frugal_iot.sensors`, `frugal_iot.actuators`, `frugal_iot.controls` and `frugal_iot.system`
are each a `System_Group` holding a list of components and forwarding `setup()`/`loop()`/`dispatch()`
to each member.

## System_Frugal API

`System_Frugal` is the one global object every application creates:

```cpp
System_Frugal frugal_iot("org", "project", "Name", "Description"); // Name (e.g. "SHT") also becomes the WiFi AP SSID "SHT 12bc34"
```

| Method | Call order | Notes |
|--------|-----------|-------|
| `configure_battery(pin)` | Before `pre_setup()` | Optional; adds battery sensor |
| `configure_power(type, cycle_ms, wake_ms)` | Before `pre_setup()` | Sets sleep strategy |
| `pre_setup()` | After battery/power, before everything else | Starts serial, reads filesystem config |
| `configure_mqtt(host, user, pass)` | After `pre_setup()` | MQTT broker connection |
| `sensors->add(new Sensor_*(…))` | After `pre_setup()` | Register sensors |
| `actuators->add(new Actuator_*(…))` | After `pre_setup()` | Register actuators |
| `controls->add(new Control_*(…))` | After `pre_setup()` | Register controls |
| `setup()` | Last in `setup()` | Initialises all registered components |
| `loop()` | Only call in `loop()` | Drives the whole system |

**`loop()`** does **not** block; return quickly. The watchdog resets if `loop()` stalls.
`-D SYSTEM_FRUGAL_LOOP_DEBUG` prints, every 10 s, the longest pass and the slowest single module
call (`loop: longest pass 8ms of 890 passes, slowest call system/power periodically() 4ms`) - the
first thing to look at when a node answers slowly. It is what found the MQTT stall (see "MQTT, and
the upstream queue" in `docs/MESSAGE_ROUTING.md`); the OTA check (~3.7 s, an HTTPS request) still
blocks it.

### The node's name, its nodeid, and the access point's SSID

The third constructor argument is the node's **name** (`System_Base::name`), not an id - an id is
built from the chip: `nodeid` is `esp32-` or `esp8266-` plus six hex digits of the MAC/chip id.
The name can be changed later from the portal or MQTT (`set/frugal_iot/name`) and is persisted.

The captive portal's AP is named from both (issue #171): `apSSID()` in `system/captive.cpp` takes
the name, keeps only printable ASCII, collapses the gaps that leaves, trims it to fit the 32-byte
SSID limit, and adds a space and the hex part of `nodeid` - so `"Common Ground"` on
`esp32-12bc34` is `Common Ground 12bc34`. A name with nothing left after that (e.g. entirely in
Hindi) falls back to plain `nodeid`.

**Only the SSID changes.** MQTT topics and client id, the mDNS hostname and the DHCP hostname all
stay `nodeid`. Topics have to stay stable across a rename, and mDNS peer discovery reads another
node's mDNS hostname *as* its nodeid (`mdns.cpp`), so changing that would break peering.

**A blank name is ignored** by `System_Base::dispatch()`, the same way `System_Frugal` ignores a
blank `project`. A blank `/frugal_iot.name` on a device's LittleFS - which the portal can write, as
`minlength` does not stop an empty field - used to replace the compiled-in name at every boot, and
the SSID then silently fell back to `nodeid`.

## Power Modes

```cpp
frugal_iot.configure_power(type, cycle_ms, wake_ms);
// Device is awake for wake_ms, then sleeps (cycle_ms - wake_ms) in chosen mode
```

| Type | Notes |
|------|-------|
| `Power_Loop` | Always awake (debugging, relays, frequent readings) |
| `Power_Light` | ESP32 light sleep |
| `Power_Modem` | Modem sleep (minimal saving) |
| `Power_Deep` | Deep sleep — slow to reconnect; use cycle_ms ≥ 60 000 |
| `Power_Lora` | LoRaMesher nodes: sensors and WiFi off between readings, LoRaMesher light-sleeps the CPU between its slots |

ESP32 has every mode. **ESP8266 has `Power_Deep` (and `Power_Panic`) only**; anything else there,
and any mode on another chip, is forced to `Power_Loop` by `System_Power::setMode()`, keeping
`cycle_ms` as the time between readings. See "ESP8266 deep sleep" below for what that chip needs.

### ESP8266 deep sleep

`ESP.deepSleep()`, from `System_Power::sleep()`, and it never returns - the chip restarts when its
RTC timer pulses RST, **so D0 (GPIO16) must be wired to RST** or the node sleeps forever. On the
Wemos D1 Mini that is a solder bridge or a wire; the library cannot tell whether it is there.

Three things the ESP32 gets for free had to be done by hand, all under `TIMER_LENGTH` at the top of
`power.cpp`:

- **The timers live in RTC user memory**, the way `RTC_DATA_ATTR` puts them in RTC memory on an
  ESP32: `timers` is a `volatile uint32_t*` into `RTC_USER_MEM` (the core maps the user area at
  `0x60001200`, word access only - which is what `uint32_t` is) at `SYSTEM_POWER_RTC_OFFSET`, word
  96, leaving 0-95 to a sketch. No copying. What the loader does for `RTC_DATA_ATTR` and nothing
  does here is zero them on a cold boot, so `pre_setup()` clears them on any boot that is not a
  deep-sleep wake. No magic or crc: if the chip says it woke from deep sleep the words are ours.
- **The clock does not survive.** `gettimeofday()` on ESP8266 is `micros64()` plus an offset in
  RAM, so it is back at 1970 on every wake. `sleep()` writes the time the wake is DUE into the two
  words after the timers and `pre_setup()` `settimeofday()`s it back. `sleepSafeSecs()`/
  `sleepSafeMillis()` are therefore `gettimeofday()` on both chips now, so `timer_set_to()`,
  `timers_shift()` and `System_Time::set()` mean the same thing on both.
- **It is in `pre_setup()`, not `setup()`**, because `checkLevel()` runs between the two and can
  `sleep()` again on a low battery.
- **The clock drifts.** The ESP8266's RTC oscillator is not calibrated, so a sleep is a few percent
  long or short and the restored clock inherits that each cycle. The timers are relative, so they
  do not care; a wall-clock timestamp does, until NTP corrects it.

Two limits worth knowing: `ESP.deepSleepMax()` is about three and a half hours, and a longer sleep
is cut to it (with a message) - the node just wakes early and starts a new cycle. And a soft reset
between sleeps (OTA, `system_restart`) is not a deep-sleep wake, so it zeroes the timers and starts
the clock over, as an ESP32 power cycle does.

`Power_Light`, `Power_LightWiFi` and `Power_Modem` are not done for ESP8266 - its light sleep
needs the WiFi forced off and a GPIO to wake it, and `wifi.cpp`'s `pauseWiFi()`/`recoverWiFi()`
are ESP32 only - and `Power_Lora` needs LoRaMesher, which is ESP32 only.

### The cycle, and refusing sleep

Each cycle starts at `cycleStart`, is awake for `wake_ms`, then sleeps for **whatever is left** of
`cycle_ms`. `cycleStart` advances by exactly `cycle_ms`, so a late sleep does not push later
cycles back, and `periodically()` runs every cycle even if sleep never happens. All of it is
`millis() - cycleStart`, which is rollover safe - see `millisReached()` in `misc.h` for the deadline
form, and never write `millis() >= deadline`, which waits 49 days if the deadline was set just
before the wrap.

Before any sleep, `frugal_iot.okToSleep(ms, how)` asks every module. It is an AND that stops at the
first `false`, so an override **must have no side effects**. `how` is the `System_Power_Type`
bits that will actually be applied, so a module objects only to what affects it:

| Module | Refuses when |
|---|---|
| `System_MQTT` | connected, the last publish/subscribe got through, and either messages are still queued or in flight or something arrived in the last `SYSTEM_MQTT_QUIET_MS` (2s) - MQTT has no "end of retained messages" marker, so a quiet period is the test. A connection that cannot deliver does not hold the node awake |
| `System_Captive` | for `SYSTEM_CAPTIVE_STARTUP_MS` (3 min) after a reset - not a deep-sleep wake - so the AP can be found and joined; and while a client is on the AP **and** made a request in the last `SYSTEM_CAPTIVE_ACTIVE_MS` (2 min) |
| `System_LoraMesher` | it is the gateway - found out at runtime, so a gateway built with `Power_Lora` just stays awake; and LoRaMesher's own light sleep until the node has fully joined (not while `JOINING`, when its slot timing is not yet the network's) |
| `System_Power` | a LoRaMesher request (`ExternalSleepBit` in `how`) outside `Power_Lora`'s dormant period, or one that would end within `SYSTEM_POWER_EXTERNAL_MARGIN_MS` of the cycle's end |

A refusal just means "ask again next `loop()`". There is deliberately no cap on how long a module
may refuse - a gateway on external power should never sleep. OTA needs no veto: its update blocks
inside `loop()`, so nothing can sleep during it.

### Power_Lora: two layers

- **Peripherals**: `maybeSleep()` runs `prepare()` when `wake_ms` is up and `recover()` when the
  cycle ends, but does not sleep - the node is `dormant` in between, CPU running, sensors off,
  WiFi in `WIFI_PAUSED` (the WiFi state machine does nothing there, and `connected()` is false).
- **CPU**: LoRaMesher light-sleeps it between its own slots, from its own task, after asking
  `OnSleep` -> `System_Power::externalSleepRequest()`. `OnSleep`/`OnWakeUp` do **not** call
  `prepare()`/`recover()` - the peripherals are already off, and LoRaMesher wants them fast.

The callbacks are registered on every LoRaMesher node, whatever its power mode: outside
`Power_Lora`'s dormant period `externalSleepRequest()` refuses, so a `Power_Loop` node just says no
to every slot. Until 2026-12-13 they were registered only under `SYSTEM_LORAMESHER_SLEEP`, which no
`platformio.ini` had defined since October - so `Power_Lora` nodes went dormant but the CPU never
slept. First seen working on a fiot03 node below gateway A (`sleep rq ... allowed`).

**On a board using native USB for `Serial`** (`ARDUINO_USB_CDC_ON_BOOT` + `ARDUINO_USB_MODE`, e.g.
fiot03, C3 Supermini), light sleep leaves the USB link dead until a reset - the monitor goes silent
for good though the node keeps running. `System_Power::sleep()` has always detached (`Serial.end()`)
before a `Power_Light` sleep and re-attached after; since 2026-12-13 `OnSleep`/`OnWakeUp` do the same
for LoRaMesher's sleeps, in any build with a debug flag (`ANY_DEBUG`). USB stays detached for a whole
run of sleep slots, so only the first `sleep rq ... allowed` of a run is printed, and the monitor
reconnects once per run. Deep sleep needs nothing: its wake is a restart.

`esp_light_sleep_start()` stops both cores, so `System_Frugal::loop()` holds `loopLock` (a FreeRTOS
mutex) for its whole body and lets go only around its `delay(10)` - keep that delay outside the
lock, or every request is refused. A request waits up to `SYSTEM_POWER_LOCK_WAIT_MS` (20 - it
comes out of LoRaMesher's 100ms wake guard) and then holds the lock across the whole run of sleep
slots until `OnWakeUp` or a refusal. Both callbacks run in LoRaMesher's protocol task, which is what
lets that task give back the mutex it took. See "External sleep" in `power.cpp`.

### Switching power to peripherals — three nested levels

Power to anything hanging off the board is switched at three levels, powered up outside in and
down inside out, so that nothing is ever talked to across a rail that is not up and no device is
left driving a bus whose supply has gone:

| Level | Set by | Lives on |
|---|---|---|
| The whole node | `SYSTEM_POWER3v3_PIN` / `SYSTEM_POWER0_PIN` | `System_Power` (`system/power.h`) |
| One shared bus | `SYSTEM_I2C_POWER3v3_PIN`, `SYSTEM_ONEWIRE_POWER3v3_PIN`, `SYSTEM_RS485_POWER3v3_PIN` (and their `_POWER0_PIN` partners), or `powerPins()` on a device that has a bus | `System_Interface` (`system/interface.h`) |
| One device | `powerPins(p3v3, p0v)` on a device with no bus | `System_SensorActuator` (`system/base.h`) |

The pin-level primitives are the free functions `pinsPowerUp()`/`pinsPowerDown()` in `misc.h`, which
all three levels call. They are free functions because the three owners share no base class.

```
pre_setup()        node rail on
frugal.setup()       buses on -> settle -> each module's setup() powers its own pin
...readings...
prepare()              each device's pin off -> buses off -> node rail off
  sleep()
recover()          node rail on -> buses on -> each device's pin on -> settle -> buses re-begun
```

**`powerPins()` on a device with a bus applies to the BUS, not to the device.** The sketch writes
the same line either way — `->powerPins(SENSOR_SHT_POWER3v3_PIN, SENSOR_SHT_POWER0_PIN)` — but
`System_SensorActuator::powerPins()` asks `powerInterface()` first and hands the pins over when
there is one, leaving the object's own `power3v3_`/`power0v_` at `PIN_NONE`.

That is not a tidiness choice. The rail feeding an I2C sensor feeds the bus **pull-ups** as well,
and a 1-Wire probe's 4.7k is the same story, so doing it per device is wrong in both directions:
the first sensor to be powered down kills the bus under the second, and nothing is left that knows
the bus has to be `begin()`-ed again when the power comes back. Hence the separate pass over the
buses in `System_Power::prepare()`/`recover()`, outside the pass over the sensors.

**`initialize()` is called again after a power cycle**, by `System_Interface::initializeAll()`, and
that is why it is separate from `powerUpAll()` — it runs *after* `SYSTEM_POWER_ON_DELAY`, because a
1-Wire scan and an RS485 `begin()` both talk to hardware that has to be awake to answer. Only a bus
that actually lost power is re-initialized: `System_Interface::powerDown()` does nothing at all
when the bus has no power pins, so the `initialized` flag it clears stays set and `initialize()`
stays a no-op. `System_OneWire` also drops its device count and `converted` flag, since the
scratchpads and the enumeration went with the power.

**Adding a bus class** means deriving from `System_Interface`, calling `powerPins(<its> _POWER3v3_PIN,
<its> _POWER0_PIN)` in the constructor, and making `initialize()` an idempotent `if (!initialized)`
that calls `powerUp()` first. Registration into the all-buses list is the base constructor's job.
**Adding a sensor on an existing bus** means one line: `System_Interface* powerInterface() override
{ return interface.bus(); }` (or `return bus;` / `return modbus.bus();`).

**One pair of pins per bus.** Two devices on one bus asking for different pins is a wiring or
configuration mistake — the second wins and the first's pin is left an unpowered OUTPUT — so
`System_Interface::powerPins()` prints a warning when the pins change under it. A board that
genuinely has two buses on two different rails names the exception directly:
`System_I2C_Bus::forWire(&Wire1)->powerPins(pin, PIN_NONE)`.

**`LILYGOHIGROW`'s `POWER_CTRL` is the whole-node level**, and is now wired to it — `power.h`
defines `SYSTEM_POWER3v3_PIN` as `POWER_CTRL` on that board. It used to be three hard-coded
`#ifdef LILYGOHIGROW` blocks in `power.cpp` carrying a TODO-115 asking for exactly this.
`System_Power::pre_setup()` also moved ahead of `checkLevel()` in `System_Frugal::pre_setup()`,
because on a board where one pin gates everything it may gate the battery divider too, and the
battery reading was being taken with it off.

**Only `System_SensorActuator` has power pins**, and `Sensor` and `Actuator` are what extend it.
`System_Base` carries nothing but the `powerPins()` chaining stub, so that the call can be written
straight onto a `System_Group::add()` (which returns `System_Base*`) — a `Control` or a
`System_MQTT` is not hardware and has no rail to switch.

`Actuator` only joined `System_SensorActuator` on 2026-09-23. The power pins were added for sensors
and the actuator half, which the class name had promised all along, was never finished: `Actuator`
extended `System_Base` directly, so `powerPins()` on an actuator reached the do-nothing stub and
**silently did nothing**, and `Actuator_LCD::powerInterface()` was never consulted even though its
I2C bus may well be switched. Moving it down also let `powerUp()`, `powerDown()` and
`powerInterface()` move out of `System_Base` — the fix made that class smaller, not larger.

Two hardware classes are still outside it and so still cannot take power pins: **`Actuator_OLED`
and `Sensor_Button` both extend `System_Base` directly**, and `Actuator_OLED` is not an `Actuator`
at all. Blanking a display is exactly what a battery node wants, so the OLED is the one worth
fixing — but it is a larger change than moving a base class.

**`Actuator::prepare()`/`recover()` deliberately do NOT power-cycle**, unlike `Sensor`'s. Cutting an
actuator's supply for the sleep contradicts `preserveDuringSleep`, which defaults to true and is the
whole reason `Actuator_Digital` holds its pin — the hold would freeze a GPIO whose load has no power
behind it. Which should win is a decision about the hardware, not about the code: a valve that must
stay open needs its supply, a relay board on a battery node wants it gone. So neither is assumed,
and an actuator that wants the sleep half overrides `prepare()`/`recover()` and calls
`powerDown()`/`powerUp()` itself. `Actuator::setup()` does call `powerUp()`, as `Sensor::setup()`
does — a device with a power pin has to be powered to be set up at all.

**None of it happens under `Power_Loop`**, because `System_Power::prepare()` and `recover()` are
both guarded by `if (mode)` and `Power_Loop` is 0. A looping node powers everything up at boot and
leaves it up, which is what sensors have always done — see the same note under `Sensor_INA219`,
whose triggered mode exists because of it.

### Timing across deep sleep

Deep sleep is a full chip restart — only the RTC domain (RTC_SLOW_MEM/`RTC_DATA_ATTR`, and the RTC
hardware counter) stays powered. Two clocks look similar but behave very differently across it:

- `millis()` / `esp_timer_get_time()` — **reset to 0** on every deep-sleep wake (their counters live
  in the digital domain, which loses power). `esp_timer_get_time()` only stays continuous across
  *light* sleep, not deep sleep — there is no IDF-version exception to this.
- `gettimeofday()` (`sys/time.h`) — anchored to the RTC domain, so it **keeps advancing** across deep
  sleep (and any reset except a full power-on).

`System_Power::sleepSafeSecs()`/`sleepSafeMillis()` (`system/power.h`/`power.cpp`) wrap
`gettimeofday()` for exactly this reason — use them (or `timer_set()`/`timer_expired()`, which are
built on them) for any interval that needs to survive deep sleep, never raw `millis()`. On ESP8266
the same clock is carried across the sleep by hand - see "ESP8266 deep sleep" under Power Modes. This bit a
previous AI session, which wrote `sleepSafeSecs()` around `esp_timer_get_time()` with a comment
claiming it was "already compensated for deep sleep" — it wasn't; fixed 2026-07-20.

### Using a sleep-safe timer in a component

Any `System_Base` subclass (sensor/actuator/control/system) that needs to do something every N
seconds — but only that often, and correctly even across deep sleep — uses the timer slots on
`frugal_iot.powercontroller` (`System_Power`, `system/power.h`). Pattern (see `system/ota.cpp`,
`system/discovery.cpp`, `system/watchdog.cpp`, `system/time.cpp` for real examples):

```cpp
// 1. Acquire — once per component instance, in the constructor init-list. Do not call timer_next()
//    anywhere else - there are only TIMER_LENGTH (8) slots process-wide (system/power.cpp), and
//    each call permanently claims one for the lifetime of the device.
MyThing::MyThing()
: System_Base("mything", "My Thing"),
  timer_index(frugal_iot.powercontroller->timer_next())
{ }

// 2. Test + set — typically in infrequently() (see below for why), not periodically() or loop().
void MyThing::infrequently() {
  if (frugal_iot.powercontroller->timer_expired(timer_index)) {
    // ... do the infrequent work ...
    frugal_iot.powercontroller->timer_set(timer_index, MYTHING_INTERVAL_S); // re-arm N seconds out
  }
}
```

- `timer_next()` returns an index into an `RTC_DATA_ATTR` array, so the armed time survives deep
  sleep. A freshly-acquired timer defaults to 0, i.e. already expired — it fires on the first check
  unless you call `timer_set()` up front to delay that.
- `timer_expired(i)` compares against `sleepSafeSecs()`, so it works correctly regardless of sleep
  mode; `timer_set(i, secs)` arms it for `secs` seconds from now.
- **Where to call it from**: `periodically()` runs once every wake cycle unconditionally; `infrequently()`
  also runs once per cycle, but is where a component checks its own `timer_expired()` to self-throttle
  to a longer interval than the wake cycle itself. Put timer-gated logic in `infrequently()`, not `loop()`
  (`loop()` runs every pass round `System_Frugal::loop()`, i.e. far more often than the sleep/wake cycle).
- **When you do NOT want this**: for short, sub-cycle backoff/retry timing that only needs to matter
  while the device is already awake (e.g. `wifi.cpp`'s connect-retry backoff, `mqtt.cpp`'s reconnect
  loop), just use plain `millis()` directly — that's what those files do, with a comment noting
  `// Not sleepSafeSecs as this is frequent`. Reaching for a sleep-safe timer there would be wrong,
  not just unnecessary — it would also burn one of the 8 scarce timer slots.
- If you need a raw sleep-safe timestamp rather than the pre-built expiry-slot mechanism (e.g. to
  measure an elapsed duration), call `frugal_iot.powercontroller->sleepSafeSecs()` /
  `sleepSafeMillis()` directly instead.

### Setting the clock, and why that moves the timers

A node can be given the time by whoever is looking at its captive portal: `System_Time` renders
the device's current time and a button that POSTs the browser's epoch and UTC offset. The AP is
always up (`System_Captive::setup()` calls `softAP()` unconditionally, not only on WiFi failure),
so this works on a site with no internet and no NTP — which is what makes time-of-day behaviour
usable there at all. It rides the ordinary message bus as `set/time/epoch` and `set/time/offset`,
so the same path works over MQTT, letting a gateway set the clock of a node that has no NTP.

**`System_Time::set()` is the only sanctioned way to step the clock**, because the wall clock and
the sleep-safe timers are the same clock:

```cpp
void timer_set(i, secs) { timers[i] = sleepSafeSecs() + secs; }   // ABSOLUTE
bool timer_expired(i)   { return timers[i] <= sleepSafeSecs(); }
uint32_t sleepSafeSecs() { gettimeofday(&tv, NULL); return tv.tv_sec; }
```

So stepping the clock moves every armed timer relative to "now":

- **Forward** (the usual 1970 → now jump on a cold boot): every armed timer expires at once and
  fires a cycle early. Harmless, and this has always happened on the first NTP sync.
- **Backward** — a phone with a wrong clock, or NTP correcting one — the timers still hold values
  from the old, higher clock and can be unreachable for **months**, silently stopping OTA,
  discovery and the watchdog's periodic work on a device nobody can reach.

Two tools on `System_Power`, used where each is possible:

| | Use when | Used by |
|---|---|---|
| `timers_shift(delta)` | The size of the step is known | `System_Time::set()` |
| `timers_clampFuture(max)` | It is not | the SNTP sync callback |

SNTP steps the clock inside the IDF and its notification callback is handed only the *new* time,
so the delta cannot be recovered there — hence the clamp, which needs no knowledge of the step.
Nothing in the library arms a timer for more than `SYSTEM_OTA_S`, so anything further out than a
day is measuring against a clock that has since moved, and is re-armed to fire now. ESP8266 has
no equivalent callback and keeps the old behaviour.

**Timezone comes from the browser as a plain UTC offset**, which `setTimezoneOffset()` turns into
a POSIX TZ string — noting that POSIX *inverts the sign*, so UTC+7 is `<+07>-7`. No DST rule is
appended and none can be: a browser reports the offset it is using now, not the zone it is in.
That is exactly right year-round where there is no DST (Indonesia and most of Asia) and an hour
out across a transition elsewhere until the button is pressed again. Encoding zones properly
would need an IANA-to-POSIX table, which is real flash on a node.

**What persists.** The offset is written to LittleFS and restored by `setup()`; the epoch
deliberately is **not** — a stored epoch would be replayed at the next boot and would set the
clock to whenever it was last written, which is worse than the RTC value it would overwrite.
`settimeofday()` moves the RTC-backed clock, so a time set once survives deep sleep and every
reset short of a power cycle.

**`System_Time` is opt-in.** `frugal_iot.time` is `nullptr` unless the sketch adds it:

```cpp
frugal_iot.system->add(frugal_iot.time = new System_Time());
```

Adding it to the group is what makes `setup()`, `dispatch()`, `captiveLines()` and
`infrequently()` run, so the button only appears on sketches that do this (`all`, `datalogger`).

## The status page (`/status`)

A plain-text dump of every module's IO, served on the captive portal's AP. Plain text because the
point of it is to be **copied into a message to someone else** — it selects cleanly, pastes
without markup, and renders monospace so the values line up.

```
esp32-a41f3c dev/lotus
SHT Sensor - Temperature and humidity
awake 412s
time 12/09/26 14:07:33 GMT
uplink MQTT frugaliot.naturalinnovation.org cost 1 hops 1

sht/temperature 21.5
sht/temperature/min 0.0 *
sht/humidity 63.2
controlhysteresis/limit 22.0 *
controlhysteresis/limit/wired esp32-a41f3c/sht/temperature
```

`/status?full` gives every parameter with its default in brackets.

**The `*` means the filesystem holds it**, so it survives a restart. That is the one thing on the
page you cannot find out any other way — a value that is only in RAM looks identical to one that
will come back after a reboot, and on a node in a field that difference is most of what you want
to know. It is tested against the file `maybeWriteToFS()` would have written, built the same
way with `configPath()`: `/<module>.<io>.<param>`, or `/<module>.<io>.value` for the IO's own
value. Until 2026-11-18 all three checks built the pre-flat `/<module>/<io>/<param>` path, so
after the flat layout no `*` ever appeared - found by `test/suites/test_hysteresis`.

**What the short form shows:** the value; the wired path when there is one; and min/max/color only
when they **differ from the default** — the same test `discover()` makes. A parameter persisted at
its default value is a no-op, since it changes nothing at setup, so a line saying so is noise.

**System modules report what they hold too.** `System_Base::statusLines` gives every module its
`name` when that has been persisted (i.e. renamed — the compiled-in name is already in the header),
and `System_Base::statusLine(out, leaf, value)` prints a module-level setting that is not an IO,
checked against the `configPath(id, leaf)` file `writeConfigToFS()` uses. The rule is that the short form
carries whatever `dispatch()` handles and keeps in a member:

| Module | Short form | Full form adds |
|---|---|---|
| `mqtt` | `hostname` | `connected`; `inflight` (ESP32: handed to the MQTT task, not yet confirmed) |
| `power` | `wake`, `cycle`, `mode` | |
| `captive` | `language_code` | |
| `wifi` | nothing — credentials live in `/wifi/<ssid>`, not in a member | `ssid`, `bars`, `status` |
| `espnow` | `relay` if set; `below <nodeid> <address>` per live node below | `relaying`, `uplink` (relay, cost, hops, channel), `children`, `lr` (peers sent to at LR, with `SYSTEM_WIFI_LR_WANT`) |
| `loramesher` | `below <nodeid> <address>` per live node below | `gateway` (nodeid, address, cost, hops, LoRa hops to it) |
| `mdns` | `below <nodeid> <address>` per node going up through this one | `peers` (how many), `uplink` (the peer gone up through, cost, hops) |

The header's `uplink` line is `System_Messages::ownUplink()` - the active uplink and what is at its
other end (relay or gateway nodeid, or the broker) - with its cost and hops; the same three go up as
`frugal_iot/uplink`, `frugal_iot/cost` and `frugal_iot/hops` whenever they change, and the portal
shows them under the WiFi and MQTT lines. See rule 39 in `docs/MESSAGE_ROUTING.md`.

`System_MQTT::statusLines` is the shape to copy. The full form is meant to be edited: when a
feature is misbehaving, adding a `statusLine(out, "whatever", ...)` under `if (full)` is a
two-line change that puts the answer on a page reachable from a phone, with no serial cable and no
reflash.

**Two `discover()` bugs were fixed alongside this**, both found by writing the same tests here:

- `INfloat::discover()` and `INuint16::discover()` tested `min != default_max` where they meant
  `max != default_max`, so `max` was sent or withheld on the strength of comparing the wrong
  field. `OUTfloat`/`OUTuint16` had it right.
- `IO::discover()` tested `color != default_color`, comparing the two **pointers**. Both are
  initialised from the same constructor argument, so for almost every IO that was a pointer
  compared with itself — the colour was never sent however far the code had drifted from the
  schema. The exceptions were the sensors calling `setDefaultColor()` (`Sensor_Soil`,
  `Sensor_LoadCell`), where the pointers differ and the colour was sent even when the strings
  matched. `setDefaultColor()` shows the intent: those sensors take a colour from the sketch and
  record the schema's as the default, so the question is "did the sketch override it" — about the
  values, not where they live. Now `strcmp`.

That second fix has a merge-order consequence worth knowing: on `main` six IOs have a code colour
differing from the schema, so this makes them start publishing it. Merge the colours branch first
(which makes code and schema agree) and the fix publishes nothing at all. The end state is the
same either way.

**Traversal, and where to override it.** `System_Base::statusLines(Print*, bool full)` defaults to
printing nothing, because most system components have no IO. Four classes override it to walk
their IOs — `Sensor` (outputs), `Actuator` (inputs), `Control` (both), and `System_Buttons`, which
is a `System_Group` that also owns outputs — and `System_Group` recurses into its members. Those
are the only IO-carrying classes in the library, so that is the complete default; a class wanting
to say something else about itself overrides `statusLines` too.

It takes a `Print*` rather than the web response on purpose, so the same dump can go to `Serial`
when a node will not join WiFi and the portal cannot be reached at all.

**Only on the AP so far.** `System_Captive::addSTARoute()` exists but hardcodes `HTTP_POST`, so
serving this on the station interface needs a one-line GET variant of that helper.

**Cost:** one `LittleFS::exists()` per line, so roughly 60–100 lookups for a page. Fine for
something loaded occasionally; if it ever is not, the fix is to list each module's directory once
and test membership rather than stat each path.

## Live values in the captive portal (`/values/<id>`)

The portal page is built once and then refreshes its values in place (issue #186). Three pieces,
each on `System_Base` with a do-nothing default, so a module opts in:

| Piece | Where | Does |
|---|---|---|
| `captiveRefreshMs()` | the module | How often to refresh, 0 = never. `Sensor` returns `cycle_ms`, as a reading changes at most once a cycle |
| `<div data-m=id data-r=ms>` | `System_Group::captiveLines()` | Wraps a module whose period is not 0. A nested group returns 0, so its members are wrapped one by one |
| `captiveValues(values, moduleId)` | the module | Answers `GET /values/<id>` with `{"topicTwig":"value",...}`. Called on every module, each testing `moduleId == id` - the `dispatch()` shape, with no lookup |

The page script runs one timer per `data-m` block and puts each value into the `[data-t=topicTwig]`
elements inside it. `System_Captive::valueSpan(io)` writes a read-only one, and `addNumber(...,
io)` tags an editable field. The tag is the **IO's** topicTwig, not the field's `name`: a
`Sensor_Float`'s field is named `<id>/output` but its output is `<id>/<id>`, so matching on `name`
would silently update nothing. An element with `data-h` takes HTML. That is how the WiFi and MQTT
status lines refresh: they are the `captive` block, which the page handler wraps itself because
those lines are not in `captiveLines()`. `SYSTEM_CAPTIVE_STATUS_REFRESH_MS` (3000) sets their period.

**A sensor that shows more than its outputs** must add the extra values to `captiveValues()` as well
(see `Sensor_ENS160`, `Sensor_DissolvedOxygen`). Otherwise those values are rendered once and then
never refreshed.

Behaviour worth knowing:

- **Polls do not hold the node awake.** The activity middleware skips `/values`, so a page left
  open on a phone does not stop a battery node sleeping. While it sleeps the fetches fail and the
  block greys out (`.st`), so it shows as stale rather than frozen.
- **The field being edited is never overwritten**, the timer pauses while the tab is hidden, a
  hung fetch is not stacked, and the timers start 300 ms apart so blocks sharing a period do not
  all arrive together.
- **One connection per block per period**, on the AsyncTCP task. Cheap for a handful of modules;
  something to watch on ESP8266 with many.

Actuators and controls do not refresh yet. Giving one live values is an override of the two
methods, plus `data-t` on its field.

## IO Classes (IN / OUT) — how sensors, actuators and controls actually connect

Every value a component reads or writes is a member object, not a plain field — an `IN` (input)
or `OUT` (output), both defined in `system/io.h`. This is the mechanism the rest of this doc calls
"signal wiring": `wireFrom()`/`wireTo()`, MQTT publish, and `dispatch()` are all implemented on `IO`, not
hand-rolled per component.

```
IO (system/io.h)          — sensorId, id, name, topicTwig ("sht/temperature"), color, wiredPath…
├── IN                    — subscribes wiredPath on the message bus when wireFrom() is called
│   ├── INfloat           — value + min/max/width, e.g. a temperature reading or setpoint
│   ├── INbool
│   ├── INuint16
│   ├── INcolor
│   └── INtext
└── OUT                   — publishes to its own topic AND pushes to wiredPath when set()
    ├── OUTfloat
    ├── OUTbool
    ├── OUTuint16
    └── OUTtext
```

Which group a component uses depends on its role:

| Base class | Holds | Example |
|------------|-------|---------|
| `Sensor` (`sensor/sensor.h`) | `std::vector<OUT*> outputs` | `Sensor_SHT` has `OUTfloat* temperature; OUTfloat* humidity;` |
| `Actuator` (`actuator/actuator.h`) | `std::vector<IN*> inputs` | `Actuator_Digital` has `INbool* input` |
| `Control` (`control/control.h`) | both `inputs` and `outputs` | `Control_Hysteresis` — 4 `IN`s (now/greater/limit/hysteresis), 1 `OUTbool` (out) |

A concrete `IN`/`OUT` is constructed with `(sensorId, id, name, ..., color, wireable)` — `id` becomes
the trailing path segment (`topicTwig = "<sensorId>/<id>"`, e.g. `sht/temperature`), and `wireable`
controls whether the UX offers rewiring it at all.

**How wiring and dispatch actually flow:**

1. `wireFrom(path)` on an `IN` calls `frugal_iot.messages->subscribe(path)` — it does **not** talk to
   the other `IO` directly. `OUT::wireTo()` just records `wiredPath`; it does not subscribe (that
   would create a useless loopback since an `OUT` never receives).
2. When an `OUT` changes (e.g. `((OUTfloat*)temperature)->set(21.5)`), `set()` both `send()`s to its
   own topic (`sht/temperature`) and `sendWired()`s directly to `wiredPath` — locally looped back if
   `wiredPath` is on this node, or published remotely via MQTT otherwise.
3. Every incoming `System_Message` is cascaded top-down: `System_Frugal` → the relevant `System_Group`
   (`sensors`/`actuators`/`controls`) → each component's `dispatch()` → each of its `IN`/`OUT`
   objects' `dispatch()`. `Control::dispatch()` (`control/control.cpp`) is the canonical example: it
   runs every `output->dispatch(msg)` (handles `.../wired` topic changes), then every
   `input->dispatch(msg)` (handles `.../wired`, `.../value`, `.../min`, `.../max`, `.../cycle`
   suffixes via the typed subclass's `convertAndSet()`), and if any input actually changed value it
   calls `act()` — the method a `Control` subclass overrides to react (e.g.
   `Control_Hysteresis::act()` reads `inputs[0..3]->floatValue()`/`boolValue()` and calls
   `((OUTbool*)outputs[0])->set(...)`).
4. `id`/`sensorId` matching happens inside `dispatch()` itself (`msg.module() == sensorId`), so it's
   safe to call `dispatch()` on every `IN`/`OUT` for every message — most just no-op. It also has to
   be done that way: a wired `IN` matches on `wiredPath`, a topic of another module or node, so a
   container that tests `msg.module() == id` before calling its inputs never delivers a wired value.
   `Actuator::dispatch()` did exactly that until 2026-12-07 (hardware check 1); `Control` and the
   Sensors with an `IN` dispatch inputs outside the test.

**Wiring one component to another** — either at construction/setup time in code, or later at runtime
via MQTT (`.../wired` topic), or from the captive portal / LittleFS config:

```cpp
// Module to module, through each module's default IO (defaultInput()/defaultOutput() on System_Base):
cc->wireFrom(soil)->wireTo(heater);    // soil's only output -> cc's inputs[0]; cc's outputs[0] -> heater's inputs[0]
cc->wireFrom(sht->temperature);        // a module's default input <- a named output (sht has two, so no default)
cb->wireTo(frugal_iot.led);            // the built-in LED, added automatically; its default input is "on"

// IO to IO, for anything other than the default:
cc->inputs[3]->wireFrom(sht->humidity);       // subscribes to sht->humidity->path()
cc->outputs[1]->wireTo(humidifier->input);    // writes to the IN's setPath()

// By topic path, e.g. to another node or to something with no object in the sketch:
cc->inputs[0]->wireFrom("<topic path>");
cc->outputs[0]->wireTo(frugal_iot.messages->setPath("heating/on"));
```

An `IN` wires **from**, an `OUT` wires **to**. `IN::wireTo(String)` still compiles, with a
deprecation warning, and calls `wireFrom`. The module-level `wireFrom`/`wireTo` return the module
(as `Sensor*`, `Actuator*` or `Control*`), so they chain and can go straight into `add()`:
`frugal_iot.controls->add((new Control_Oled_Single(...))->wireFrom(us));`

Defaults exist only where the choice is obvious. `Sensor`, `Actuator` and `Control` return an
input or output only when they have exactly one - so `sht`, `aht`, `gps`, `Control_Oled_HT` and
`Control_Blinken`'s inputs have none, and you name the IO (`sht->temperature`). Classes whose main
IO is obvious among several override `defaultInput()`/`defaultOutput()`:

| Class | Default |
|---|---|
| `Control_Hysteresis` (and so `Control_Sonoff`) | input `now`, output `out` - the rest are settings |
| `Actuator_Ledbuiltin` (`frugal_iot.led`) | input `on` - colour and brightness are settings |
| `Sensor_ms5803` | output `pressure` - bought as a pressure/depth sensor |
| `Sensor_DissolvedOxygen`, `Sensor_HCSR04` | their one `IN` (a Sensor has no `inputs` vector) |

A module with no default prints an error rather than failing silently.
`Sensor_Button` and `Actuator_OLED` extend `System_Base` directly, so have no defaults.

`frugal_iot.led` is the `Actuator_Ledbuiltin` that `System_Frugal` adds on any board with
`LED_BUILTIN`, typed `Actuator*` because that class compiles to nothing on a board without one -
where `led` is `nullptr`, and wiring to it prints the "no default input" error.

**Wire in the sketch, not with a path in `platformio.ini`.** When a sketch composes two modules
on one node, it wires them with these calls. Wiring in the sketch runs before `frugal_iot.setup()`,
so a path stored on LittleFS or set in the UX still overrides it.

Paths follow the pattern `<device_id>/<leaf>`. `setPath` creates a writable endpoint; `path` creates
a readable one — both just build the topic string, the actual subscribe only happens via `IN::wireFrom()`.

## Invalid readings — how "there is no reading" propagates

A sensor that cannot get a reading publishes `nan` rather than publishing nothing. Before this
existed, a failed read was *silent*: `Sensor_Float::readValidateConvertSet()` dropped the value,
no message went out, and every downstream `IN` kept its last good reading indefinitely. Since
`OUT::set()` is send-on-change, "the sensor is dead" and "the value has not changed" looked
identical on the wire — so a `Control_Hysteresis` driving a valve would hold it open forever on
the last reading before the cable was cut.

**The mechanism, end to end:**

1. `validate()` fails (or the bus read fails, or the device is absent).
2. The sensor calls `setOutputsInvalid()` (`sensor.h`), or `setInvalid()` on one output where
   only some are affected.
3. `OUTfloat::setInvalid()` is `set(NAN)`, and `OUTfloat::StringValue()` serialises NaN as the
   canonical `IO_PAYLOAD_INVALID` — so `nan` goes out on the topic and to `wiredPath`.
4. `INfloat::convertAndSet()` recognises it and stores NaN; `IN::isValid()` returns false.
5. A `Control` can test `allInputsValid()` in `act()` and do something sensible.

**Three things that are easy to get wrong here:**

- **`changed()`, never `!=`.** IEEE says `NaN != NaN`, so a plain `newvalue != value` reports
  "changed" on *every* read while a sensor is invalid — republishing `nan` every cycle and
  re-running every wired control with it. `changed()` (`misc.h`) treats two NaNs as equal, so
  the transition into and out of invalid publishes once. Every `set()` and `convertAndSet()` in
  `io.cpp` uses it, including the types with no NaN, so they all read the same way.
- **Do not build the payload with `String(NAN, width)`.** Arduino's `String(double, dp)` calls
  `dtostrf(v, dp+2, dp, buf)`, which right-justifies to that width — so a width of 2 yields
  `" nan"` with a leading space while a width of 1 yields `"nan"`. The wire form would then vary
  by sensor. `StringValue()` emits `IO_PAYLOAD_INVALID` directly instead.
- **Invalid is not the same as out-of-range.** Invalid means *there is no reading*. A sensor may
  deliberately pass an extreme value outside its declared `min`/`max` straight through, and that
  value is valid — a real 70°C from a probe declared 0..50 is information, not an error. Custom
  `validate()` overrides should keep that distinction; flagging out-of-range is the UX's job
  (`frugal-iot-client` already has an `outOfRange` notion for it).

**Only the float types can express it.** There is no NaN for a `uint16` or a `bool`, and any
sentinel would be indistinguishable from a real reading. `OUT::setInvalid()` is therefore a
deliberate no-op on `OUTuint16`/`OUTbool`/`OUTtext` and `IN::isValid()` returns true for them, so
`setOutputsInvalid()` is safe to call on a sensor with mixed output types — it marks the floats
and leaves the rest. `Sensor_Uint16`, `Sensor_ENS160` and `Sensor_Health` consequently have no
invalid path at all.

**Deep sleep:** nothing here uses `millis()`, a timer slot, or RTC memory. `nan` is an ordinary
retained MQTT value, so a node waking from deep sleep or reconnecting receives the sensor's last
known state along with everything else.

**Known gap:** this detects "the sensor could not read", not "the node went away". A node that
dies while its last reading was valid leaves that value retained, and nothing currently notices.
Catching that needs a time-based staleness check on `IN`, which is a separate piece of work —
relevant once sensors and actuators live on physically separate devices.

**Other repos:** `nan` has to be understood by `frugal-iot-logger` and `frugal-iot-client`, which
each carry their own copy of `valueFromText()` (the comment in both says so). `frugal-iot-server`
needs nothing — `lib/data-loader.js` already filters `isNaN` out of the graph series.

## Available Sensors

| Class | File | Measures |
|-------|------|---------|
| `Sensor_SHT` | sensor/sht | Temperature + humidity (SHT3x/SHT4x). Freestanding, no external library; which family is fitted is detected at runtime |
| `Sensor_DHT` | sensor/dht | Temperature + humidity (DHT11/22) |
| `Sensor_AHT` | sensor/aht | Base class for the AHT20/AHT21 — not instantiated directly |
| `Sensor_AHT20` | sensor/aht | Temperature + humidity (AHT20) |
| `Sensor_AHT21` | sensor/aht | Temperature + humidity (AHT21), as on the ENS160+AHT21 breakout |
| `Sensor_Soil` | sensor/soil | Soil moisture (capacitive) |
| `Sensor_Voltage` | sensor/voltage | Any DC voltage through a resistor divider (mV). Uses the calibrated `analogReadMilliVolts()`, unlike `Sensor_Analog` |
| `Sensor_Battery` | sensor/battery | Battery voltage - `Sensor_Voltage` with this board's pin/divider defaults, and the instance `checkLevel()` consults. On ESP32 a floating pin reads NAN (`floating()`; the measured thresholds are in `battery.h`) |
| `Sensor_BH1750` | sensor/bh1750 | Light (lux) |
| `Sensor_BMx280` | sensor/bmx280 | Base class for the BMP280/BME280 — not instantiated directly |
| `Sensor_BMP280` | sensor/bmx280 | Temperature + pressure (hPa). Freestanding, no external library |
| `Sensor_BME280` | sensor/bmx280 | Temperature + pressure (hPa) + humidity. Freestanding, no external library |
| `Sensor_BME680` | sensor/bme680 | Temperature + humidity + pressure (hPa) + gas resistance (kΩ). Also handles the BME688. Freestanding, no external library |
| `Sensor_LoadCell` | sensor/loadcell | Weight via HX711 |
| `Sensor_DS18B20` | sensor/ds18b20 | 1-Wire temperature. Bound to a probe by ROM id, not bus position - see "1-Wire" below |
| `Sensor_MS5803` | sensor/ms5803 | Pressure + temperature |
| `Sensor_ENS160` | sensor/ens160 | Air quality — AQI, TVOC, eCO2 (+ aqi500 on an ENS161). Takes temperature and humidity as **`IN`s** for its compensation |
| `Sensor_Button` | sensor/button | Button press events |
| `Sensor_Analog` | sensor/analog | Raw ADC. `takeMedian(n)` (chainable, from `Sensor_Sampled`) makes every read the median of n samples |
| `Sensor_Rain` | sensor/rain | Accumulated rain (mm) from an LM393-based analog rain board; linear approximation, tare/calibrate against a manual gauge |
| `Sensor_INA219` | sensor/ina219 | Current/voltage/power monitor — shunt (mV), bus (V), current (mA), power (mW), load (V). Freestanding, no external library |
| `Sensor_DissolvedOxygen` | sensor/dissolvedoxygen | Dissolved oxygen (mg/L) from an analog probe, temperature compensated; extends `Sensor_Analog`. Has an `IN` (as `Sensor_ENS160` does) |
| `Sensor_Float` | sensor/float | Arbitrary float value |
| `Sensor_Sampled` | sensor/sampled | Base class of `Sensor_Analog` and `Sensor_Ultrasonic` — the median of several raw int readings, each sanity-checked. Not instantiated directly |
| `Sensor_UInt16` | sensor/uint16 | Arbitrary uint16 value |
| `Sensor_Health` | sensor/health | Device health metrics |
| `Sensor_GPS` | sensor/gps | GPS location (lat/lon/altitude/speed/course/hdop/satellites/UTC time) via NMEA serial module |
| `Sensor_Ultrasonic` | sensor/ultrasonic | Base class for the three below — distance (mm) with persisted offset/scale. Not instantiated directly |
| `Sensor_UltrasonicModbus` | sensor/ultrasonicmodbus | Distance (mm) from an RS485/Modbus ultrasonic module (A01ANY4B); needs `SENSOR_ULTRASONIC_SLAVE_ID` |
| `Sensor_HCSR04` | sensor/hcsr04 | Distance (mm) from an HC-SR04 trigger/echo module, temperature compensated. Has an `IN`. Freestanding, no external library |
| `Sensor_A01NYUB` | sensor/a01nyub | Distance (mm) from a DFRobot A01NYUB (or A02YYUW) waterproof module sending frames on a UART. Freestanding, no external library |
| `Sensor_SoilModbus` | sensor/soilmodbus | Soil moisture (%) + temperature from an RS485/Modbus probe (DFRobot SEN0600 and similar); needs `SENSOR_SOILMODBUS_WANT` |
| `Sensor_SDS011` | sensor/sds011 | Particulate matter PM2.5 + PM10 (µg/m³) from a Nova SDS011 on a UART, as in the airRohr kit. ESP32 only. Freestanding, no external library. Extends `Sensor_PM` |
| `Sensor_HM3301` | sensor/hm3301 | Particulate matter PM1.0 + PM2.5 + PM10 (µg/m³) from a Seeed Grove HM3301 on I2C. Freestanding, no external library. Extends `Sensor_PM` |
| `Sensor_PM` | sensor/pm | Base class for laser particulate sensors - the warm-up / read / average / sleep cycle |

### There is no `Sensor_HT` — and `captiveLines()` is on `Sensor`

`Sensor_HT` used to be the base class for every temperature+humidity sensor (SHT, DHT, BME280,
BME680, the old ENS160+AHT21). It has been **removed**: all it did was construct the two
`OUTfloat`s, offer `set(temp, humy)`, and print those two values in the captive portal — while
blocking anything that has temperature but not humidity (a BMP280) from sharing code with
something that has both.

What replaced it:

- **The outputs live in the sensor.** Each class declares its own `OUTfloat* temperature;` and
  `OUTfloat* humidity;`, constructs them in its initialiser list and `push_back`s them onto
  `outputs`. Two lines each, and the class is then free to choose its own base — which is what
  lets `Sensor_BME280` sit under `Sensor_BMx280` next to a humidity-less `Sensor_BMP280`.
- **`set(temp, humy)` is gone**; call `temperature->set(t); humidity->set(h);`.
- **`Sensor::captiveLines()` is generic.** It prints one read-only line per entry in `outputs`
  using that output's `name` and its optional `unit`, so a sensor that just reports values needs
  no override at all — `Sensor_BME280`, `Sensor_BME680` and `Sensor_INA219` each dropped a
  hand-written one. `captiveValueLines()` returns just the `<br>Name: value unit` fragment, for
  a sensor that has something extra to show (`Sensor_ENS160` appends its two `IN`s).
- **`IO::unit`** (`system/io.h`) is a `const char*`, default `nullptr`, set on the output after
  constructing it (`temperature->unit = "C";`). Display only — it is not sent to the UX, which
  gets its labels from the server's schema — and it is not a constructor argument because that
  would mean touching every `IO` constructor in the library for a captive-portal nicety.

Sensors whose captive-portal entry is *editable* — `Sensor_Float` (calibrate), `Sensor_Soil` and
`Sensor_LoadCell` (tare) — still override `captiveLines()` with `captive->addNumber()`/
`addButton()`, and are unaffected.

### `OutputRange` — UX defaults through a shared base class

`defaults.h` is generated from the server's `modules.yaml`, keyed by **module id**:
`DEFAULT_aht21_temperature_min`, `DEFAULT_bmp280_pressure_max` and so on. A base class shared by
several chips cannot name those macros — `Sensor_AHT` does not know whether it is an `aht20` or
an `aht21` until the subclass tells it. So the subclass passes them down as an `OutputRange`
(`{min, max, color}`, in `sensor/sensor.h`):

```cpp
Sensor_AHT21::Sensor_AHT21(...)
  : Sensor_AHT("aht21", name, address, wire, retain,
      {DEFAULT_aht21_temperature_min, DEFAULT_aht21_temperature_max, DEFAULT_aht21_temperature_color},
      {DEFAULT_aht21_humidity_min, DEFAULT_aht21_humidity_max, DEFAULT_aht21_humidity_color})
  { }
```

Sensors with a fixed id (`Sensor_BME680`, `Sensor_ENS160`) name their macros directly, through
`IO_DEFAULTS(<module>_<leaf>)` (in `system/io.h`), which expands to the three of them:

```cpp
temperature(new OUTfloat("sht", "temperature", "Temperature", 0, 1, IO_DEFAULTS(sht_temperature), false))
```

Use it with the **short** `INfloat`/`INuint16`/`OUTfloat`/`OUTuint16` constructors, which make
`default_min`/`default_max` equal to min/max - so `discover()` sends neither and the UX keeps the
schema's. Passing the same pair twice to the long constructor does the same thing and is what this
replaced. The long constructor is still right where min/max come from the caller and the
defaults from the schema (`Control_Hysteresis`: `min, max, IO_DEFAULTS(...)`).

min/max are not only for the UX: they bound the captive portal's number fields and `/cycle`'s
wraparound, so the node needs real values even when it sends nothing.
Sensors whose id comes from the sketch and whose ranges are computed at runtime — `Sensor_INA219`
scales `current`/`power` from `MAX_CURRENT`, `Sensor_UltrasonicModbus` takes a max — deliberately keep
those runtime values, which are more accurate than a schema constant.

**Colours come from the macros, not from literals.** `DEFAULT_<module>_<leaf>_color` is the one
place a colour is decided; writing `"blue"` or `"#0000ff"` into a constructor creates a second
place that can drift from the schema silently. Note the macro is named for the **schema module**,
which is not always the file: `Sensor_BH1750` uses `DEFAULT_lux_lux_color`, because the module is
`lux`.

Three kinds of colour literal are deliberately still there, and are not the same thing:

- **Values, not display colours.** `Actuator_Ledbuiltin`'s colour argument is what the LED
  actually glows, not how the UX draws it. A schema display colour would be the wrong source.
- **Generic defaults with no module.** `OUTtext`'s `color="#000000"` default argument belongs to
  no module or leaf, so no macro applies.
- **Leaves the schema does not describe.** `Sensor_Button` publishes `click`/`long`/`double`/
  `triple` against a schema with only `button`; `Sensor_DissolvedOxygen`'s water-temperature input
  and `Control_Gsheets` are not described at all. Those are schema decisions, not conversions.
  (The display controls - `control_oled_ht`, `control_oled_gps`, `control_oled_single`,
  `control_lcd_ht` - are in the schema, so the UX can offer their inputs for wiring. The
  examples' copies of `control_oled_gps`/`control_lcd_ht` still carry literals, as code outside the
  library cannot assume `defaults.h` is current. `control_oled_ht` moved into the library in
  2026-12, and so uses `IO_DEFAULTS`.)

**Adding a sensor means adding to `modules.yaml` too.** A module id with no entry there gets no
UX labels, and `generate-defaults.js` emits no `DEFAULT_<module>_*` macros for it. Every module
the library can publish now has one; the workflow is: edit
`frugal-iot-server/config.d/schema/{modules,topics}.yaml`, copy both to the three
`frugal-iot-logger/examples/*/config.d/schema/` directories, run
`node scripts/generate-defaults.js` in `frugal-iot-logger`, and copy the resulting `defaults.h`
over `src/defaults.h` here.

### System_I2C helpers

`System_I2C` is a plain class (not `System_Base`), one instance **per addressed device**,
holding `addr` plus a `TwoWire*` and a pointer to the shared `System_I2C_Bus`. That second class
is one object per physical bus - `System_I2C_Bus::forWire(wire)`, the same shape as
`System_OneWire::forPin()` - and owns everything that is per-bus rather than per-device: the
`begin()` and its de-duplication, the `scan()`, and the bus's power pins (see "Switching power to
peripherals" above). Prefer these over hand-rolling:

| Method | Use |
|--------|-----|
| `initialize()` | `wire->begin(I2C_SDA, I2C_SCL)` on the shared bus, **de-duplicated per bus** — every device on a bus calls it from its own `setup()`. Powers the bus first, and is called again after a power cycle. With `-D SYSTEM_I2C_DEBUG` it also runs `scan()`, each time the bus comes up |
| `bus()` | The shared `System_I2C_Bus` — what a sensor's `powerInterface()` returns, and where a sketch reaches a second bus's `powerPins()` |
| `sendRegister(reg, value)` | Write one byte to a register |
| `sendRegister16(reg, value)` | Write a big-endian 16-bit register |
| `send1read(cmd, bytes)` | Send a register/command byte, read N bytes back as a big-endian integer (N ≤ 4) |
| `send1read1(cmd)` | The one-byte case |
| `sendAndRead(reg, buf, len)` | Send a register byte, read `len` bytes into a buffer |
| `isPresent()` | Does anything ACK at this address? Cheap wiring check before any chip-specific id read |
| `scan()` | Print every address that ACKs **on this object's bus** |

`sendRegister`, `sendRegister16`, `send1read` and `isPresent` were added after finding the same
code hand-rolled in several sensors: the ENS160's `sendAndWait()` and the BME280's `writeReg()`
were byte-identical implementations of the register write, and `ms5803.cpp` paired
`send()`+`read()` five times where `send1read()` now does it. `initialize()` gained the per-bus
guard because every I2C sensor called `wire->begin()` — see the "unnecessary since already
called" note in the old `ens160aht21.cpp` and TODO-115/TODO-16 in `sht.cpp`. `scan()` previously scanned
the global `I2C_WIRE` regardless of which bus the object was on.

The automatic `scan()` under `SYSTEM_I2C_DEBUG` hangs off `initialize()`'s per-bus guard, so it
prints once per `TwoWire` no matter how many devices are on it. `sht.cpp`, then `bh1750.cpp` and
`lcd.cpp`, used to call `wire->begin()` directly and so missed it; all three now hold a
`System_I2C` and go through `initialize()`, which is also what gives their `powerPins()` a bus to
land on. They keep their own `scan()` calls under their own `*_DEBUG` flags.

`read()` returns **false when the device supplied nothing** (the old TODO-101). It used to return
true unconditionally, and a NACKed read filled the buffer with `wire->read()`'s -1 - a block of
`0xFF` the caller could not tell from data. A sensor that signals "not ready yet" by NACKing the
read, which is what both SHT families do with clock stretching disabled, cannot be driven at all
without this.

### Sensor_INA219

Freestanding over `System_I2C` — no external library. Five outputs, so it extends `Sensor`
directly (the `Sensor_GPS` shape) rather than `Sensor_Float`. `load = bus + shunt/1000`.

Register layout, LSB scalings (shunt 10 µV/bit signed, bus 4 mV/bit after `>>3`, power LSB =
20 × current LSB) and the calibration arithmetic (`current_LSB = maxCurrent/32768`,
`cal = 0.04096/(current_LSB × shunt)`) were cross-checked against `RobTillaart/INA219` (MIT)
rather than written from memory.

**The calibration trap.** `current` and `power` are meaningless unless
`SENSOR_INA219_SHUNT_OHMS` matches the resistor fitted to the board, and the failure is
**silent** — `shunt` and `bus` stay perfectly correct while `current` and `power` are wrong by
the ratio of the two resistances. Common breakouts fit 0.1 Ω (the default); high-current boards
fit 0.002 Ω, which would read 50× off against it.

```ini
build_flags =
    -D SENSOR_INA219_WANT            ; main.cpp's per-board switch
    -D SENSOR_INA219_SHUNT_OHMS=0.1  ; MUST match the board
    -D SENSOR_INA219_MAX_CURRENT=3.2 ; A; sets resolution (LSB = MAX_CURRENT/32768)
    ;-D SENSOR_INA219_ADDRESS=0x40 -D SENSOR_INA219_CONFIG=0x3FFF -D SENSOR_INA219_DEBUG
```

Bus-register bit 0 is the chip's own math-overflow flag: when set, `shunt` and `bus` are still
published but `current`/`power` are skipped and a message suggests raising `MAX_CURRENT`.

**Power.** Converting continuously costs ~1 mA — for a battery node, more than the thing being
measured. So the chip is left in MODE `000` (power-down, ~6 µA) and woken only for the instant
it is read: write MODE `011` (triggered) → poll the bus register's conversion-ready bit → read
the four registers → back to MODE `000`. Define `SENSOR_INA219_CONTINUOUS` for the old
always-on behaviour, trading ~1 mA for an instant read instead of a ~136 ms blocking wait (at
the default 128-sample averaging on both channels).

This is the pattern to copy for any sensor with a low-power mode:

- **`powerDown()`** (reached via `Sensor::prepare()` before sleeping) writes MODE `000`
  **before** calling the base, so the I2C write happens while the chip still has power.
- **`powerUp()`** (via `Sensor::recover()`) calls the base and then only sets a
  `needs_config` flag. It deliberately does **not** write registers, because
  `System_Power::recover()` runs its `SYSTEM_POWER_ON_DELAY` *after* every sensor's
  `powerUp()` has returned — an I2C write from inside `powerUp()` can hit a chip whose supply
  is still ramping. The flag is acted on at the next read, and rewrites the calibration
  register as well as the config so it is correct whether or not the board actually cut power.

Note the triggered mode helps in **every** power mode, not just sleep:
`System_Power::prepare()` is guarded by `if (mode)`, so under `Power_Loop` nothing ever calls
`prepare()`/`recover()` and a continuously-converting chip would draw its ~1 mA forever. That
guard is also why none of the switched rails in "Switching power to peripherals" are cycled under
`Power_Loop` either.

`SENSOR_INA219_CONFIG` (default `0x3FF8`) holds only the range/gain/averaging bits — the low 3
MODE bits are owned by the class and masked off whatever you pass, so a datasheet-literal
`0x3FFF` also works.

### Sensor_Sampled — the median of several readings (issue #236)

`sensor/sampled.h`, between `Sensor_Float` and its two users, `Sensor_Analog` and
`Sensor_Ultrasonic`. It replaced two separate medians - `Sensor_Analog::readMedian()` and the ping
loop in `Sensor_HCSR04::readFloat()` - which did the same sort but differed in sample type, count,
even-count rule and whether a bad reading could be dropped.

A subclass supplies `bool readRaw(int &raw)`: one reading, **already sanity-checked** - false for
a no-echo ping, a pinned ADC, anything out of range - and printing its own per-reading debug.
`readValidateConvert()` is then:

```
readRaw() up to maxReads times, gapMs apart, keep the good ones, stop at `wanted`
  -> median as an int (even count: mean of the middle two, rounded down)
  -> convert(int) -> validate(float) -> published, or nan if no reading was good
```

**Range checks go in `readRaw()`, not `validate()`.** The median of in-range readings is always in
range, so checking each reading is enough, and it is what lets a bad reading be dropped (and
another taken) instead of pulling the median. `validate(float)`, on the converted result, is left
with "were there any good readings" - `NAN`. On `Sensor_Analog`, `readRaw()` is `readInt()`
checked by `validate(int)`, so the irrigation repo's `Sensor_Tank`/`Sensor_Heatsink` and the
library's Soil/DO/Voltage/Battery keep their overrides unchanged.

`takeMedian(wanted, maxReads = wanted, gapMs = 0)`, chainable. With no call it is one
`readRaw()`, which is `Sensor_Float`'s behaviour. `takeMedian(1, n)` is "retry until one good
reading". `Sensor_HCSR04`'s constructor calls `takeMedian(SENSOR_HCSR04_SAMPLES,
SENSOR_HCSR04_MAX_PINGS, SENSOR_HCSR04_INTERVAL_MS)`; a sketch calling it again overrides that.
The buffer of `wanted` ints is allocated by `takeMedian()`, once, so there is no compile-time
maximum (the old `SENSOR_ANALOG_MEDIAN_MAX`, and `SENSOR_ANALOG_MEDIAN_GAP_MS`, are gone).

`SENSOR_SAMPLED_DEBUG` (turned on by `SENSOR_ANALOG_DEBUG` and `SENSOR_ULTRASONIC_DEBUG`) prints
`<id>:`, then each subclass's per-reading output, then `- n good of m, median X -> value`.

### Sensor_DissolvedOxygen — and how to give a Sensor an input

Extends `Sensor_Analog`, enabled by passing a pin (`SENSOR_DO_PIN` in the demo). Publishes mg/L.

**It maps onto `Sensor_Analog` without overriding `convert()`.** The DO formula is
`DO = voltage_mv * DO_saturation(T) / V_saturation(T)` — pure multiplication — and
`Sensor_Analog` already publishes `(reading - offset) * scale`. So:

- `readInt()` returns the probe voltage in **millivolts**, not raw counts
- `offset` is 0
- `scale` is recomputed as `DO_saturation(T) / (V_saturation(T) * 1000)` whenever a new water
  temperature arrives (the `/1000` converts the table's µg/L to mg/L)

Note the method names: `Sensor_Analog` uses `Sensor_Sampled`'s **int** chain —
`readInt()`, `validate(int)` (on each reading), `convert(int)` — so `readFloat()` is not involved at all.

**This was the first `Sensor` with an `IN`** (`Sensor_ENS160` is the second), and there are
three traps if you add another:

1. `Sensor` has only `std::vector<OUT*> outputs` — no `inputs`. The input is a plain member.
2. `Sensor::dispatch()` wraps everything in `if (msg.module() == id)`, but a *wired* input
   receives messages published by a **different** module. So the input's `dispatch()` must be
   called **outside** that test, before delegating upward — exactly what `Control::dispatch()`
   does, and the reason it can't simply be delegated.
3. Call `input->setup()` yourself and add it to `discover()` — `Sensor` does neither for you.

Nothing wires the input by default. The sketch wires it (`dox->wireFrom(ds18b20)` - it is the
sensor's `defaultInput()`), or the UX does later; a path stored on LittleFS or set in the UX takes
precedence over the sketch's wiring. (`SENSOR_DO_TEMPERATURE_PATH` used to do this and is gone.)

```ini
build_flags =
    -D SENSOR_DO_PIN=34
    ;-D SENSOR_DO_CAL1_V=269 -D SENSOR_DO_CAL1_T=25   ; single-point calibration
    ;-D SENSOR_DO_CAL2_V=... -D SENSOR_DO_CAL2_T=...  ; define BOTH for two-point
    ;-D SENSOR_DO_DEBUG
```

`captiveLines()` is overridden to show the reading read-only: `Sensor_Float::captiveLines()`
offers it as an editable number, which on a `Sensor_Analog` means `calibrate()` and would set a
`scale` that the next temperature message immediately overwrites.

### Sensor_BMP280 and Sensor_BME280

Both chips are driven by **one** class, `Sensor_BMx280` (`sensor/bmx280.h`), with two
three-line subclasses that fix the module id and the chip id it insists on. A BME280 is a
BMP280 plus a humidity channel, right down to the register map — same chip-id/reset/status/
ctrl_meas/config registers, same 26-byte temperature+pressure calibration block at `0x88`, same
forced-mode sequence — so the extra 7-byte humidity calibration block at `0xE1`, the `ctrl_hum`
register and two more data bytes are all the difference there is. On a BMP280 the `humidity`
output is simply `nullptr`, the same "absent output is a null pointer" pattern
`Sensor_BME680` uses for its gas channel.

Freestanding over `System_I2C` — **no external library** — in the same spirit as
`Sensor_ms5803`. The compensation arithmetic and calibration unpacking are ported from Bosch's
own reference driver, `boschsensortec/BME280_SensorAPI` (`bme280.c`, `BME280_DOUBLE_ENABLE`),
which is BSD-3-Clause and therefore compatible with this library's MIT licence — the
attribution notice at the top of `bmx280.h`/`.cpp` is the requirement. Port rather than
reimplement, because `dig_h4`/`dig_h5` sign-extend the MSB *before* shifting
(`(int16_t)(int8_t)reg_data[3] * 16`), which is easy to get subtly wrong and yields
plausible-but-incorrect humidity.

`double` not `float`: the pressure polynomial divides by constants up to `2147483648.0`,
beyond a 24-bit float mantissa. It runs once per read cycle, so the cost is irrelevant.

**The chip id is enforced, not sniffed.** `setup()` resets the device and requires `0x60` for a
`Sensor_BME280`, or `0x58` (plus Bosch's `0x56`/`0x57` engineering samples) for a
`Sensor_BMP280`, calling `setupFailed()` otherwise. The two boards look identical and are sold
interchangeably, and a BME280 driven as a BMP280 would publish perfectly plausible temperature
and pressure while silently having no humidity — so the sketch has to say which one is fitted.
`0x61` is a BME680/BME688, a different register map entirely.

Reads in Bosch's **weather monitoring** configuration — forced mode, 1× oversampling on all
channels, IIR filter off — so the chip sleeps between reads, which suits one reading per wake
cycle. Each read also rejects an all-`0xFF` data block, because Bosch's compensation clamps to
the rated range and would otherwise silently publish 85 °C for a disconnected device.

Altitude is deliberately **not** published — it is a re-expression of pressure against an
assumed sea-level reference, better derived downstream from `<id>/pressure`.

```ini
; platformio.ini — the classes are always compiled; these flags are main.cpp's per-board switch
build_flags =
    -D SENSOR_BME280_WANT
    ;-D SENSOR_BME280_ADDRESS=0x77   ; default: scan 0x76 then 0x77; set to pin one address
    ;-D SENSOR_BMP280_ADDRESS=0x77   ; ditto for the BMP280
    ;-D SENSOR_BME280_DEBUG          ; either DEBUG flag turns on the shared debug output
    ;-D SENSOR_BMP280_DEBUG
```

```cpp
frugal_iot.sensors->add(new Sensor_BME280("BME280"));   // bme280/temperature|humidity|pressure
frugal_iot.sensors->add(new Sensor_BMP280("BMP280"));   // bmp280/temperature|pressure
// or pin the address, so anything else is an error: new Sensor_BME280("BME280", 0x77, &I2C_WIRE, true)
```

Verification: the port was cross-checked against Bosch's functions on the host over 200,000
randomized calibration/raw-value combinations — calibration unpacking, 20/16-bit raw
assembly, `t_fine`, and all three compensated outputs were bit-identical. That check predates
the split into `bmx280.cpp`, which moved the arithmetic unchanged.

### Sensor_AHT20 and Sensor_AHT21

One base class (`Sensor_AHT`, `sensor/aht.h`) and two subclasses that differ **only** in their
module id — `aht20/temperature` vs `aht21/temperature`. As far as this driver is concerned the
two chips are the same device: same address, same soft-reset/trigger/status commands, same
20-bit humidity-then-temperature layout, same conversion. The subclasses exist so the topics,
and the sketch, say which chip is actually fitted.

Freestanding over `System_I2C`; lessons and some bits from `adafruit/Adafruit_AHTX0` (MIT).
This is the AHT half of the old `sensor/ens160aht21.cpp` — see `Sensor_ENS160` below.

`SENSOR_AHT_CMD_INIT` defaults to `0xE1`, which is Adafruit's value and what the ENS160+AHT21
boards here have always been sent. Both datasheets specify `0xBE` (`0xE1` is the AHT10's), and
these parts are factory calibrated either way, so it is close to a no-op — but it is a `#define`
so a board that objects can be given `0xBE` without touching the driver.

Two things the old code got wrong, fixed here: the busy-wait had **no timeout**, so a missing
chip spun forever (a watchdog reset, not an error message); and nothing validated the reading,
so the characteristic 0 °C/0 % failure was published as real data.

```cpp
frugal_iot.sensors->add(new Sensor_AHT21("AHT21"));
// ;-D SENSOR_AHT_ADDRESS=0x39  ;-D SENSOR_AHT_CMD_INIT=0xBE  ;-D SENSOR_AHT_DEBUG
```

### Sensor_ENS160 — and why the ENS160+AHT21 is now two sensors

`sensor/ens160.h`. Publishes `aqi` (1–5), `tvoc` (ppb) and `eco2` (ppm), plus `aqi500` on an
ENS161. Was half of `sensor/ens160aht21.cpp`, which drove both chips of the common
"ENS160+AHT21" breakout from a single class.

**The split.** The ENS160 needs an ambient temperature and humidity to compensate its gas
plate, but it does not care where they come from — the AHT21 sharing the breakout, an SHT
elsewhere on the node, or a reading published by another node entirely. Welding the two chips
together made the AHT21 unusable on its own, made the ENS160 unusable without one, and hid the
dependency from the UX. So the compensation values are now `IN`s (the `Sensor_DissolvedOxygen`
shape), which the sketch wires - to the AHT21 on the combined board, or anything else. Nothing
wires them by default (`SENSOR_ENS160_TEMPERATURE_PATH`/`_HUMIDITY_PATH` used to, and are gone).

```cpp
Sensor_AHT21* aht = new Sensor_AHT21("AHT21");
Sensor_ENS160* ens = new Sensor_ENS160("ENS160");
frugal_iot.sensors->add(aht);
frugal_iot.sensors->add(ens);
ens->temperature->wireFrom(aht->temperature); // Two inputs, two outputs - no defaults, so name both
ens->humidity->wireFrom(aht->humidity);
// ;-D SENSOR_ENS160_ADDRESS=0x52  ;-D SENSOR_ENS160_DEBUG
```

`eco2` is *equivalent* CO2 — derived from the VOC reading, not measured, so it will not see
CO2 from breathing unless VOCs come with it.

Three fixes came with the split: the part id was previously read only inside an `#ifdef DEBUG`,
leaving `isENS161` **uninitialised** in a normal build (and with it, whether `aqi500` meant
anything); `aqi500` is now dropped from `outputs` in `setup()` on an ENS160 rather than
discovered as a topic that only ever carries its initial 0; and the wait for new data has a
timeout instead of spinning forever on a missing chip.

### Sensor_SHT — and why it detects the chip at runtime

`sensor/sht.h`. Publishes `sht/temperature` and `sht/humidity`. Handles **both** the SHT3x and
the SHT4x families, freestanding over `System_I2C`. It replaced a version that drove
RobTillaart's `SHT85` and `SHT4x` libraries, one or the other selected by `SENSOR_SHT_SHT4x` at
compile time; both dependencies are now gone from `library.json` and `library.properties`.

**Runtime detection, because getting this wrong is invisible.** The two families look identical,
sit at the same 0x44, and both acknowledge their address - and the old `begin()` did nothing but
range-check the address and send a one-byte soft reset, which *both* families acknowledge. So a
node built for the wrong chip reported `begin ok`, scanned a perfectly healthy bus, and then
returned nothing forever. `detect()` asks each family for something only it can answer, and the
CRC on the reply is what makes the answer trustworthy:

| Family | Question | What the other one does |
|---|---|---|
| SHT3x | 16-bit `0xF32D`, status register, 3 bytes | `0xF3` is not an SHT4x command, and unknown commands are not acknowledged - so it NACKs the write and is left with nothing half-sent |
| SHT4x | one-byte `0x89`, serial number, 6 bytes | an SHT3x reads `0x89` as the FIRST HALF of a 16-bit command, waits for a second byte, and NACKs the read |

A failed probe costs one core-level I2C error line in the log. SHT3x is tried first, being the
commoner part and the historical default, so those boards boot clean. **`SENSOR_SHT_SHT4x` no
longer selects a driver** - it now only means "expect a 4x", flipping the probe order so a known
SHT4x board boots clean instead. Every `platformio.ini` and `platform.h` that sets it keeps
working unchanged.

**Do not go back to a fixed delay before the read.** Both families are driven in single-shot mode
with clock stretching disabled, and that is how they report "still converting" - they NACK the
read. So the read *is* the readiness test, and the settle time is only an estimate of when to
start asking. The libraries' `dataReady()` was a timer that never asked the chip, and its SHT3x
estimate needed 16 ms elapsed while a high-repeatability conversion is specified at up to 15.5 ms
- so the first conversion after a reset regularly outran it and **the first reading of every boot
came back `nan`**. `readValidateConvertSet()` retries the read until the part answers or
`SENSOR_SHT_TIMEOUT_MS` (50) is up, and reports how long it took when it needed more than one go.

**The address is searched too, for the same reason.** Both families answer on 0x44 or 0x45,
chosen by a link on the breakout, and the parts are unlabelled - so on a sensor somebody has just
been handed, "one of those two" is all that is known.

| `SENSOR_SHT_ADDRESS` | Behaviour |
|---|---|
| undefined (the default) | try 0x44, then 0x45 |
| defined, or an address passed to the constructor | **only** that address; not finding it is an error |

Pinning it is what you want once a board is known: a mis-set link is then reported instead of
silently working, which matters when the two addresses are two different sensors on one bus. The
sentinel for "nothing said" is `SENSOR_SHT_ADDRESS_AUTO` (0x00, not usable as a device address),
which is what `SENSOR_SHT_ADDRESS` now defaults to - so every existing sketch passing
`SENSOR_SHT_ADDRESS` to the constructor gets the search without being touched.

The search leads with `System_I2C::isPresent()`, a zero-length probe the ESP32 core logs at
`log_v` rather than `log_e`. An address with nothing on it is therefore silent, and only a failed
*family* probe costs an error line - so the common case (an SHT3x at 0x44) still boots clean.

```cpp
frugal_iot.sensors->add(new Sensor_SHT("SHT"));          // address/wire/retain all default
// ;-D SENSOR_SHT_ADDRESS=0x45  ;-D SENSOR_SHT_SHT4x  ;-D SENSOR_SHT_TIMEOUT_MS=50  ;-D SENSOR_SHT_DEBUG
```

Temperature is the same formula on both (`-45 + 175*raw/65535`); humidity is not (`100*raw/65535`
on a 3x, `-6 + 125*raw/65535` clamped to 0..100 on a 4x). The CRC-8 is poly `0x31` init `0xFF`,
shared by both families, and covers every 16-bit word either of them returns.

### Sensor_BME680

Same shape as `Sensor_BME280` — `temperature` and `humidity` outputs, freestanding over
`System_I2C`, no external library — plus a `pressure` output in hPa and a `gas` output in kΩ.
It does **not** share `Sensor_BMx280`: the BME680's register map, calibration layout and
compensation are a different Bosch driver altogether, so there would be nothing to share but
the name.

```ini
; platformio.ini — the class is always compiled; this flag is main.cpp's per-board switch
build_flags =
    -D SENSOR_BME680_WANT
    ;-D SENSOR_BME680_ADDRESS=0x77       ; default 0x76; 0x77 if SDO is tied high
    ;-D SENSOR_BME680_HEATER_TEMP_C=320  ; gas plate target, capped at 400 by the chip
    ;-D SENSOR_BME680_HEATER_MS=150      ; hold time before the plate is sampled
    ;-D SENSOR_BME680_DEBUG
```

```cpp
frugal_iot.sensors->add(new Sensor_BME680("BME680"));
// Temperature/humidity/pressure only - no heater, no gas output, no 150ms wait:
// new Sensor_BME680("BME680", SENSOR_BME680_ADDRESS, &I2C_WIRE, true, false)
```

**Ported from a different upstream to bmx280.cpp.** Bosch retired `BME680_driver`; the
current reference is `boschsensortec/BME68x-Sensor-API` (`bme68x.c`), also BSD-3-Clause,
covering both chips. And unlike bmx280.cpp this port is **`float`, not `double`** — Bosch's
default variant for this chip is single precision (`BME68X_USE_FPU`), and matching it exactly
is what makes a bit-for-bit host check possible. There is no RobTillaart BME680 library to
cross-read against; the ones that exist (Adafruit, Zanduino, DFRobot) all wrap Bosch's driver.

**BME680 and BME688 are both accepted.** They share chip id `0x61` and are told apart by the
variant id at register `0xF0` (`0x00` = BME680, `0x01` = BME688). The variant selects a
*completely different* gas-resistance formula and a different `run_gas` bit pattern, and
getting it wrong yields a plausible-but-wrong resistance rather than an obvious failure — so
`setup()` reads it and every read honours it.

**Gas resistance is not an air quality index.** It is the resistance of a heated metal-oxide
plate: it falls as reducing (VOC) gases rise, so higher is cleaner air, but the absolute value
drifts with humidity, temperature and age. Turning it into IAQ requires Bosch's BSEC, a
closed-source per-architecture binary that cannot be redistributed under this licence, so it
is deliberately not attempted — publish the trend and derive an index downstream. The reading
is skipped (rather than published wrong) unless the chip's `gas_valid` **and** `heat_stab`
status bits are both set; the first read after power-up typically has neither.

**Cost of the gas channel.** The heater draws order 12 mA for `HEATER_MS`, and the read
*blocks* for that long too (~12 ms of TPH conversion plus the heater time, against the BME280's
~8 ms). Pass `wantGas=false` on a battery node: the heater is left off, the wait disappears,
and the `gas` output is never created rather than publishing a value that never changes.

Two other differences from `Sensor_BME280` worth knowing:

- **All measurement registers are rewritten before every read**, not once in `setup()`. A chip
  that has been power-cycled between reads (`Sensor::prepare()`/`recover()`) comes back with
  the heater off and 0× oversampling, which would keep publishing temperature and humidity
  quite happily — the failure would be invisible.
- **The heater setpoint depends on ambient temperature**, so `calc_res_heat` is recomputed each
  cycle from the last good reading instead of against Bosch's assumed 25 °C.

Bosch's BME680 compensation, unlike the BME280's, does *not* clamp to the rated range, so
`validate()` is what keeps nonsense off MQTT; an all-`0xFF` field read (absent device) is
rejected separately, as is a conversion that never sets the new-data bit.

Verification: same treatment as the BME280 — the port was cross-checked on the host against
Bosch's own `calc_*` functions (compiled from `bme68x.c`) over 200,000 randomized
calibration/raw combinations plus 20,000 randomized register maps for the calibration
unpacking. Temperature, pressure, humidity, `t_fine`, both gas formulas, `res_heat` and
`gas_wait` were bit-identical, and all 26 unpacked coefficients matched.

### 1-Wire (`system/onewire.h`) and how DS18B20 probes are bound

`System_OneWire` is one object per physical bus, shared by every device on it - the same split as
`System_RS485`/`System_Modbus` and `System_I2C`/`System_I2C_Bus`, and all three are
`System_Interface` subclasses so that the bus is what carries the power pins. Two things drove it:

**Built on OneWireNg, not OneWire + DallasTemperature.** `pstolarz/OneWireNg` and its `DSTherm`
driver, since 2026-10. Paul Stoffregen's OneWire 2.3.8 does not compile for the ESP32-C6 (it
assigns a `uint32_t` to GPIO registers IDF 5 declares as structs), and DallasTemperature depends on
it. OneWireNg's `OneWire` compatibility class can carry an unchanged DallasTemperature, but only
via pstolarz's unpublished fork - the published one still pulls in Stoffregen's OneWire, giving two
`OneWire.h` - and DallasTemperature was only eight calls in `onewire.cpp`. Search is filtered to
thermometer families (`filterSupportedSlaves()`), the ids are cached by `scan()` so `addressAt()` no
longer walks the bus, resolution is set read-modify-write per probe without an EEPROM copy, and a
convert polls for completion (`SCAN_BUS`) unless a probe is parasitic.

**Position is not identity.** DallasTemperature's `getTempCByIndex(n)`, used before the bus was
split out, re-walked the search tree on every read and returned whatever sat at position *n*. Add, remove or replace a probe and
everything after it renumbers — so two believable temperatures end up attributed to the wrong
things, with nothing reporting an error. `Sensor_DS18B20` addresses by ROM id instead.

**A conversion is expensive and shared.** A convert is broadcast to the whole bus and then
blocks until it completes — up to 750 ms at 12-bit. A sensor owning its own bus object pays that itself, so three probes on one pin
cost 2.25 s of blocking per cycle for one conversion's worth of information. The bus converts at
most once per `SYSTEM_ONEWIRE_RECONVERT_MS` (1 s), so the first sensor in a `periodically()` pass
pays the 750 ms and the rest read the scratchpad it filled. `converted` starts false and the
object is rebuilt by the restart that deep sleep really is, so the first read after any boot or
wake always converts rather than reading a scratchpad nothing ever filled. `millis()` is the right
clock here — this is sub-cycle timing, and the flag covers the sleep case.

**Binding needs no attention in the ordinary case, and is never typed into a sketch.** A stored
binding whose probe is present is always used. Beyond that there is exactly one automatic rule:

> If exactly one sensor on the bus is unbound **and** exactly one probe is unclaimed, they are
> matched up.

That single rule covers everything worth automating:

| Situation | What happens |
|---|---|
| One sensor, one probe, nothing configured | Matched — the ordinary node needs no configuration at all |
| A probe replaced on a multi-probe bus | The others keep their stored bindings, so the orphaned sensor and the new probe are the only two left over, and are matched |
| Binding a multi-probe bus by hand | Name all but one; the last follows |
| Two or more unbound, or two or more unclaimed | Left alone — guessing which probe is the air one and which is the battery one is precisely the silent mis-attribution that ROM-id addressing exists to prevent. Unbound sensors publish `nan` and the portal lists the ids to choose from |
| A stored binding whose probe has gone | Dropped, so the sensor becomes an orphan and the rule above may re-match it. The stored id stays on disk on purpose: if that probe is reconnected, the explicit choice wins again |

Binding by hand is the captive portal or MQTT, **not** the frugal-iot-client dashboard, and that
is a decision rather than an oversight. The client cannot enumerate a 1-Wire bus — it only sees
MQTT — so offering a list of discovered probes there would mean the node publishing its bus
contents purely for a remote client to re-display, plus a new schema key and a new widget type,
across four repos. It would buy very little: the automatic rule above covers a single-probe node
and a replaced probe, so the only moment a human is needed is commissioning a bus with two or
more probes on it — which is exactly when someone is stood next to the hardware and the node's
own AP is the easiest thing to reach.

An automatic match is deliberately **not** persisted — storing it would mean that replacing the
probe left the node bound to an id that no longer exists, turning a setup that works into one
that does not, for no gain, since the same match is made again on the next boot.

The matching is the one decision no single sensor has the information to make, so it lives on the
bus (`System_OneWire::resolveUnbound()`, reached through a small `OneWireDevice` interface so that
`system/` need not know about `sensor/`). It runs on the first read rather than in `setup()`,
because at setup time the other sensors on the bus may not have read their own config yet;
`periodically()` only runs once the whole group is set up. It re-runs after any binding changes,
which is what lets naming the second of three probes pull in the third.

Binding is `set/<sensorid>/id = <romid>`, persisted to LittleFS, so the captive portal, the UX and
MQTT all reach it the same way. The portal shows the dropdown only when there is more than one
probe — with one there is nothing to choose and a row of hex is noise. So a multi-probe node is
given meaningful sensor ids in the sketch and bound once, on site, from a phone:

```cpp
System_OneWire* ow = System_OneWire::forPin(SENSOR_DS18B20_PIN);
frugal_iot.sensors->add(new Sensor_DS18B20("ds18b20-air",  "Air Temperature",     ow, true));
frugal_iot.sensors->add(new Sensor_DS18B20("ds18b20-batt", "Battery Temperature", ow, true));
```

The single-probe case stays one line and needs no bus object — the pin-taking constructor calls
`System_OneWire::forPin()`, which returns the shared bus for that pin, so two sensors on one pin
share automatically whether or not the sketch knows buses exist.

```cpp
frugal_iot.sensors->add(new Sensor_DS18B20("ds18b20", "Soil Temperature", SENSOR_DS18B20_PIN, true));
```

**The bus scan must happen after the rail is up, and is retried while it finds nothing.** Both
halves of that were regressions when the bus was split out of `Sensor_DS18B20`, and together they
made a working node stop reading entirely. `Sensor_DS18B20::setup()` called `bus->initialize()`
*before* `Sensor_Float::setup()` - and `Sensor::setup()` is what called `powerUp()`. On a node
whose probe or whose 4.7k pull-up hangs off a switched pin (`powerPins()`), that pin was an OUTPUT
sitting LOW from the moment `powerPins()` ran, so the scan searched a bus that was actively held
low and found nothing. The old per-sensor code happened to get this right by calling
`Sensor_Float::setup()` first, as every other sensor in the library does.

That particular trap is now closed three times over - `powerPins()` on a 1-Wire sensor reaches the
BUS, `System_Frugal::setup()` powers every bus before any module's `setup()`, and
`System_OneWire::initialize()` powers its own rail - but the ordering in `setup()` is kept, since
it is also what reads a stored binding from the filesystem before the scan uses it.

On its own that would have been a slow first reading rather than a dead sensor, except that the
count was latched: `initialize()` is `if (!initialized)`, and `getDeviceCount()` only returns the
number `begin()` cached, so nothing ever walked the bus a second time. The old code called
`getTempCByIndex()`, which re-searches on every read, and so recovered by accident. `scan()` now
calls `begin()` (the thing that actually searches) and `resolveUnbound()` calls `rescanIfEmpty()`
before trying to match, so a bus that has never found anything is re-walked once per read cycle -
which also picks up a probe plugged in after boot. `Sensor_DS18B20::readFloat()` latches its
`resolved` flag only once it is bound, for the same reason.

**Setup cost, which every deep-sleep wake pays.** `begin()` is ~90 ms — a 50 ms settle plus an
enumeration, retried up to three times only if nothing is found — and `getDeviceCount()` is free,
returning the count `begin()` cached. Sharing the bus means that is paid once rather than per
sensor, and the old per-sensor dummy `requestTemperatures()` in `setup()` is gone, so a
three-probe bus went from roughly 2.5 s of every wake to about 110 ms. (Those are
DallasTemperature figures. OneWireNg's search has no settle delay, so a scan is just the
enumeration, and re-scanning an empty bus is one reset with no presence pulse - about 1 ms.)

**That dummy conversion was not redundant, and dropping it cost a reading.** Its comment said it
was there "to reset OneWire which seems to fail otherwise", and the reasoning for removing it was
that the first real read converts anyway - true, and beside the point: what it was doing was
throwing the FIRST conversion away, and the first conversion after power reaches a probe regularly
fails. Without it the first reading of every boot came back -127 (`DEVICE_DISCONNECTED_C`) and
every one after it was correct. `System_OneWire::tempC()` now retries a disconnected answer once
with a **fresh conversion** rather than a fresh read of the same scratchpad. That costs nothing on
a bus that is answering, rather than 750 ms of every boot and every deep-sleep wake, and it also
covers a probe that recovers later in the life of the node rather than only at setup. 85.00 (the scratchpad's power-on content -
no conversion finished before the read) is retried the same way, with the fixed 750 ms wait rather
than polling the bus: the first hardware run (supermini, 2026-10-27) read 85.00 twice after boot.

Note this is the second time a "looks redundant, was clearly added empirically" line in this file
turned out to be load-bearing - the SHT's settle time was the first. Both were about a part not
being ready as soon as the code was.

**When there is no probe, the node says why.** `Sensor_DS18B20::diagnose()` → `System_OneWire::diagnose()`
runs once per boot/wake per bus, when a sensor finds the bus empty or its bound probe stops answering,
and prints one verdict line regardless of debug flags (raw checks under `SYSTEM_ONEWIRE_DEBUG`).

The core check is `classifyLine()`: read the data pin under the chip's own weak pull-up, then its weak
pull-down. High both times = an external pull-up is there; follows them = **floating, no pull-up**;
low both times = something holds it down. This matters more than it looks: a line with no pull-up
is a capacitor, so a reset drives it low, it STAYS low, and the sample after the reset reads as a
presence pulse. On 2026-10-27 that cost a long session - two boards, three probes and a rollback to
the old OneWire library - blaming a probe for "latching the line low" when the pull-up was not
reaching the pin. `presence=1` means nothing until the line has been shown to be pulled up.

With a switched rail (`SENSOR_DS18B20_POWER3v3_PIN`, handed to the bus by `powerPins()`) it also
checks the rail pin reads back HIGH (a short or reversed probe drags it down), that the pull-up is on
that rail (with the rail LOW a 4.7k to it beats the internal pull-up), and judges the line after
power-cycling the probe, so a probe that latched low is told apart from a short. On plain 3V3 none of
that is possible and a held-low line gets a verdict saying so. Software cannot see past the pull-up,
so "no probe answers a reset" with a good pull-up means probe GND, data wire or the probe itself.

**`validate()` does not reject 0.0 °C.** It used to, presumably to catch a startup artifact. That
was survivable while a rejected reading was silently dropped, but once invalid readings began
being published it meant a probe at freezing reported "no reading" and any wired
`Control_Hysteresis` held. The disconnected sentinel (`SYSTEM_ONEWIRE_DISCONNECTED_C`, -127 — the same
value OSPIT uses) and the 85 °C power-on value are still rejected.

### Modbus over RS485 (`system/modbus.h`)

Two plain classes — not `System_Base` subclasses — split the same way `System_I2C` is split
from the `TwoWire` bus it is handed:

| Class | Represents | Owns |
|-------|-----------|------|
| `System_RS485` | One physical connection: a UART plus its half-duplex transceiver | rx/tx pins, DE/RE pins, baud, and the single `ModbusMaster` |
| `System_Modbus` | One addressed slave on that bus | slave id, `connected` flag, retry backoff |

RS485 is multi-drop, so several `System_Modbus` (different slave ids) share one
`System_RS485`. The slave id is re-bound before each transaction, which is cheap —
`ModbusMaster::begin()` only sets `_u8MBSlave`/`_serial` and leaves the callbacks alone.
Keeping one `ModbusMaster` per bus rather than per device also saves RAM: each instance
carries two `uint16_t[64]` buffers, 256 bytes.

A sensor holds its `System_Modbus` **by value** and builds it from `(slave_id, bus)` in its
constructor — compare `Sensor_ms5803`'s `System_I2C interface;`. `System_RS485::initialize()`
is idempotent, so every device on the bus can safely call it from its own `setup()`.

`System_RS485` is a `System_Interface`, so `SYSTEM_RS485_POWER3v3_PIN`/`_POWER0_PIN` — or a
`powerPins()` call on any sensor on the bus — switch the transceiver and the probes together. That
is the right shape for RS485 in practice: a probe is normally fed from the same pair of wires that
carry the data, so there is one rail per bus rather than one per slave. A board that really does
switch each probe separately should leave those flags undefined; its sensors' `powerPins()` would
then still reach the bus, so it wants its own per-device pin handling instead.

Enabled by `SYSTEM_MODBUS_WANT`, which `_settings.h` derives from any sensor that needs it
(currently `SENSOR_ULTRASONIC_SLAVE_ID`). Bus flags: `SYSTEM_RS485_RX_PIN` and
`SYSTEM_RS485_TX_PIN` (both required — `#error` otherwise), `SYSTEM_RS485_DE_PIN` (0xFF =
transceiver auto-switches direction), `SYSTEM_RS485_RE_PIN` (0xFF = tied to DE),
`SYSTEM_RS485_BAUD` (9600), `SYSTEM_MODBUS_RETRY_CYCLES` (10), `SYSTEM_MODBUS_DEBUG`.

**`System_RS485::scan(slave_id)`** prints everything a slave will say about itself - the two
identification functions, holding registers 0x00-0x3F, 0x100-0x107, 0x200-0x207, 0x7D0-0x7D7 and
input registers 0x00-0x1F, each as a value, an exception or silence - for fingerprinting an
unlabelled probe. It sends its own frames (CRC and all) rather than using ModbusMaster, whose fixed
2 s timeout would make a sweep of mostly-silent registers take minutes:
`SYSTEM_MODBUS_SCAN_TIMEOUT_MS` (200) per request, `SYSTEM_MODBUS_SCAN_GAP_MS` (100) between them.
Blocking, ~15-25 s - call it once from `setup()` after `frugal_iot.setup()`, never from `loop()`.
`System_Modbus::scan()` and `Sensor_SoilModbus::scan()` pass on their own slave id, so a sketch
can say `soil->scan()`; scanning a probe still at the factory id needs the bus form,
`rs485->scan(1)`. Exceptions print with their meaning (`exception 2 (illegal address)`), and the
identification lines say `not supported` rather than dumping an exception frame.

**Reading other people's mbpoll notes.** mbpoll numbers registers from 1 unless given `-0`, so
`-r 0x7D1` is protocol address 0x07D0 and `-r 0x1`/`-r 0x2` are 0x0000/0x0001 - check before
concluding a probe uses a different register. A friend's "Slice tex" probe (2026-12-02) turned out
to match OSPIT's: moisture first, address at 0x07D0, baud code at 0x07D1 (writing 2 moved it from
4800 to 9600). It shipped at **4800 baud**, which `SYSTEM_RS485_BAUD` (9600) will not hear - such a
probe has to be switched to 9600 with mbpoll first, or the bus built at 4800.

**Timing.** `ModbusMaster::ku16MBResponseTimeout` is `static const uint16_t = 2000` —
compile-time, no setter — so a slave that does not answer blocks `loop()` for a full 2 s.
Fine for a device that is really there (the watchdog is 180 s), but it would be paid every
cycle for one that is absent. `System_Modbus` therefore tracks `connected`: after a failure
it skips the next `SYSTEM_MODBUS_RETRY_CYCLES` read attempts outright, then tries once more.
A device powered up later is picked up automatically, at one 2 s stall per 10 cycles rather
than one per cycle.

### Sensor_Ultrasonic, Sensor_UltrasonicModbus, Sensor_HCSR04 and Sensor_A01NYUB

`Sensor_Ultrasonic` (`sensor/ultrasonic.h`) is the shared base, a `Sensor_Sampled`: one output in whole
mm, published as `offset + raw * scale`, with `offset`/`scale` persisted and settable over MQTT.
The subclasses only supply `readRaw()` — one distance in whole mm, range-checked, or false. Until 2026-09-28
the Modbus class was itself called `Sensor_Ultrasonic`; its build flags kept their
`SENSOR_ULTRASONIC_` names. `SENSOR_ULTRASONIC_DEBUG` covers the base (and the Modbus class);
`SENSOR_HCSR04_DEBUG` and `SENSOR_A01NYUB_DEBUG` turn it on as well.

`SENSOR_ULTRASONIC_POWER3v3_PIN`/`_POWER0_PIN` (default `PIN_NONE`, in `ultrasonic.h`) are shared
by all three; the sketch passes them to `powerPins()`, which on the Modbus class reaches the RS485
bus. A GPIO can power an A01NYUB or HC-SR04P directly, not a 5 V HC-SR04.

#### Sensor_UltrasonicModbus

Reads one Modbus holding register from an ultrasonic distance module over RS485. Enabled by
defining `SENSOR_ULTRASONIC_SLAVE_ID` (the module's Modbus address, usually 1) — that also
turns on `SYSTEM_MODBUS_WANT`. Without it the sensor, both bus classes and `ModbusMaster`
contribute no symbols to the firmware.

```ini
; platformio.ini
build_flags =
    -D SYSTEM_RS485_RX_PIN=16
    -D SYSTEM_RS485_TX_PIN=17
    ;-D SYSTEM_RS485_DE_PIN=26   ; omit if the transceiver auto-switches direction
    ;-D SYSTEM_RS485_RE_PIN=25   ; omit if RE is tied to DE
    -D SENSOR_ULTRASONIC_SLAVE_ID=1
    ;-D SENSOR_ULTRASONIC_REGISTER=0x0101 -D SENSOR_ULTRASONIC_DEBUG
```

```cpp
// One bus object per transceiver, shared by every Modbus device on it
System_RS485* rs485 = new System_RS485(&Serial2);

// Raw distance to the surface, in mm:
frugal_iot.sensors->add(new Sensor_UltrasonicModbus("ultrasonic", "Distance", 7500, "blue", true, rs485));

// Depth of water instead, for a sensor mounted 2000mm above the tank floor:
frugal_iot.sensors->add(new Sensor_UltrasonicModbus("depth", "Depth", 2000, "blue", true, rs485, 2000.0, -1.0));
```

The published value is `offset + raw * scale`, where `raw` is the register value in mm.
`offset` and `scale` are persisted to LittleFS and settable over MQTT; `offset` is also
editable in the captive portal (`scale` is not — `addNumber` emits `step=1`, so a
fractional scale cannot be typed in). A failed read makes `readRaw()` return false, so with no
good reading the cycle publishes `nan`.

The `HardwareSerial*` is a constructor argument rather than a `#define` because it is a
C++ object, not a number — and note that ESP32-C3/S2 have no `Serial2`.

#### Sensor_HCSR04

The common HC-SR04 module: a 10 µs pulse on TRIG, then the time ECHO is held high is the round
trip, so `mm = µs * speed_of_sound / 2000`. Freestanding — `robtillaart/SRF05` supports the part
but was rejected: a timed-out ping returns 0 and its average/median modes fold those zeros in, its
`pulseIn` timeout is fixed at 200 ms, its default 1 ms sample interval is far under the module's
60 ms, and an echo pin of 0 means "single-pin mode", so GPIO0 cannot be ECHO.

Each read pings `SENSOR_HCSR04_INTERVAL_MS` (60) apart, each waiting at most
`SENSOR_HCSR04_TIMEOUT_US` (30000, about 5 m), drops the timeouts and anything outside
`SENSOR_HCSR04_MIN_MM`..`_MAX_MM` (20..4000), and stops at `SENSOR_HCSR04_SAMPLES` good echoes or
`SENSOR_HCSR04_MAX_PINGS` pings, then takes the median - all through `Sensor_Sampled`, with
`readRaw()` being one ping converted to whole mm at the current speed of sound. None good → `nan`.
The blocking is up to `MAX_PINGS` × (`INTERVAL_MS` + `TIMEOUT_US`), so keep `MAX_PINGS` modest on a
node that does anything else. The first SR04M-2
tried (2026-11-02) echoed only 0-1 pings in 5, hence the retries; the debug output lists every
ping's µs so a miss rate can be seen.

**An SR04M-2 at 5 V may miss triggers from a 3.3 V pin**: it is an STM8, whose V<sub>IH</sub> is
0.7 × V<sub>DD</sub> = 3.5 V. Not yet confirmed as the cause of those missed echoes; running it from 3V3
should tell.

**`ping()` is hand-timed, not `pulseIn`**, so that under `SENSOR_HCSR04_DEBUG` each ping shows µs
(prefixed `r` if out of range), `0` (fired, no echo), `-` (never fired - ECHO did not rise) or `b`
(ECHO still high, not triggered). At 3V3 an SR04M-2 showed mostly `-` (2026-11-13). Mitra's local
`SAMPLES`/`MAX_PINGS` (10/1000) are why `maxReads` is a `uint16_t`.

**A wall beside a single-transducer face gives a fixed false reading** (SR04M-2, bench, 2026-11):
inside a cap or the top of a 100 mm pipe it read 230-280 mm whatever the distance - the walls are
still ringing when the module starts listening at the end of its blind zone, and it stops timing
there, so no software filter can help. Face just above the pipe, or the top 100 mm lined with
something soft, fixed it. Written up as EXPERIMENTAL in `examples/ultrasonic/README.md` and
`hcsr04.h`.

Speed of sound is `331.3 + 0.606 * T` m/s — 0.17 %/°C — from a wireable `temperature` `IN`
(`<id>/temperature`), handled the same way as `Sensor_DissolvedOxygen`'s: set up before
`readConfigFromFS`, dispatched outside the `module() == id` test. It holds
`SENSOR_HCSR04_DEFAULT_TEMPERATURE` (20) until wired, and falls back to it if the wired sensor
publishes `nan`. Nothing wires it by default - `hcsr04->wireFrom(ds18b20)` in the sketch (as `examples/ultrasonic`
does when `SENSOR_DS18B20_PIN` is set), or the UX.

**Also the AJ-SR04M and SR04M-2** (waterproof, probe on a cable), in the as-shipped trigger/echo
mode (R19 empty). With 120k on R19 they send the A01NYUB's frame instead - use `Sensor_A01NYUB`. It differs in having a ~20-25 cm blind zone
(one transducer), ~4.5 m range and a 3.0-5.5 V supply, so wants `SENSOR_HCSR04_MIN_MM=200` and
`_MAX_MM=4500`, and possibly `SENSOR_HCSR04_TRIGGER_US=20` (default 10) or `_INTERVAL_MS=100`.
The comparison table and R19 modes are at the top of `sensor/hcsr04.h` - from vendor listings,
not yet checked on hardware. The limits are build flags, so apply to every instance on a node.

Pins are constructor arguments; `examples/ultrasonic` passes its own `SENSOR_ULTRASONIC_TRIG_PIN` and
`SENSOR_ULTRASONIC_ECHO_PIN`, which it uses for all three drivers (see that example's README for wiring). **ECHO is 5 V on a standard HC-SR04** — a 1k/2k divider to the ESP pin.
The HC-SR04P runs at 3.3 V and needs none.

```cpp
Sensor_HCSR04* us = new Sensor_HCSR04("hcsr04", "Distance", SENSOR_ULTRASONIC_TRIG_PIN, SENSOR_ULTRASONIC_ECHO_PIN);
frugal_iot.sensors->add(us);
us->wireFrom(sht->temperature); // optional - temperature is its defaultInput()
```

`sensor/hcsr04.h` keeps `#ifndef` fallbacks for `DEFAULT_hcsr04_hcsr04_color`/`_max`, which
`defaults.h` now defines anyway.

#### Sensor_A01NYUB

DFRobot's A01NYUB (SEN0313): waterproof, 28 cm - 7.5 m, 3.3-5 V, and it reports over a UART
rather than by timing a pulse. It sends `0xFF H L SUM` continuously at 9600 8N1, where
`mm = H*256 + L` and `SUM = (0xFF+H+L) & 0xFF`. `L` can itself be `0xFF`, so `readRaw()` slides a
four-byte window and accepts only a window whose checksum matches. Each read discards the buffer
(stale for any cycle over a few hundred ms - the `Sensor_GPS` approach), then returns the first good
frame, or false after `SENSOR_A01NYUB_TIMEOUT_MS` (1000) or outside `SENSOR_A01NYUB_MIN_MM`..`_MAX_MM`
(280..7500). Freestanding.

The module's yellow **RX wire selects the mode, it is not a data input**: floating or high gives
the filtered "processed" value (a frame every 150-300 ms), low gives the unfiltered real-time one.
Leave it unconnected. So the class takes one pin, the ESP RX, and starts the UART with TX `-1` -
`HardwareSerial::begin()` substitutes the UART's default pins only when both are negative, so no
TX pin is claimed. No median by default and no temperature input, unlike `Sensor_HCSR04`: the module filters
in processed mode, and is understood to compensate for temperature itself (not yet confirmed).

The A02YYUW (3 cm - 4.5 m) uses the same frame and should work with
`SENSOR_A01NYUB_MIN_MM=30 _MAX_MM=4500`, and so does an AJ-SR04M / SR04M-2 with 120k on R19
(`_MIN_MM=200 _MAX_MM=4500`; ESPHome's `jsn_sr04t` parses the same frame). Not ESP8266: UART0 is the console and `Serial1` cannot
receive. ESP32-C3/S2 have no `Serial2`, so use `Serial1` there.

```cpp
frugal_iot.sensors->add(new Sensor_A01NYUB("a01nyub", "Distance", &Serial1, SENSOR_ULTRASONIC_ECHO_PIN));
// Depth of water, sensor 2000mm above the tank floor:
//  new Sensor_A01NYUB("a01nyub", "Depth", &Serial1, SENSOR_ULTRASONIC_ECHO_PIN,
//    2000, DEFAULT_a01nyub_a01nyub_color, true, 2000.0, -1.0);
```

Like `hcsr04`, `a01nyub` is not in `modules.yaml` yet, so `sensor/a01nyub.h` has `#ifndef`
fallbacks for `DEFAULT_a01nyub_a01nyub_color`/`_max`.

**To add another Modbus sensor**: subclass `Sensor_Float` (or whichever base fits), give it a
`System_Modbus` member built from `(slave_id, bus)`, call `modbus.initialize()` in `setup()`,
and make `readFloat()` a `modbus.readRegister(reg, &raw)` call (or, on a `Sensor_Sampled`, `readRaw()`). Then add its enabling flag to
the `SYSTEM_MODBUS_WANT` derivation in `_settings.h`.

### Sensor_PM, Sensor_SDS011, Sensor_HM3301 — sensors that hold the node awake

Laser particulate sensors, split 2026-11-06 into a base class and one subclass per part, all
**untested on hardware** at the time of writing:

| Class | File | Publishes | Talks over | Sleeps? |
|---|---|---|---|---|
| `Sensor_PM` | `sensor/pm.h` | (base class - the measurement cycle) | | |
| `Sensor_SDS011` | `sensor/sds011.h` | `sds011/pm25`, `sds011/pm10` | UART, 9600 baud. ESP32 only | yes, by command |
| `Sensor_HM3301` | `sensor/hm3301.h` | `hm3301/pm1`, `hm3301/pm25`, `hm3301/pm10` | I2C, 0x40 | no - the fan always runs |

The SDS011 was written from Nova's "Laser Dust Sensor Control Protocol V1.3". sensor.community's
airRohr firmware (`opendata-stuttgart/sensors-software`) drives the same part but is **GPL-3**, so
nothing was taken from it except its timing, which keeps readings comparable with theirs. The
HM3301 was written from Seeed's MIT library (`Seeed-Studio/Seeed_PM2_5_sensor_HM3301`) and wiki.

**They are the sensors that need time, so they do not read in `periodically()`.** The fan has to
run a warm-up before a reading means anything (SDS011 15 s as airRohr, Nova suggest 30; HM3301 30 s,
Seeed's figure), and samples come about one a second. Blocking that long would stall the whole
loop, so `Sensor_PM` is a small state machine instead:

| Where | Does |
|---|---|
| `periodically()` | `wake()`s the module and starts WARMING, or goes straight to READING if it is already `running` |
| `loop()` | calls the subclass's `readSample()` every pass in every state (the SDS011's UART would overflow during a warm-up otherwise); adds samples up only while READING; moves the state on by `millis()` |
| end of READING | `readValidateConvertSet()` - per channel, the mean of the samples dropping the max and min when there are 3+, `nan` if none - then `sleep()`s the module |
| `okToSleep()` | `state == IDLE` - so under `Power_Deep` the node stays awake for warm-up + reading whatever `wake_ms` says |

A subclass supplies `wakeModule()`, `sleepModule()` (returning false if it cannot sleep, which
leaves `running` true), `readSample(v)` (tenths of µg/m³ in `v[PM1]`, `v[PM25]`, `v[PM10]`), and
`reportNoData()`, and sets whichever of `pm1`/`pm25`/`pm10` it measures - a null one is skipped
throughout. The warm-up and reading times are constructor arguments, from each subclass's own
`SENSOR_<part>_WARMUP_MS`/`_READING_MS`.

**`running` is what makes the two parts differ in practice.** The SDS011 is slept at the end of
every measurement, so `running` starts false on every boot and every wake has a warm-up (~20 s
awake). The HM3301 cannot sleep, so its fan runs straight through the ESP's deep sleep;
`Sensor_HM3301::setup()` sets `running = System_Power::wokeFromDeepSleep()`, and only a power-on gets a warm-up -
after that each wake is ~5 s. That depends on the HM3301's power NOT being switched, which is why it
must not be given `powerPins()` (on an I2C sensor those switch the whole bus).

`millis()` is right for the phases: it is sub-cycle timing, and a deep-sleep wake should restart the
measurement anyway. A cycle shorter than WARMUP+READING leaves the module running rather than
waking it again moments after it slept (airRohr does the same); `prepare()` still sleeps it if the
node does. The HM3301 is polled, so its `readSample()` paces itself at `SENSOR_HM3301_SAMPLE_MS`
and only reads while READING; the SDS011's streams, so it drains whatever has arrived.

SDS011 specifics: on a **power-on only** (`!System_Power::wokeFromDeepSleep()`), `setup()` also sets active reporting
(`02`) and continuous working (`08`), because the module keeps both in its own flash and another
firmware may have changed them. Not on every wake, as each is a flash write in the module. It
deliberately sends the wake command raw there rather than through `wake()`, which would set
`running` and skip the first warm-up. ESP32 only - the class compiles to nothing elsewhere, like
`soilmodbus.h`.

HM3301 specifics: `setup()` writes `0x88` (select I2C) on every boot, as it is harmless when already
selected. It reads 29 bytes and publishes the "atmospheric environment" values (bytes 10-15), not
the CF=1 "standard" ones. Its checksum passes on an all-zero block, so that is rejected separately.

The `examples/particulates` sketch has four envs - `xiao_esp32c3-` and `nodemcu-32s-` each with
`sds011` and `hm3301` - choosing the sensor by `SENSOR_SDS011_WANT` / `SENSOR_HM3301_WANT`, the
`_sds011` ones `custom_arduino_default`. The XIAO ESP32C3 was the first board of its kind, added to
the board tables in `generate_platform_h.py` and `arduino_compile.bash` (same macro
`ARDUINO_XIAO_ESP32C3` both sides, no `LED_BUILTIN`). The envs are written out in full; they
could now use `extends`, which `generate_platform_h.py` and `arduino_compile.bash` follow since
2026-11-15 (`[env:c3_pico_no_battery]` in `sht` is the case: it inherits `c3_pico`'s board, and
its Arduino board and label with it, and comes out as a second env on the C3 Pico).

Since 2026-12-13 the generator walks `extends` exactly as PlatformIO's `ProjectConfig.walk_options`
does (`walk_sections()`): a parent may be any section, not only an `[env:]`, and with
`extends = a, b` it is **b**, the last named, that wins. Before that it followed `env:` parents only,
so an env taking `build_unflags` from a plain section kept the unflagged defines in `platform.h`.
Every example's `platformio.ini` uses the pattern (since 2026-12-14): `[esp32]` (platform,
min_spiffs), `[esp8266]` (platform, `build_unflags_esp8266`) and `[lora]` (platform,
`build_unflags_loramesher`) sections that each board's env extends, each placed directly above its
own boards so the inherited lines are on screen while reading them; `sht` also has
`s2_mini_4x`/`d1_mini_4x` extending their siblings. `network` is the exception - all its boards are
LoRa, so its `[env]` base already plays that part. A new env should extend its family rather than
repeat these lines. `extends` replaces a key and never appends, so an env that sets
`build_flags` still starts them with `${common.build_flags}`; the saving is the per-family lines,
not the flags.

```cpp
frugal_iot.sensors->add(new Sensor_SDS011("PM", &Serial1, SENSOR_SDS011_RX_PIN, SENSOR_SDS011_TX_PIN));
frugal_iot.sensors->add(new Sensor_HM3301("PM"));  // address, wire, retain all defaulted
```

`sds011` and `hm3301` are in the server's `modules.yaml`, but `defaults.h` has not been regenerated
since, so both headers still have `#ifndef` fallbacks for their `DEFAULT_*` macros.

**Adding another PM sensor** (Plantower PMS5003/7003, Sensirion SPS30...): subclass `Sensor_PM`,
supply the four methods, and set `running` in `setup()` if the module can be running at boot.

### Sensor_SoilModbus

Soil moisture and temperature from an RS485/Modbus probe, one instance per probe. Ported from
OSPIT's `modbr.lua`, which is the authority on the register layout: function `0x03`, two
consecutive holding registers from `0x0000`, moisture first then temperature, **both scaled by
ten, and temperature signed two's complement**. Without that sign handling a probe below freezing
reads as about +6500 °C. The decode is checked against the Lua on the host, including the
boundary at 0xFFFF (-0.1 °C) and both ends of the datasheet range.

```cpp
System_RS485* rs485 = new System_RS485(&Serial2);   // one transceiver, shared
frugal_iot.sensors->add(new Sensor_SoilModbus("soilmodbus1", "Sector 1", 2, Sensor_SoilModbus::MOISTURE_FIRST, rs485, true));
frugal_iot.sensors->add(new Sensor_SoilModbus("soilmodbus2", "Sector 2", 3, Sensor_SoilModbus::TEMP_FIRST, rs485, true));
```

**Slave ids are constructor arguments, not a build flag.** `Sensor_UltrasonicModbus` is enabled by
`SENSOR_ULTRASONIC_SLAVE_ID` because a node has one of those; an irrigation node has one probe per
sector on the same multi-drop bus, so `SENSOR_SOILMODBUS_WANT` turns the class on and each
instance carries its own id.

**A probe that does not answer publishes `nan` on both outputs** rather than leaving stale
readings standing - see "Invalid readings" above. That is the same signal OSPIT carries as `-127`,
and it is what lets an irrigation control skip a sector whose probe is missing by asking
`isValid()` instead of comparing against a magic number. The bus's retry backoff means an absent
probe costs one 2 s stall per `SYSTEM_MODBUS_RETRY_CYCLES` cycles rather than one every cycle.

**`System_Modbus::readRegisters(reg, count, out)`** was added for this: `readRegister` reads one,
and reading moisture and temperature as two transactions would double the bus time and could pair
a value from one moment with a value from another.

`SENSOR_SOILMODBUS_REGISTER` (default `0x0000`) moves the pair, since DFRobot's soil range varies
by part - some add conductivity and pH.

**The register order is a required constructor argument, `MOISTURE_FIRST` or `TEMP_FIRST`.** The
first probe tried on hardware (fiot02, 2026-11-28, a cheap unlabelled one - likely what most users
buy) put temperature first: raw `293,34` in air was 29.3 °C beside an SHT at 30.6 °C and 3.4 %
moisture, and in warm water the moisture landed in the temperature slot and failed `validate()`.
OSPIT's probes put moisture first. It has no default, and the old five-argument constructor is
`= delete`d with a comment saying what to add, because:

- **The numbers cannot tell you.** Moisture is 0..1000 raw, temperature -400..850, so almost every
  reading fits either. Only a negative (temperature) or >850 (moisture) is decisive, and ordinary
  soil gives neither. Comparing with another thermometer works on a bench and silently swaps the
  values in a field where soil and air differ.
- **The probe cannot be asked.** `System_RS485::scan()` (added for this) on that probe:
  "illegal function" to 0x2B Read Device Identification, to 0x11 Report Server ID and to every
  input register (function 0x04), only 0x0000/0x0001 non-zero among holding registers 0x00-0x0F,
  and a fixed-looking 0x1100, 0x1200, 0x1400, 0x3700, 0x3800, 0x3900 at 0x0010-0x0015. Nothing to
  recognise a model by.

It was briefly a build flag, `SENSOR_SOILMODBUS_TEMP_FIRST`; per probe is better as one bus can
carry both kinds. Water tells them apart: the register that heads towards 1000 is moisture.

**Its address register is 0x0030, not 0x07D0 - and `provision()` finds which.** A manual for the
cheap probe (section 8.1) gave 0x0030 = address (1-253), 0x0031 = baud; a scan of 0x00-0x3F on
2026-12-02 confirmed 0x0030 = 1 and 0x0031 = 0x9600 (baud as hex digits). 0x07D0
(`SENSOR_SOILMODBUS_IDREGISTER`, OSPIT's) answers "illegal address". Unlike the register order
this is detectable: a probe at the factory id has its address register reading back the factory
id, so `findIdRegister()` tries 0x07D0 then `SENSOR_SOILMODBUS_IDREGISTER_ALT` (0x0030), and
falls back to 0x07D0 if neither reads back (in case OSPIT's is write-only). An earlier scan only
reached 0x1F, which is why this probe was briefly documented as unprovisionable. `provision()`
also waits `SYSTEM_MODBUS_SCAN_GAP_MS` between its transactions - without that this probe would
drop the write - and then reads at the new id, which is the real test of success. The write's own
result is not: this probe switches id at once and acknowledges from the NEW id, so ModbusMaster
reports 0xE0 (invalid slave id) for a write that worked. On success it also clears the sensor's
retry backoff, so the probe is read next cycle rather than ten cycles later.

**Its manual** (Mitra has it: "Multi-function Soil Sensor Four-pin Probe RS485") is for the
8-value NPK family; this probe answers only the first two. It confirms temperature first, the
address at 0x0030 (1-253), the baud at 0x0031 as the first four digits in hex (4800 = 0x4800,
9600 = 0x9600, 19200 = 0x1920, 57600 = 0x5760, 115200 = 0x1152), and a **broadcast address of
0xFE**, not 0. No factory-reset procedure.

**Baud rescue - `fixBaud()` - confirmed on hardware 2026-12-02.** When `provision()` finds
nothing at the factory id at 9600, it tries `SENSOR_SOILMODBUS_SLOW_BAUD` (4800); if a probe
answers, it reads the candidate baud registers and writes 9600 only to the one that reads back
4800 in its own encoding (`{0x07D1, 1, 2}` OSPIT/Slicetex code - 1 = 4800 is ASSUMED;
`{0x0031, 0x4800, 0x9600}` this probe), then checks at 9600 before going on to the address. Run
end to end: probe at id 1/4800 -> 9600 -> id 2 -> reading, all in one autoProvision() call.

**The dead time after a reply scales badly with baud - `SENSOR_SOILMODBUS_GAP_MS` (1000).** This
probe ignores any request arriving too soon after its own reply: ~15 ms at 9600, but more than
100 ms at 4800. With 100 ms gaps every second request at 4800 was ignored, which for four rounds
of diagnostics looked exactly like "this probe ignores writes at 4800" - no-op writes, real
writes, function 0x10 (that one got exception 3) - and nearly ended in giving up on the probe.
What gave it away was that every request that worked had followed a long silence. So
`provision()` and `fixBaud()` wait a full second before each request; they only run while a
probe is being fitted. `scan()` still uses `SYSTEM_MODBUS_SCAN_GAP_MS` (100), fine at 9600 but
NOT enough to scan a 4800 bus. Unexplained (seen once): the first ordinary read ~10 s after a
successful provision got no reply, costing one 10-cycle backoff; the next read was fine.

**Its firmware is sloppy, which `scan()` allows for.** It ignores a request sent within ~15 ms of
its last reply (`SYSTEM_MODBUS_SCAN_GAP_MS` is 100), and its exception replies put the last byte
of the *request's* CRC, with the top bit set, where the function code belongs - `scan()` reports
any well-formed exception and flags the function byte as malformed. ModbusMaster would call such a
reply an invalid function (0xE1); in normal reads it does not matter, as only an exception carries
it and reads are a cycle apart.

**`no reply` versus `not asked`.** `System_Modbus::readRegisters()` returns false both when the
read failed and on the `SYSTEM_MODBUS_RETRY_CYCLES` cycles it skips afterwards, and the debug line
used to say `no reply` for both - so one failed read at boot (the probe still starting up after
the rail came on) looked like nine more. `retry_countdown` is public so the sensor can tell them
apart: a read that was really tried has just reset it to the full count.

## Available Actuators

| Class | File | Notes |
|-------|------|-------|
| `Actuator_LEDBuiltin` | actuator/ledbuiltin | Built-in LED; added automatically on supported boards |
| `Actuator_Digital` | actuator/digital | Any digital output (relay, LED) |
| `Actuator_Digital_Expander` | actuator/digital_expander | `Actuator_Digital` on one pin of a TCA9534 I2C expander - see below |
| `Actuator_OLED` | actuator/oled | SSD1306 or SSD1327 OLED; added automatically on supported boards. See "Two OLED chips" below |
| `Actuator_LCD` | actuator/lcd | HD44780 LCD via I2C backpack; requires `ACTUATOR_LCD_WANT` |
| `Actuator_Analog` | actuator/analog | A voltage out — DAC where the chip has one, PWM where it does not |

### Actuator_Digital_Expander — a digital output on an I2C expander

```cpp
frugal_iot.actuators->add(new Actuator_Digital_Expander("valve1", "Valve 1", 0x20, 0, DEFAULT_valve_on_color));
// (id, name, address, expander pin 0-7, color, invert = false, wire = &I2C_WIRE)
```

A subclass of `Actuator_Digital`, not a second constructor on it. `Actuator_Digital`'s lifecycle
calls four hooks - `beginOutput()`, `writeOutput(on)`, `holdOutput()`, `releaseOutput()` - which
are the GPIO calls (`pinMode`, `digitalWrite`, `gpio_hold_*`) on the base and expander writes here;
the order of the steps in `setup()`/`prepare()`/`recover()` stays in one place.

The chip is `System_TCA9534` (`system/tca9534.h`) - also the PCA9534, TCA/PCA9554 and TCA6408,
which share its four registers. It is **one object per chip**, from
`System_TCA9534::forAddress(addr, wire)`, because every output on the chip writes the same output
register; it keeps a shadow of that register so each actuator changes only its own bit.

**Cold boot vs. warm.** At power-on the output register reads 0xFF and every pin is an input, so
reading it back and then making the pin an output would turn every relay on for a moment.
`configureOutput()` checks the configuration register first: a pin still configured as an input
means the chip has been power-cycled, and gets OFF before it becomes an output; a pin already an
output means the chip kept its state (warm reboot, deep sleep) and is left alone.

**Sleep.** There is no `gpio_hold` - the chip holds the output itself, through light or deep sleep,
**as long as the chip stays powered**. Its I2C pull-ups may be on a switched rail; the chip must not
be. `preserveDuringSleep(false)` has nothing to release. `invert` is applied only where the bit is
written, so "on" means on in the input, the portal, MQTT and the restored config.

### Actuator_Analog — a value out as a voltage

Set it volts and it produces them, on whatever the chip has. **The choice is automatic**, so one
sketch compiles for all of them and asks for the same voltage on each:

| Chip | Path | Resolution | Pins |
|---|---|---|---|
| ESP32, ESP32-S2 | built-in DAC | 8 bit, ~13 mV at 3.3 V | fixed: 25/26, or 17/18 on S2 |
| ESP32-C3, -S3 | PWM via `ledc` | `ACTUATOR_ANALOG_PWM_BITS` (10) | any |
| ESP8266 | PWM via `analogWrite` | as above | any |

`SOC_DAC_SUPPORTED` is the test — 1 on ESP32 and S2, undefined on C3 and S3.
`ACTUATOR_ANALOG_FORCE_PWM` overrides it, which is needed for two real cases: the DAC pins are
fixed, so any other pin on an ESP32 must use PWM; and PWM gives finer resolution than 8 bits.

> **The PWM path is not a voltage without an RC filter.** It is a square wave whose *average* is
> the value you asked for and whose instantaneous value is either 0 or Vdd — never the number set.

A resistor in series with the pin, a capacitor to ground, output across the capacitor. Worst-case
ripple (at 50% duty) is `Vdd / (4·f·R·C)`, so for under one step `R·C ≥ (steps−1)/(4·f)`, and
settling takes about `R·C · bits · 0.7`. Values rather than a formula, at the default 20 kHz and
10 bits (one step = 3.2 mV):

| f | R | C | ripple | settles | output impedance |
|---|---|---|---|---|---|
| 20 kHz | 10 k | 1 µF | 4.1 mV | 70 ms | 10 k |
| 20 kHz | 4.7 k | 2.2 µF | 4.0 mV | 72 ms | 4.7 k |
| 78 kHz | 10 k | 220 nF | 4.8 mV | 15 ms | 10 k |
| 78 kHz | 1 k | 2.2 µF | 4.8 mV | 15 ms | 1 k |

Every extra bit costs **four times** the RC, so four times the settling: 8-bit at 20 kHz needs
only 10 k + 330 nF, 12-bit needs 10 k + 5.6 µF and takes 0.4 s to settle.

**Watch the output impedance** — this is what catches people. R is in series with the load, so
current it draws is error: 10 k drawing 100 µA is a **whole volt** out. Fine into an op-amp or
comparator drawing nanoamps; hopeless into anything that loads it, and no amount of filtering
helps. Use the low-R/high-C pairing, or buffer with an op-amp follower. Ceramic (X7R) or film for
C — an electrolytic's leakage is itself a load.

**Volts are nominal on both paths.** The DAC is ratiometric to Vdd, so a 3.3 V rail actually at
3.26 shifts everything; the PWM path also depends on the filter and what loads it. Anything
needing better than a few percent wants measuring, not trusting.

**Resolution is native per chip rather than flattened**, so each gives its best — and
`steps()`/`stepVolts()` report it, because a control loop stepping one LSB moves ~13 mV on an
ESP32's DAC and ~3 mV at 10-bit PWM. An MPPT tracker with a ±30 mV deadband — about two DAC steps
— should ask rather than assume.

On ESP32 frequency and resolution trade off: `f_max = 80 MHz / 2^bits`, so 12-bit caps at about
19.5 kHz. `ACTUATOR_ANALOG_PWM_FREQ` defaults to 20 kHz, above audio so nothing in the circuit
sings, and low enough to leave headroom at 10-bit.

`vref` is the voltage reached at full scale — the supply rail, so 3.3 by default. Pass something
else to trim to a rail that actually measures 3.26, or to give the full-scale voltage at the
output of a gain stage the pin feeds, so the value means volts where they matter. The input range
follows it; the schema's 0–3.3 remain the defaults it is compared against.

The input is a wireable `INfloat` in volts, so a control can drive it, and it is settable over
MQTT like anything else. A DAC pin that has no DAC is caught at `setup()` — `dacWrite` reports it
— rather than silently producing nothing.

### Actuator_LCD

Drives an HD44780-compatible character LCD via a PCF8574 I2C backpack. Uses `I2C_WIRE` with
auto-detected I2C address. Enable with `-D ACTUATOR_LCD_WANT`.

```cpp
// Enable in platformio.ini:
//   build_flags = -D ACTUATOR_LCD_WANT
// For a 20x4 display (default is 16x2):
//   build_flags = -D ACTUATOR_LCD_WANT -D ACTUATOR_LCD_COLS=20 -D ACTUATOR_LCD_ROWS=4

frugal_iot.actuators->add(new Actuator_LCD());

// Wire a two-line message to it (lines separated by ASCII newline):
frugal_iot.messages->setPath("lcd/message");
// Or wire from another component's output:
someControl->outputs[0]->wireTo(frugal_iot.messages->setPath("lcd/message"));
```

The `message` input accepts a `String`; lines are split on `\n` (ASCII 10). Lines longer than
`ACTUATOR_LCD_COLS` are silently truncated. The display is cleared on every update.

### Two OLED chips, chosen at compile time

`Actuator_OLED` drives either an SSD1306 (1 bit per pixel, usually I2C, what every board with a
built-in display carries) or an SSD1327 (4-bit greyscale, 128x128, usually SPI, always externally
wired). Which one is a **compile-time** choice: a board has exactly one display, so there is no
reason to pay a vtable and an indirection per call on a device where the redraw is already the
expensive part.

**What a control must do to work on both.** Two rules, and neither is enforced by the compiler —
code that breaks them builds cleanly and then draws nothing:

```cpp
auto* display = &frugal_iot.oled->display; // not Adafruit_SSD1306*, which is only one of the two
display->setTextColor(OLED_FG);            // not SSD1306_WHITE
```

`OLED_FG`/`OLED_BG` exist because the chips disagree about white: it is `1` on an SSD1306 and
`0xF` on an SSD1327. A control written with `SSD1306_WHITE` compiles perfectly against an
SSD1327 and draws in the darkest grey there is, i.e. invisibly.

**There are two offset wrappers, not one template**, and that is deliberate. The wrapper exists so
(0,0) means the first visible pixel on panels with a dead margin. Which methods need offsetting
depends on what the driver overrides: `Adafruit_SSD1306` has its own fast-path `drawFastHLine`
and `drawFastVLine` that bypass `drawPixel`, so those three need it, but **not** `fillRect` -
it has none, and `Adafruit_GFX`'s draws through `drawFastVLine`. Offsetting it too once shifted
every size>1 character (drawn as `fillRect`s) right by a second `OFFSET_X` on the HW675 - whereas
`Adafruit_SSD1327` goes through `Adafruit_GrayOLED`, which overrides nothing but `drawPixel`, so
the other three fall through to `Adafruit_GFX`'s generic versions that themselves call
`drawPixel`. Offsetting those in the wrapper as well would apply the offset twice.

**Configuring an externally wired panel.** No board has an SSD1327 built in, so there is nothing
to key a board `#elif` on - chip, interface and pins all come from build flags in a board env:

```ini
-D ACTUATOR_OLED_WANT
-D ACTUATOR_OLED_IS_SSD1327
-D ACTUATOR_OLED_SPI_SCLK=18 -D ACTUATOR_OLED_SPI_MOSI=23
-D ACTUATOR_OLED_SPI_CS=5 -D ACTUATOR_OLED_SPI_DC=16 -D ACTUATOR_OLED_SPI_RST=17
```

Omitting `ACTUATOR_OLED_SPI_CS` selects the I2C form instead, and size defaults to the SSD1327's
native 128x128.

An external I2C SSD1306 is the same idea - see `s2_mini_oled` in `examples/loadcell` and `fiot02`
in `examples/remotedisplay` (a Wemos/LOLIN OLED 0.96 shield, whose SSD1315 runs on the SSD1306
driver).

**The I2C address is found, as for `Sensor_SHT` and `Sensor_BMx280`:** with
`ACTUATOR_OLED_I2C_ADDRESS` undefined, `setup()` tries 0x3C then 0x3D (that shield has a jumper for
either); defined, only that address is tried. Nothing answering is reported at setup, because the
Adafruit driver's `begin()` never checks for an ACK - before the scan, a wrong address "succeeded"
and showed only as `i2c_master_transmit failed: ESP_ERR_INVALID_STATE` (a NACK, on the ESP-IDF 5
driver) on every redraw, and a blank panel. `begin()` is still called then, at the first candidate,
because it allocates the buffer every control draws into.

**There is deliberately no default chip.** Every board either names one in its `#elif` in
`oled.h` or has one in its build flags; anything else stops at `#error have not defined OLED
chip driver`. For the same reason every place the two chips diverge - the driver include, the
colours, the offset wrapper, the constructor and the bring-up in `setup()` - lists the chips it
supports explicitly and `#error`s on anything else, rather than falling through to an `#else`
that assumes an SSD1306. Someone adding a display to a board that has none built in must say
which chip it is: guessing wrong compiles cleanly and then draws nothing, which is the most
expensive kind of wrong on a device you have to walk to.

### A board is allowed to have no built-in LED

`actuator/ledbuiltin.h` used to `#error` unless `LED_BUILTIN` was defined, and it is included
unconditionally, so *every* board had to name an LED pin - even though `System_Frugal` only adds
the actuator inside `#ifdef LED_BUILTIN` and nothing else refers to it. The requirement bought
nothing, and the only way past it was to name a pin that does not exist; on a custom board that
pin is likely to be doing something else, and on the FF-ESP32-OpenMPPT the obvious guess, GPIO 2,
is its 1-Wire bus.

The header and its `.cpp` now compile to nothing when `LED_BUILTIN` is undefined. **No flag is
needed and none should be added** - the absence of `LED_BUILTIN` is the whole signal.
`system/ota.cpp` needed the same `#ifdef`, having passed `LED_BUILTIN` to `setLedPin()`
unconditionally.

### FF-ESP32-OpenMPPT: the display and the soil probes are mutually exclusive

`examples/all` has an `ff_openmppt_ssd1327` env for the board OSPIT runs on. Worth knowing before
planning anything for it: **the SPI panel and the Modbus soil probes cannot both be fitted.** The
panel needs dc=16 and rst=17, which are the UEXT header's RX_2/TX_2 - and those are exactly the
pins OSPIT drives UART2 on for its RS485 probes (`uart.setup(2, ..., {tx = 17, rx = 16})`). That
is why OSPIT's own `init.lua` loads `SSD1306.lua` and leaves the SSD1327 line commented out: on an
irrigation controller the probes win. The I2C SSD1306 on pins 21/22 has no such conflict.

There is only **one** FF env, also deliberately. Arduino has no concept of environments - it
compiles one configuration per board - so only one env per board can be the default, and the rest
need asking for by name. Two envs on one board therefore look fine in `platformio.ini` and, unless
the selector is defined, silently build the same firmware twice - which is how a first attempt at
this "compiled the SSD1327 env" three times without ever compiling an SSD1327. If you add a second
env for a board that already has one, check which of the two `platform.h` marks
`the DEFAULT for this board` before believing a green build. (`lilygo_t3_s3_sx127x_sht`,
`heltec_wifi_lora_32_V32` and `tbeam_oled` are all non-default today.) See
"Several envs on one board" below.

## Available Controls

| Class | File | Notes |
|-------|------|-------|
| `Control_Hysteresis` | control/hysteresis | Single-channel on/off with deadband |
| `Control_Blinken` | control/blinken | LED blink pattern generator |
| `Control_Carousel` | control/carousel | Cycles through a list of child `Control*`s, selected via an `INuint16` |
| `Control_OLED` | control/oled | Base class for custom OLED displays |
| `Control_Oled_HT` | control/oled_ht | `Control_OLED` subclass showing wired temperature and humidity large, battery small. Three inputs, no default. Only declared with `ACTUATOR_OLED_WANT` |
| `Control_Oled_Network` | control/oled_network | `Control_OLED` subclass showing each link - uplink, WiFi, ESP-NOW, LoRaMesher (`L gateway, n nodes` on the gateway) - redrawn each second, and a `net` line to Serial. In a `Control_Carousel` it draws only while selected |
| `Control_Oled_Single` | control/oled_single | `Control_OLED` subclass showing one wired value large, with optional unit and label - `(name, unit, label, decimals)`. Only declared with `ACTUATOR_OLED_WANT`; sizes text from the visible height, so fits 128x64 and 72x40 |
| `Control_LoggerFS` | control/logger_fs | LittleFS CSV data logger |
| `Control_Logger` | control/logger | Serial logger |
| `Control_HttpPost` | control/httppost | POST every input's value to a URL, on change or once per cycle (`everyCycle`); subclass and override `body()`/`contentType()` for the server's format. Holds off sleep until posted, with a timeout; https:// is accepted without a certificate check |
| `Control_Gsheets` | control/gsheets | `Control_HttpPost` subclass - JSON with a timestamp, to a Google Apps Script |

### Irrigation lives in its own repository

The sequenced-irrigation application built on this library is
[frugal-iot-irrigation](https://github.com/mitra42/frugal-iot-irrigation) - it started life as
`examples/ospit` here and was split out so that someone working on irrigation is not also looking
at every sensor driver in the world. It carries `Control_Irrigation`, `Control_Sector`,
`Sensor_Tank` and its own OLED pages: all things expected to be re-coded for the next application,
which is why they are not here.

What stayed in the library, because none of it is irrigation-specific: `Sensor_SoilModbus` and its
address auto-provisioning, `System_RS485`/`System_Modbus`, `Actuator_Analog`, `Sensor_Voltage`,
`INfloat::set`/`INbool::set`, `Control_Hysteresis`'s optional dead band, and
`System_Power::timer_set_to()`.

That repository builds against the `ospit-p1` branch of this library until it is merged to `main`.

### How a deep-sleep wake is told apart from a power-on

`System_Power::wokeFromDeepSleep()` - static, so any module can ask - reads the chip's reset
reason: `esp_reset_reason() == ESP_RST_DEEPSLEEP` on ESP32, `ESP.getResetInfoPtr()->reason ==
REASON_DEEP_SLEEP_AWAKE` on ESP8266, false elsewhere. `System_Power::setup()` tests it and calls
`recover()` when it is true, which is how things like `System_Discovery`'s `doneFullAdvertise` get
restored without being persisted to flash. (It replaced an `RTC_DATA_ATTR wake_count` that a wake
stub incremented; the chip already records the same fact, and on both chips.)

So **`recover()` IS reached after a deep sleep** - the obvious assumption that "deep sleep reboots,
therefore only `setup()` runs" is wrong and cost me a wrong comment in three files. What is true is
the ORDER: `System_Frugal` adds `actuators`, `sensors`, `controls`, `buttons` and only then
`system`, so every module's own `setup()` has already run by the time `System_Power::setup()` calls
`recover()`. Anything that must happen before a module touches its hardware - releasing a GPIO
hold, for instance - belongs in that module's `setup()`, not in `recover()`.

### Verifying that code is really there

Two traps, both of which produced a confident wrong answer during the OSPIT port:

- **`strings` has a four-character minimum**, and the linker pools string literals by SUFFIX. A
  three-character state name `"hot"` was both invisible to `strings` and merged into the tail of
  `"dac_oneshot"`, so even a raw byte search could not find it. The code was correct and
  unverifiable. Name things long enough to be distinctive if you intend to check for them.
- **Check the ELF exists before trusting a symbol count.** A stale or absent build reports zero
  occurrences of everything, which looks exactly like successful conditional compilation. Rebuild,
  then inspect - twice in one session this nearly passed as proof.

And when a `#ifdef` guards a feature nobody has enabled, compile it once with the flag set. Code
behind a flag no build sets is code nobody has compiled.

### Regenerating defaults.h

`defaults.h` is generated from the server's schema by `frugal-iot-logger/scripts/generate-defaults.js`,
and the trap is that it emits macros for **whatever schema tree you point it at**. Point it at one
branch while the firmware has three merged in, and the other two's macros silently vanish - which
breaks the build in a place unrelated to whatever you were doing. Generate from a scratch merge of
every schema branch the firmware actually uses.

Check the result by comparing the sorted SETS of macro names before and after, not by reading the
diff: inserting a module shifts everything below it, so a line-based check reports moves as
removals. That produced two false alarms before I changed the check.

### Every module says what deep sleep does to it

The first line of every header in `src/` is a `// Deep Sleep issues:` note - either `none` with the
reason, or a sentence on what breaks. `grep -rn "Deep Sleep issues" src/` reads as a survey.

It is worth keeping up to date, because the failures are quiet ones. Deep sleep is a reboot: RAM is
gone except `RTC_DATA_ATTR`, `millis()` restarts at zero, and GPIOs are released. So a module is
affected if it holds state in a member, measures time with `millis()`, needs the hardware to warm
up, or drives a pin. Most sensors read fresh each wake and genuinely have no issue; the ones that
do - ENS160's warm-up, GPS re-acquiring a fix, BME680's gas heater, smoothing in `Sensor_Uint16` -
degrade silently rather than failing, which is why they are written down.

### Actuators and sleep

An ESP32 releases every GPIO when it enters deep sleep, so without help an output goes wherever the
board's pull resistors take it. The case that prompted this: the FF-OpenMPPT board pulls its load
switch UP, so a node sleeping to save power could have switched its load back ON.

`Actuator_Digital` therefore holds its pin, and `Actuator::preserveDuringSleep(bool)` chooses
whether to - defaulting to **true**, because "as it was" is at least predictable where "released"
is not. Chain it onto the add, the same way `powerPins()` is chained:

```cpp
frugal_iot.actuators->add((new Actuator_Digital("valve1", ...))->preserveDuringSleep(false));
```

Holding takes three things, and missing any one looks like it works until it does not:

| Where | What | Why |
|---|---|---|
| `prepare()` | `gpio_hold_en()` | before the sleep |
| `recover()` | `gpio_hold_dis()`, then re-assert | a LIGHT sleep returns here |
| `setup()` | `gpio_hold_dis()` before `pinMode` | a DEEP sleep never reaches `recover()` - it reboots, and a held pin silently ignores `pinMode` and `digitalWrite` |

plus `gpio_deep_sleep_hold_en()` once in `System_Power::sleep()`, or the holds are dropped as the
digital domain powers down. Not on the C6 and later (`SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP`),
where each pin's own hold lasts through deep sleep and the IDF does not declare the function.

Two things fixed alongside it, both of which had hidden the problem:

- **Actuators were not in the sleep lifecycle at all.** `System_Power::prepare()`/`recover()`
  called `frugal_iot.sensors->` and nothing else, which is why only sensors had ever needed it.
- **`checkLevel()` bypassed `prepare()` entirely**, calling `sleep()` directly - so the low-voltage
  sleep, the path that matters most, prepared neither sensors nor actuators.

**The responsibility that comes with preserving** is choosing the sleep interval. An output that
might need changing within seconds should not be behind a long deep sleep at all - `Power_Light`
keeps the digital domain powered and needs none of this. One filling a tank over an hour is
perfectly happy with five minutes.

**Still open:** not every pad can be held, the RTC-capable set differs between ESP32, S2, S3 and
C3, and the pin is a constructor argument so it cannot be a compile-time error - `setup()` warns on
the serial port instead. And `Actuator_Analog` (a DAC, not a GPIO) is not covered; see the note in
`actuator/analog.h`.

## Debug Flags

Passed as `-D FLAG` in `build_flags_local` in `platformio-local.ini` (PlatformIO), or as `#define FLAG` near the top of the sketch's `platform.h` (Arduino IDE), which `_settings.h` includes. A `#define` in the `.ino` reaches only the sketch, not the library.

`SYSTEM_POWER_DEBUG` also prints a line for every power pin driven or released, wherever it is —
node, bus or device.

```
SYSTEM_DISCOVERY_DEBUG
SYSTEM_FRUGAL_DEBUG
SYSTEM_FS_DEBUG
SYSTEM_MEMORY_DEBUG
SYSTEM_MQTT_DEBUG
SYSTEM_OTA_DEBUG
SYSTEM_POWER_DEBUG
SYSTEM_TIME_DEBUG
SYSTEM_WIFI_DEBUG
SYSTEM_LORAMESHER_DEBUG
CONTROL_BLINKEN_DEBUG
CONTROL_LOGGERFS_DEBUG
SENSOR_AHT_DEBUG
SENSOR_BH1750_DEBUG
SENSOR_BME280_DEBUG / SENSOR_BMP280_DEBUG (either sets SENSOR_BMX280_DEBUG)
SENSOR_BME680_DEBUG
SENSOR_DHT_DEBUG
SENSOR_DS18B20_DEBUG (sets SYSTEM_ONEWIRE_DEBUG - the scan and the probe matching are on the bus)
SENSOR_ENS160_DEBUG
SENSOR_HM3301_DEBUG
SENSOR_LOADCELL_DEBUG
SENSOR_MS5803_DEBUG
SENSOR_RAIN_DEBUG
SENSOR_SDS011_DEBUG
SENSOR_SHT_DEBUG
SENSOR_SOIL_DEBUG
ACTUATOR_DIGITAL_EXPANDER_DEBUG (sets ACTUATOR_DIGITAL_DEBUG and SYSTEM_TCA9534_DEBUG)
SYSTEM_TCA9534_DEBUG
```

## Example: Minimal Application (sht)

```cpp
#include "Frugal-IoT.h"

System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "sht", "SHT Sensor");

void setup() {
  frugal_iot.configure_power(Power_Deep, 600000, 30000); // 10-min cycle, 30 s awake
  frugal_iot.pre_setup();
  frugal_iot.configure_mqtt("frugaliot.naturalinnovation.org", "dev", "public");

  frugal_iot.sensors->add(new Sensor_SHT("SHT", SENSOR_SHT_ADDRESS, &I2C_WIRE, true));

  frugal_iot.setup();
}

void loop() {
  frugal_iot.loop();
}
```

## Example: Control with Wiring

```cpp
#include "Frugal-IoT.h"

System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "climate", "Climate Control");

void setup() {
  frugal_iot.configure_power(Power_Loop, 30000, 30000);
  frugal_iot.pre_setup();
  frugal_iot.configure_mqtt("frugaliot.naturalinnovation.org", "dev", "public");

  Sensor_SHT* sht = new Sensor_SHT("SHT", SENSOR_SHT_ADDRESS, &I2C_WIRE, true);
  frugal_iot.sensors->add(sht);

  Actuator_Digital* heating = new Actuator_Digital("heating", "Heating", HEATING_PIN, "red");
  frugal_iot.actuators->add(heating);
  frugal_iot.actuators->add(new Actuator_Digital("humidifier", "Humidifier", HUMIDIFIER_PIN, "blue"));

  Control_Hysteresis* ch = new Control_Hysteresis("controlheat", "Heat Control", 22.0, 1.0, 0, 100);
  frugal_iot.controls->add(ch->wireFrom(sht->temperature)->wireTo(heating));

  frugal_iot.setup();
}

void loop() {
  frugal_iot.loop();
}
```

## LoRa / LoRaMesher

LoRa support is enabled automatically on boards that define `SYSTEM_LORAMESHER_WANT` (TTGO LoRa32, LilyGo T3-S3). Add to `platformio.ini`:

```ini
lib_deps =
    Frugal-IoT@^2.0.0
    jaimi5/LoRaMesher
    adafruit/Adafruit SSD1306@^2.5.0
    adafruit/Adafruit GFX Library@^1.10.13
build_flags =
    -D SYSTEM_LORAMESHER_FREQUENCY=915.0F  ; 868.0F Europe, 866.0F India, 922.0F SE Asia/Japan (433.0F needs a 433 MHz radio)
    ;-D LORA_DUTY_CYCLE=0.01f ; Uncomment for 868.0F (Europe) or 922.0F (SE Asia), legally limited to about 1% of airtime (Japan stricter). Default 5% - see loramesher.cpp
```

See `examples/network/` - its ordinary envs serve as gateway or node, found at runtime.

## Routing: uplinks and routers

`docs/MESSAGE_ROUTING.md` has the rules the code must follow, numbered, how each link works, the
decisions with their reasons, and the known limits. Messages go **up** a tree towards the broker and subscribed messages come **down** it. Each link
plays one or both of two roles, as plain classes it HAS - not as base classes, as there is no
multiple inheritance here:

| Link module (in `frugal_iot.system`) | Has an uplink (`system/uplink.h`) | Has a router (`system/router.h`) |
|---|---|---|
| `System_MQTT` | `System_Uplink_MQTT`, cost 1 | - |
| `System_LoraMesher` | `System_Uplink_LoRaMesher`, cost 10 per LoRa hop + the gateway's | `System_Router_LoRaMesher` - for the nodes below a gateway |
| `System_ESPNow` (`SYSTEM_ESPNOW_WANT`, ESP32) | `System_Uplink_ESPNow`, cost 2 + the relay's | `System_Router_ESPNow` - for the nodes below a relay |
| `System_MDNS` (`SYSTEM_MDNS_WANT`, ESP32) | `System_Uplink_MDNS`, cost 1 + the peer's | `System_Router_MDNS` - for peers on the LAN |

**Uplinks and route cost.** Each uplink's `cost()` is its link's cost (`SYSTEM_COST_MQTT` 1,
`SYSTEM_COST_ESPNOW` 2, `SYSTEM_COST_LORAMESHER` 10 per LoRa hop to the gateway, from LoRaMesher's
routing table) plus the cost of the route behind it, which the
relay or gateway tells it - or `SYSTEM_ROUTE_NONE` (255) for no route; `routeCost()` in
`system/uplink.h` adds them, saturating. `System_Messages::chooseUplink()`, every `loop()`, makes
the connected uplink with the lowest cost the active one (a tie goes to the one added first, with
`addUplink()` in `System_Frugal`), with hysteresis (`SYSTEM_UPLINK_SWITCH_MS`, 30 s) and a hold-down
after losing a route (`SYSTEM_UPLINK_HOLDDOWN_MS`, 5 s), and resends every subscription on a switch.
An uplink with no route is still used when it is all there is: it reaches the node it is linked to,
which is how two nodes with no broker anywhere still wire to each other (the "LCD case"). The choice
takes `now` as a parameter so `test_router` need not wait. `sendOutgoingQueued()` sends through
`activeUplink()`'s `send()`.

`hops()` and `parent()` are display only - nothing chooses by them. `System_Messages::publishRoute()`
publishes `frugal_iot/uplink` (`ownUplink()`: link name and parent), `cost` and `hops` on any change;
`/status` and the portal show the same.

**A router tells its nodes below its route** - `"<cost> <hops> <nodeid>"`, from `System_Router::loop()`
whenever that changes, and to a node first heard from (`routeTold`). LoRaMesher and mDNS send it as a
`route` frame; ESP-NOW as a route advert
(`system/advert.h`). A node below on older firmware reads only the cost, through `toInt()`.

**ESP-NOW** (`system/espnow.h`; "ESP-NOW" in `docs/MESSAGE_ROUTING.md`). A node with no relay, and nothing
better than ESP-NOW could give it, broadcasts a probe on each channel in turn; relays answer with
their cost, hops, channel and capacity, after a random wait; it takes the best whose cost is lower
than its own would be (`advertChooseRelay()`), moves to its channel if its station is not connected,
and keeps the relay's MAC and cost in RTC memory, so a `Power_Deep` leaf goes straight back to it on
each wake. Things worth knowing:

- **It listens `SYSTEM_ESPNOW_PROBE_WINDOW_MS` (200 ms) for answers on each channel**, but
  `SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS` (2 s) when its station is connected and so searches only that
  channel. A gateway publishing to MQTT took that long to answer when MQTT ran in `loop()`; with the
  MQTT task it answers in 17-71 ms, the random wait included.
  The 2 s stays for a synchronous gateway, and for the OTA check's stall.
  The log says when an answer came after the search ended, and a relay logs how long after the probe
  it answered.
- **Relaying is on by default only under `Power_Loop`**, since the other modes turn the radio off and
  a relay would miss its nodes' frames; `set/espnow/relay` overrides it. A relay with live nodes below
  refuses sleep that stops the radio, and every node refuses sleep in the middle of a search.
- **No search in the first `SYSTEM_ESPNOW_STARTUP_MS` (20 s) after boot**, so MQTT can come up first -
  except on a deep-sleep wake when ESP-NOW was the last uplink used (`rtcUsedESPNow`), or a 20 s-awake
  leaf that lost its relay could never search again.
- **Dropping the relay**: `SYSTEM_ESPNOW_FAILS` (5) sends in a row with no ack, spread over at least
  `SYSTEM_ESPNOW_FAIL_MS` (3 s) and not counting a radio that is still scanning or connecting
  (`radioBusy()`); the relay sending up through us (a loop of two); or a cheaper uplink without it.
- **A WiFi scan moves the channel**, and a node with no WiFi of its own rescans now and then, so
  `loop()` puts the radio back on `relayChannel` when the station is not connected and nothing is
  scanning or searching. Without it a leaf lost its relay after every scan (found 2026-12-07).
- **A refused node is told**: ESP-NOW acks every frame in the radio, so a relay that will not take
  a node (not relaying, full, or relaying just switched off) sends it a route advert with the
  relaying flag clear (`refuse()`), and the node drops it. Without that, `espnow/relay 0` left every
  node already below still relayed, and a refused node would never have noticed (found 2026-12-07).
- **Loops between nodes with no route**: a relay does not answer a probe from the relay it is using,
  and `relayPermitted()` refuses a topic claiming this node's own id.
- **Received frames are queued** by the WiFi task and handled in `loop()`, so `sendTo()` can wait for
  the send callback without a lock-order stall.
- **Nodes below** are forgotten after `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS` (30 min) of silence, with their
  subscriptions. `expireChildren()` must be given `millis()` taken *after* the frames were handled:
  given an earlier `now`, `now - lastHeard` wrapped and every node was forgotten as soon as it was heard
  (found 2026-12-07).
- `/status` lists `espnow/below <nodeid> <address>` per live node; `?full` adds the relay.
- **A relay sees its nodes' messages pass through**, so `System_Message::parse()` fills in `module()`,
  `leaf()`, `topicTwig()` and `isSet()` only for topics starting with this node's prefix. It used to
  cut the prefix's length off any topic, and every nodeid in a project is the same length, so a relay
  took a `set/` meant for a node below as its own (fixed 2026-12-07, `test_set_for_other_node_not_applied`).

- **A relay speaks for several node ids**, so `relayPermitted()` lets one address claim more than one
  (`System_RouterNode::nodeid`, then `relayed`), while each id still belongs to one address until
  `forgetNode()` releases it. It was one id per address, from when a LoRa node was always a leaf, and
  a gateway then refused everything a LoRa node relayed for its ESP-NOW nodes (hardware check 3,
  2026-12-07, `test_relay_released_on_forget`). An id belongs to the last address to claim it, so a
  node that moves relay is relayed at once through the new one (`test_node_moves`).
- **LoRa forgets silent nodes too**: `System_Router::expireNodes(SYSTEM_LORAMESHER_NODE_TIMEOUT_MS)`
  (2 hours, long for nodes that sleep an hour or more), from `System_LoraMesher::loop()`. A node the
  router holds no subscriptions for is asked for them by its first message (once until it sends one;
  any discovery packet asks again), so a forgotten node that wakes gets them back. `lastHeard` is
  set and read under `routerLock` - see the ESP-NOW expiry wrap below (`test_expire_nodes`,
  `test_resubscribe_on_any_message`).
- **A LoRa gateway drops the role 3 s after losing MQTT** (`SYSTEM_LORAMESHER_MQTTWAIT`, was 60 s),
  checked from `loop()` while it has the role and no MQTT. A LoRa node takes its gateway to be on MQTT
  until told otherwise, and is only told if the gateway holds its subscriptions - not when it went up
  another way - so a gateway keeping the role made a loop in hardware check 4 (2026-12-07).
- **A relay with nodes below and a route still searches**, every `SYSTEM_ESPNOW_RESEARCH_MS` (10 min),
  while a relay could be cheaper - so one that fell back to LoRa returns to a cheaper ESP-NOW route.
- **Every node's discovery is one topic**, `org/project` with the nodeid as payload, so
  `System_Messages::sendRemote` replaces a queued one only for the same nodeid. A relay's own and its
  node's used to replace each other (`test_discovery_not_coalesced`).
- **`outgoing` is in priority order** (rule 10), first in first out within each class:
  `PRIORITY_URGENT` (the default - readings, wired `set/`s, subscriptions, route/uplink/cost/hops),
  `PRIORITY_NORMAL` (`maybeEcho` of a `set/` while running), `PRIORITY_BACKGROUND` (descriptions from
  `quickAdvertise`, every `discover()`, and `maybeEcho` of a value read back from the filesystem). A
  last parameter on `System_Messages::send()`/`sendRemote()` and on `IO::send()`, defaulting to
  urgent, so only the non-urgent senders pass it: `IO::discover()` calls `send(PRIORITY_BACKGROUND)`,
  the same `send()` a reading uses. The enum is above `message.h`'s includes, as `io.h` includes
  `message.h` and uses it. A newer value of a queued topic
  takes the more urgent of the two classes and moves forward with it. **A message relayed up from a
  node below is urgent whatever it is**, since the frame does not say (`test_priority_*`).
  **Urgent ones do not starve the rest**: a countdown (`urgentBeforeNext`) lets a non-urgent message go
  after the urgent ones queued before it - armed when one is first waiting, re-armed with the urgent
  count each time one goes. Coalescing bounds that count to one per topic, so one noisy reading
  alternates with the descriptions. Without it a LoRa node (one message every ~13 s) with a noisy
  battery never sent its descriptions or discovery (hardware check 3, `test_priority_takes_turns`).

- **A message an uplink has taken but not confirmed is in `System_Messages::inFlight`**
  (rule 11 in `docs/MESSAGE_ROUTING.md`). `System_Uplink::send()` returns `SEND_NOT_NOW`, `SEND_DONE` (the
  default, wrapping `publish()`/`subscribe()` - every uplink so far) or `SEND_IN_FLIGHT`, and the
  uplink later calls `System_Messages::confirmed(this, id, ok)` from any task; `loop()` applies it.
  Failed, timed out (`confirmTimeoutMs()`), or its uplink no longer active or connected: back to the
  front of its priority, unless a newer value of the topic is queued, which wins. A late confirmation
  is ignored, so the message goes twice. `checkInFlight(now)` takes the time, like `chooseUplink()`,
  so the tests step it (`test_inflight_*`).
- **On ESP32, MQTT runs in a FreeRTOS task of its own** (`SYSTEM_MQTT_TASK`; `SYSTEM_MQTT_SYNCHRONOUS`
  turns it off), which alone touches the `MQTTClient` - it is not thread-safe. Its uplink's `send()`
  queues a copy (`System_MQTT_Job`) and returns `SEND_IN_FLIGHT`, up to `SYSTEM_MQTT_INFLIGHT` (2) at
  once. `System_MQTT::connected()` is a flag the task keeps; anything the main task wants done to the
  client (a new hostname, a disconnect) is a request under `requestLock`; `setup_after_mqtt()` runs
  from `loop()` on the task's `freshConnection` flag. ESP8266 is unchanged: `service()` from `loop()`.
  Every function in `mqtt.cpp` that runs in the task is marked `// MQTT TASK` - do not call those
  from the main task. The client's ack timeout is `SYSTEM_MQTT_TIMEOUT_MS` (5 s) in the task:
  arduino-mqtt's 1 s, against a ~500 ms round trip, failed publishes with -9 and reconnected. On a
  gateway the longest `loop()` pass went from ~500 ms (1.7 s after connecting) to under 10 ms.

- **802.11 LR, `SYSTEM_WIFI_LR_WANT`, off by default** ("802.11 LR" in `docs/MESSAGE_ROUTING.md` has the measurements). An
  Espressif-only 500/250 kbps mode of the WiFi radio, nothing to do with LoRa despite the headers'
  `WIFI_PHY_RATE_LORA_*` names. In a range walk with two Heltec V3s it reached only a quarter to a half
  further than 1 Mbps, and lossily over that extra distance, hence off. With it on:
  - LR goes into the **station** bitmap only (an AP with LR beacons at LR, and phones cannot see it).
    That costs nothing: an LR station still hears ordinary rates and still joins a router at 802.11n.
  - **An LR frame reaches only a receiver with LR on**, so frames go at `SYSTEM_ESPNOW_LR_RATE` (500K)
    only to a peer known to have it: one heard at an LR rate (`rx_ctrl->rate` 0x19/0x1A, measured on S3
    and C3 only), or an answer/route advert with `SYSTEM_ADVERT_FLAG_LR`. An advert without the flag
    takes the mark away, as does a probe at the ordinary rate whose LR copy does not follow within
    `SYSTEM_ESPNOW_LR_DOUBT_MS` (100). Unmarking on the ordinary probe at once logged an off-and-on
    pair for every probe.
  - **Probes go twice**, ordinary rate first, then LR: a near node without LR hears the first, a far
    node with LR only the second. A relay that hears both marks the prober for LR on the second.
  - Sends to an LR peer wait `SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS` (150) for their callback: a failed
    send retries at LR, and took up to 88 ms at 500K (170 at 250K) against the usual 50.
  - **The station bitmap is kept in NVS** (Arduino's WiFi storage is flash), so `start()` sets LR in or
    out, as built, whenever it differs, and `loop()` retries it once a second until it takes: the IDF
    refuses it with `ESP_ERR_INVALID_ARG` until WiFi's first scan has finished. Without that, a board
    that once ran an LR build kept LR.
  - About 3 KB of flash. `_settings.h` `#error`s without `SYSTEM_ESPNOW_WANT`, or on an ESP32-C2. The
    examples carry it commented out, and in `build_unflags_esp8266`.

See `examples/espnow` for a relay and a node below it.

**`System_Router`** is everything about serving nodes below that is not about the radio: a node table
(`System_RouterNode`, records never erased, so a pointer to one never dangles), subscriptions with
`+`/`#` matching, a downstream queue that keeps only the newest value per node and topic and holds at
most `SYSTEM_ROUTER_DOWNSTREAM_MAX` (16; was `SYSTEM_LORAMESHER_DOWNSTREAM_MAX`), the resubscribe
handshake, and the identity checks (`relayPermitted()`, see SECURITY-REVIEW.md S7). The link module
calls `router->dispatch(msg)` from its `dispatch()` and `router->loop()` from its `loop()`; its receive
path calls `subscribeFrom()`/`upstreamFrom()`; it implements `sendDown()`, returning false to leave a
message queued.

- **No broker needed.** `upstreamFrom()` sends through `messages->send()`, whose loopback reaches the
  router's `dispatch()`, so node A's reading reaches subscriber B below the same router - and a local
  module's output does too - with no uplink connected.
- **Split horizon.** The loopback carries `System_Message::fromNode`, and `dispatch()` never sends a
  message back down to the node it came from. The broker's echo carries no node and does come back
  down; duplicates are left to the application (a sequence number), since two button clicks look the
  same.
- **A subscription is checked for org/project only** (`subscribePermitted()`). It used to go through
  `relayPermitted()`, which took the node id from the topic - the node being *listened to* - and so
  refused, or bound the wrong address for, a wired input on one node reading another node's sensor.
- **mDNS is one router, like the others** (`System_Router_MDNS`; rules 5 and 24 in
  `docs/MESSAGE_ROUTING.md`). A subscription goes to every peer as a `subscribe` frame; a new peer
  is sent them all and a `resubscribe`. One made for a peer is marked `MsgFromMDNS`, never sent to
  peers, and not sent up a WiFi uplink (`overWiFi()`: MQTT, mDNS) unless that peer goes up through us. `passesOn()` holds back what came over WiFi (MQTT or mDNS),
  except from MQTT to a node going up through us; `below()` - a claimed node id - is what counts as
  going up through us, for `/status` and `okToSleep()`. A peer's address is an FNV-1a hash of its
  nodeid; `onPeerLost()` calls `forgetNode()`. Everything on mDNS is a frame, one acknowledged UDP datagram each (`sendDatagram`, `packetReceived`).

**Lock order.** A link may call `subscribeFrom()`/`upstreamFrom()` from its own task (LoRaMesher's
`App_LoRa_Recv`, the async_udp task for mDNS). `routerLock` is taken inside `System_Messages`'
`listsLock` (dispatch runs under it), so it is **never held while calling into
`frugal_iot.messages`**. The downstream queue is main task only and not locked.

**The LoRa frame** is in `system/frame.h/.cpp`: `<qos><retain><topic>:<payload>\0`, qos `12`
(`QOS_DOWNSTREAM`) marking a frame going down. `frameDecode()` copies into a terminated buffer, as
nothing guarantees a NUL in bytes off the air.

**Adding a link:** a `System_Base` module in the system group; a `System_Uplink` subclass if it can
reach the broker, added with `addUplink()`; a `System_Router` subclass if nodes can reach the broker
through it, with `sendDown()` and the receive path calling `subscribeFrom()`/`upstreamFrom()`.

**Tests:** `test/suites/test_router` drives a router through `Link_Fake`/`Router_Fake` and the uplink
choice through `Uplink_Fake` (all in `test/lib/FrugalTest`), with no radio; `test_advert` the probe and
answer codec and the relay choice. It found a bug in
`sendRemote()`, which folded a new value into a queued *subscription* on the same topic and lost it.

## Filesystem (LittleFS)

- Default filesystem is **LittleFS** (not SPIFFS).
- WiFi credentials: `data/wifi/<ssid>` (one file per network, content = password).
- Device config: `data/frugal_iot/` — project name, description, MQTT overrides.
- Use `board_build.filesystem = littlefs` in `platformio.ini`.

## Flash size

`FLASH_SIZE.md` is the user-facing page (wiki-ready) on what to do when a build no longer fits,
ordered by payoff — partition table, `-fno-exceptions`, sensor costs, debug flags, languages.

Three scripts in `scripts/` support it. They find the project by walking up from the working
directory for a `platformio.ini`, so they run from any project that has this library, not just
from here:

| Script | Does |
|--------|------|
| `size_report.py <env>` | Per-library and per-source-file flash from the linker map, plus which objects were discarded entirely. Needs `-Wl,-Map=$BUILD_DIR/firmware.map` in `build_flags` |
| `size_check.py` | Builds the envs listed in the project's `size_baseline.json` and fails past a 2% growth margin. `--update --note "why"` re-records |
| `price_modules.py -e <env>` | What each optional sensor/actuator/control costs, by building a bare sketch then one per module. Never touches `src/main.cpp` |

Two things worth knowing before trusting any size number:

- **PlatformIO's `Flash: nn%` under-reports on RISC-V** by the size of `.eh_frame` (~64 KB on a
  C3). Use `ls -l .pio/build/<env>/firmware.bin`. Xtensa folds `.eh_frame` into `.flash.rodata`,
  so its figure is about right.
- **`size_report.py` reconciles itself against the ELF section headers** and says so if the
  numbers do not add up. That check exists because the linker map is written for humans and is
  easy to misread — merged string pools in particular are credited to whichever input section
  happened to be placed first, which once attributed 137,557 bytes to a 1-byte section.

On ESP32 the pioarduino platform sets `lib_archive = False` ("to make weak defs in framework and
libs possible"), so **every** `.cpp` of every library is linked as a loose object rather than
pulled from an archive on demand. Unused code is kept out purely by `-ffunction-sections
-fdata-sections` plus `--gc-sections`. That works — 27 of 58 objects and every unused third-party
sensor library contribute zero bytes — but it is more fragile than archive laziness: anything
anchored by a **file-scope constructor** survives along with everything it references. That is how
LoRaMesher's `std::ostringstream` was pulling in 230 KB of `std::locale`.

## Adding a New Sensor to an Existing Example

1. Include `Frugal-IoT.h` (already done).
2. Construct the sensor object with appropriate parameters.
3. Call `frugal_iot.sensors->add(new Sensor_Whatever(…))` **after** `pre_setup()` and **before** `setup()`.
4. Optionally wire its outputs to control inputs or actuator set-paths.
5. Enable the matching `_DEBUG` flag during development.
6. Don't forget to add the new `sensor/whatever.h` include to `Frugal-IoT.h`'s master list - a
   sensor that compiles fine on its own but was never added there won't be visible to any `.ino`.

## Testing an Example Against Local Library Changes

Every example's `platformio.ini` pulls `Frugal-IoT@^2.0.0` from the registry, not this repo's
`src/`, so building inside `examples/<name>/` only exercises the last released version - it
won't see uncommitted library changes. `lib_deps = symlink://../..` looks like the fix but
doesn't correctly resolve the library's own transitive deps (e.g. it'll fail with `fatal
error: ESPAsyncWebServer.h: No such file or directory`).

The reliable way to test an unreleased library change against a real example: temporarily
copy the example's `.ino` body into a project that references this library via PlatformIO's
local `lib/` folder auto-detection, which does resolve transitive deps correctly - e.g. the
sibling `frugal-iot-demo` project's `src/main.cpp`. If you also want the example's own
`platformio.ini` (for its board matrix/build flags) rather than just the `.ino` body, comment
out two lines in it first:
- `Frugal-IoT@^2.0.0` in `[common]` `lib_deps` - so it resolves to the local `lib/` copy
  instead of the registry
- `src_dir = .` in `[platformio]` - the host project's sources live under `src/`, not at its
  root the way a standalone example's do
Restore both files (`main.cpp` and, if swapped, `platformio.ini`) once you're done - this is a
scratch test, not a permanent change.
