/*
 * This is a place to configure all aspects of the compilation
 * Can add sensor-specific settings here, also those needed to control imported libraries
 * Note common structures etc go in _common.ini
 * This file will be built automatically from something in YAML
 * OR there will be part auto-built and that will be included from here
 */
#ifndef _SETTINGS_H
#define _SETTINGS_H

#include <Arduino.h> // make sure CONFIG_IDF_TARGET_ESP32C3 etc defined if on those boards

// TO_ADD_BOARD - normalise board macros so the rest of this file, and platform.h, only have to
// know PlatformIO's spelling.
//
// The Arduino IDE and PlatformIO do not always define the same macro for the same board, and
// everything downstream (the ARDUINO_* tests further down, and platform.h's #ifdef guards) was
// written against PlatformIO's names. So where Arduino uses a different one, define PlatformIO's
// alongside it here. Deliberately the ONLY place in the library that knows about both spellings.
//
// This has to sit after <Arduino.h> (which defines the board macro) and before platform.h
// (which is guarded by it) - do not move it.
//
// Find Arduino's spelling for a board with:
//   arduino-cli board details -b <fqbn> --show-properties | grep '^build.board='
// and the macro is ARDUINO_<that>. scripts/arduino_compile.bash checks the two agree.
//
// Note LilyGo T3-S3 and T-Beam each expose a "Revision" radio menu in the IDE, and every option
// sets a DIFFERENT build.board - hence the lists. Collapsing them to one macro here is why
// platform.h can carry a single guard per env.

// NodeMCU-32S - same name, different case
#if defined(ARDUINO_NODEMCU_32S) && !defined(ARDUINO_NodeMCU_32S)
  #define ARDUINO_NodeMCU_32S
#endif
// Heltec WiFi LoRa 32 V3 - same name, different case
#if defined(ARDUINO_HELTEC_WIFI_LORA_32_V3) && !defined(ARDUINO_heltec_wifi_lora_32_V3)
  #define ARDUINO_heltec_wifi_lora_32_V3
#endif
// Heltec WiFi LoRa 32 V4 - same again (examples/gps/boards/ gives PlatformIO the lowercase one)
#if defined(ARDUINO_HELTEC_WIFI_LORA_32_V4) && !defined(ARDUINO_heltec_wifi_lora_32_V4)
  #define ARDUINO_heltec_wifi_lora_32_V4
#endif
// LilyGo T3-S3 - Arduino says LILYGO_T3_S3, or LILYGO_T3S3_<radio> once a Revision is picked
#if !defined(ARDUINO_LILYGO_T3_S3_V1_X) && ( \
     defined(ARDUINO_LILYGO_T3_S3)         || defined(ARDUINO_LILYGO_T3S3_SX1262) \
  || defined(ARDUINO_LILYGO_T3S3_SX1276)   || defined(ARDUINO_LILYGO_T3S3_SX1278) \
  || defined(ARDUINO_LILYGO_T3S3_SX1280)   || defined(ARDUINO_LILYGO_T3S3_SX1280PA) \
  || defined(ARDUINO_LILYGO_T3S3_LR1121) )
  #define ARDUINO_LILYGO_T3_S3_V1_X
#endif
// T-Beam - Arduino says TBeam, or TBEAM_USE_RADIO_<radio> once a Revision is picked
#if !defined(ARDUINO_T_Beam) && ( \
     defined(ARDUINO_TBeam)                   || defined(ARDUINO_TBEAM_USE_RADIO_SX1262) \
  || defined(ARDUINO_TBEAM_USE_RADIO_SX1276)  || defined(ARDUINO_TBEAM_USE_RADIO_SX1278) \
  || defined(ARDUINO_TBEAM_USE_RADIO_SX1280)  || defined(ARDUINO_TBEAM_USE_RADIO_SX1268) )
  #define ARDUINO_T_Beam
#endif

#ifndef PLATFORMIO // Defined automatically on PlatformIO
  // platform.h holds the defines that, on PlatformIO, come from platformio.ini.
  // __has_include because it is only *reachable* on ESP32: that core adds the sketch directory
  // to the include path ("-I{build.source.path}" in compiler.cpreprocessor.flags) so a library
  // header like this one can find it. ESP8266's core does not, and has no way for an IDE user to
  // add it - so there the same defines arrive instead from <sketch>.ino.globals.h, which the
  // ESP8266 core copies into the build and force-includes (-include) into every translation
  // unit, library sources included. In an example that file just #includes platform.h, so both
  // chips get the same settings from one file. So not finding platform.h here is expected on
  // ESP8266, not an error - it has already arrived, and its include guard makes this a no-op.
  //
  // An example ships that file as X_<sketch>.ino.globals.h and an ESP8266 IDE user removes the X_:
  // the core only accepts the one filename, and arduino-cli drops any folder holding a
  // <sketch>.ino* file from File > Examples. system/frugal.cpp #errors if it is not done.
  #if __has_include("platform.h")
    #include "platform.h"
  #endif
  // The Arduino IDE counterpart of platformio-secrets-local.ini: the enrolment secret, and which
  // server this build is for, as #defines - e.g.
  //   #define SYSTEM_MQTT_ENROL_SECRET "..."   (the dashboard's Nodes card prints the value)
  // Not generated and never committed (*-local.h is in .gitignore). platform.h cannot hold these:
  // it is generated from the committed platformio.ini, so it only ever has the empty default.
  // Must come before the #ifndef defaults below. A generated platform.h includes it itself, and
  // says so with FRUGAL_IOT_SECRETS_CHECKED: that is what lets ESP8266 find it, as platform.h is
  // read there from the build's copy of the sketch folder. Otherwise it is found the same way as
  // platform.h, so on ESP32 only.
  #if !defined(FRUGAL_IOT_SECRETS_CHECKED) && __has_include("platform-secrets-local.h")
    #include "platform-secrets-local.h"
  #endif
#endif

#include "defaults.h" // Auto generated file of parameter defaults

#if !defined(PLATFORMIO)
  // On Arduiono do not have platformio.ini so presume these standards
  // TO-ADD-SENSOR TO-ADD-CONTROL TO-ADD-ACTUATOR TO-ADD-SYSTEm
  #define CONTROL_BLINKEN_DEBUG
  #define CONTROL_LOGGERFS_DEBUG
  #define SENSOR_AHT_DEBUG
  #define SENSOR_ENS160_DEBUG
  #define SENSOR_LOADCELL_DEBUG
  #define SENSOR_MS5803_DEBUG
  #define SENSOR_SHT_DEBUG
  #define SYSTEM_DISCOVERY_DEBUG
  #define SYSTEM_FRUGAL_DEBUG
  #define SYSTEM_FS_DEBUG
  #define SYSTEM_MQTT_DEBUG
  #define SYSTEM_TIME_DEBUG
  #define SYSTEM_POWER_DEBUG
  #define SYSTEM_WIFI_DEBUG
#endif

// Value meaning "no GPIO" wherever a pin is optional - power pins, RS485 direction pins etc.
// Pins are held as uint8_t, so this is the one value that cannot be a real GPIO number.
#ifndef PIN_NONE
  #define PIN_NONE 0xFF
#endif

#define MQTT_RETAIN true
#define MQTT_DONT_RETAIN false
#define MQTT_QOS_NONE 0
#define MQTT_QOS_ATLEAST1 1
#define MQTT_QOS_EXACTLY1 2

#ifndef SYSTEM_FRUGAL_ORG
  #define SYSTEM_FRUGAL_ORG "dev"
#endif
#ifndef SYSTEM_FRUGAL_PROJECT
  #define SYSTEM_FRUGAL_PROJECT "developers"
#endif
#ifndef SYSTEM_MQTT_HOST
  #define SYSTEM_MQTT_HOST "frugaliot.naturalinnovation.org"
#endif
/*
 * The enrolment secret, which a node presents once to be issued its own broker credential. Set it
 * in platformio.ini, not in the sketch - the dashboard's Nodes card prints the line to paste - so
 * that a secret does not end up committed in source shared between builds.
 *
 * Empty by default rather than a compile error, because a node flashed with no secret is a case the
 * server handles: it is refused, appears on that same Nodes card as "Failed" with the address it
 * asked from, and an administrator can approve it from there. A build error would be clearer but
 * would also remove the only way to admit a node whose secret has been withdrawn.
 */
#ifndef SYSTEM_MQTT_ENROL_SECRET
  #define SYSTEM_MQTT_ENROL_SECRET ""
#endif

// The old way of defining userid and password, deprecated with 2.0.0
#ifndef SYSTEM_MQTT_PASSWORD
  #define SYSTEM_MQTT_PASSWORD "public"
#endif    
#ifndef SYSTEM_MQTT_USER
  #define SYSTEM_MQTT_USER SYSTEM_FRUGAL_ORG
#endif    


// TO_ADD_SENSOR - a sensor that talks Modbus over RS485 pulls in the bus classes by
// defining its slave id; see system/modbus.h
// Sensor_UltrasonicModbus is enabled by its slave id because there is one of them; Sensor_SoilModbus
// has one instance per irrigation sector on the same bus, so its ids are constructor arguments
// and a plain WANT flag turns the class on.
#if defined(SENSOR_ULTRASONIC_SLAVE_ID) || defined(SENSOR_SOILMODBUS_WANT)
  #define SYSTEM_MODBUS_WANT
#endif

// TO_ADD_SENSOR - add in appropriate line below depending on superclass
// (there is no SENSOR_HT_DEBUG any more - Sensor_HT is gone, and the temperature/humidity
// sensors that used to share it now extend Sensor directly, so each lists itself below)
#if defined(SENSOR_HCSR04_DEBUG) || defined(SENSOR_A01NYUB_DEBUG)
  #define SENSOR_ULTRASONIC_DEBUG // The shared base class's own debug output
#endif
#if defined(SENSOR_BME280_DEBUG) || defined(SENSOR_BMP280_DEBUG)
  #define SENSOR_BMX280_DEBUG // One implementation for both chips - either flag turns it on
#endif
#if defined(SENSOR_DS18B20_DEBUG)
  #define SYSTEM_ONEWIRE_DEBUG // The scan and the probe matching live on the bus, and are most of what there is to see
#endif
#if defined(SENSOR_BATTERY_DEBUG) || defined(SENSOR_SOIL_DEBUG) || defined(SENSOR_DO_DEBUG)
  #define SENSOR_ANALOG_DEBUG
#endif
#if defined(SENSOR_ANALOG_DEBUG) 
  #define SENSOR_UINT16_DEBUG
#endif
#if defined(SENSOR_ANALOG_DEBUG) || defined(SENSOR_ULTRASONIC_DEBUG)
  #define SENSOR_SAMPLED_DEBUG // Sensor_Sampled's median loop - frames each subclass's per-reading output
#endif
#if defined(SENSOR_BH1750_DEBUG) || defined(SENSOR_LOADCELL_DEBUG) || defined(SENSOR_RAIN_DEBUG) || defined(SENSOR_SAMPLED_DEBUG) || defined(SENSOR_ULTRASONIC_DEBUG) || defined(SENSOR_HCSR04_DEBUG) || defined(SENSOR_A01NYUB_DEBUG)
  #define SENSOR_FLOAT_DEBUG
#endif
#if defined(SENSOR_UINT16_DEBUG) || defined(SENSOR_FLOAT_DEBUG) || defined(SENSOR_SHT_DEBUG) || defined(SENSOR_DHT_DEBUG) || defined(SENSOR_BMX280_DEBUG) || defined(SENSOR_BME680_DEBUG) || defined(SENSOR_AHT_DEBUG) || defined(SENSOR_ENS160_DEBUG) || defined(SENSOR_GPS_DEBUG) || defined(SENSOR_INA219_DEBUG) || defined(SENSOR_SOILMODBUS_DEBUG) || defined(SENSOR_DS18B20_DEBUG) || defined(SENSOR_SDS011_DEBUG) || defined(SENSOR_HM3301_DEBUG)
  #define SENSOR_DEBUG // Only used for ANY_DEBUG below
#endif



//  TO_ADD_ACTUATOR - add in appropriate line below depending on superclass
#if defined(ACTUATOR_DIGITAL_EXPANDER_DEBUG)
  #define SYSTEM_TCA9534_DEBUG // The chip's writes are most of what there is to see
#endif
#if defined(ACTUATOR_RELAY_DEBUG) || defined(ACTUATOR_LEDBUILTIN_DEBUG) || defined(ACTUATOR_DIGITAL_EXPANDER_DEBUG)
  #define ACTUATOR_DIGITAL_DEBUG
#endif
#if defined(ACTUATOR_DIGITAL_DEBUG) || defined(ACTUATOR_LCD_DEBUG) || defined(ACTUATOR_OLED_DEBUG) 
  #define ACTUATOR_DEBUG
#endif

// TO_ADD_CONTROL
// TODO-110 when IO moved to base.cpp; SYSTEM_FS wont need CONTROL

// TODO_ADD_SYSTEM
#if defined(SYSTEM_LOGGER_DEBUG)
  #define SYSTEM_TIME_DEBUG
  #define SYSTEM_FS_DEBUG
#endif
#if defined(CONTROL_LOGGERFS_DEBUG) || defined(CONTROL_GSHEETS_DEBUG)
  #define CONTROL_LOGGER_DEBUG 
#endif
#if defined(CONTROL_BLINKEN_DEBUG) || defined(CONTROL_HYSTERESIS_DEBUG) || defined(CONTROL_LOGGER_DEBUG) 
  #define CONTROL_DEBUG
#endif
// TO_ADD_SYSTEM - there is no class hierarchy
#if defined(SYSTEM_WIFI_DEBUG) || defined(SYSTEM_MQTT_DEBUG) || defined(SYSTEM_DISCOVERY_DEBUG) || defined(SYSTEM_OTA_DEBUG) || defined(SYSTEM_LORA_DEBUG) || defined(SYSTEM_FS_DEBUG) || defined(SYSTEM_TIME_DEBUG) || defined(SYSTEM_SPI_DEBUG) || defined(SYSTEM_LORAMESHER_DEBUG) || defined(SYSTEM_MESSAGE_DEBUG) || defined(SYSTEM_MDNS_DEBUG) || defined(SYSTEM_MODBUS_DEBUG) || defined(SYSTEM_POWER_DEBUG) || defined(SYSTEM_ONEWIRE_DEBUG) || defined(SYSTEM_FRUGAL_LOOP_DEBUG)
  #define SYSTEM_DEBUG
#endif

#if defined(SENSOR_DEBUG) || defined(ACTUATOR_DEBUG) || defined(CONTROL_DEBUG) || defined(SYSTEM_DEBUG)
  #define ANY_DEBUG
#endif 
// TO_ADD_BOARD
// Note for lolin_c3_pico we are using lolin_c3_mini which seems correct except for RGB_BUILTIN not being defined
// 
// Board names in e.g. ~/.platformio/platforms/espressif32/boards/lolin_c3_mini.json
// ARDUINO_LOLIN_C3_MINI ARDUINO_LOLIN_S2_MINI ARDUINO_ESP8266_WEMOS_D1MINI ARDUINO_ESP8266_WEMOS_D1MINIPRO ARDUINO_ESP8266_ESP01
// These boards use a more generic board definition so need defining in platformio.dev
// LilyGo HiGrow uses esp32dev which defines ARDUINO_ESP32_DEV TODO-140 define something
// Sonoff uses sonoff_basic which defines ARDUINO_ESP8266_SONOFF_BASIC
// ttgo-lora32-v21 defines ARDUINO_TTGO_LoRa32_v21new; but also need whether SX1276 or SX1278 so TODO-140 define that
// And in the arduino core code ESP32 or ESP8266
//
// And in sdkconfig.h which is included by <Arduino.h> 
// CONFIG_IDF_TARGET_ESP32C3 etc
// CONFIG_IDF_TARGET or CONFIG_ARDUINO_VARIANT = esp32c3 etc
//
// Amd in pins_arduino.h 
// LED_BUILTIN; uart TX RX; i2c SDA SCL; spi SS MOSI MISO SCK; 
// 

// shields compatible with D1 and its ESP8266 not C-pico which has same pin layout but different availability esp of analog
// Note there are at least three versions 
// V2 (Green - long - has SPI socket, battery;
// V3 Blue with external antennea
// V4 With I2C but no external antenna

#if defined(ARDUINO_ESP8266_WEMOS_D1MINILITE) || defined(ARDUINO_ESP8266_WEMOS_D1MINIPRO) || defined(ARDUINO_ESP8266_WEMOS_D1MINI) || defined(ARDUINO_ESP8266_WEMOS_D1WROOM02) || defined(ARDUINO_ESP8266_WEMOS_D1R1)
  #define ESP8266_D1
#endif

// Difference between SX1276 and SX1278 based boards is by defined SYSTEM_LORAMESHER_MODULE in platformio.ini
#if defined(ARDUINO_TTGO_LoRa32_v21new) || defined(ARDUINO_TTGO_LoRa32_v2) || defined(ARDUINO_TTGO_LoRa32_V1)
  #define ARDUINO_TTGO_LoRa32
#endif

// Define boards which have LoRa and should include LoRaMesher automatically
// was defined(SYSTEM_LORAMESHER_FREQUENCY) // but that is a touch tricky to convert for arduino IDE
#if defined(ARDUINO_TTGO_LoRa32) || defined(ARDUINO_LILYGO_T3_S3_V1_X) || defined(ARDUINO_heltec_wifi_lora_32_V3) || defined(ARDUINO_T_Beam) || defined(ARDUINO_heltec_wifi_lora_32_V4) || defined(ARDUINO_FIOT03)
  #define SYSTEM_LORAMESHER_WANT
#endif


// To specify a language (for the WiFi portal) #define all the ones you want, otherwise it supports the _ALL lsit which is currerntly EN, NL, DE, ID 
#if \
   !defined LANGUAGE_EN \
&& !defined LANGUAGE_NL \
&& !defined LANGUAGE_DE \
&& !defined LANGUAGE_ID
    #define LANGUAGE_ALL
#endif

// Setting a node over USB serial (system/serialconfig.h). On unless SYSTEM_SERIALCONFIG_NOT, and it
// starts Serial even without ANY_DEBUG, which is what lets a production build be configured.
#if !defined(SYSTEM_SERIALCONFIG_NOT) && !defined(SYSTEM_SERIALCONFIG_WANT)
  #define SYSTEM_SERIALCONFIG_WANT
#endif

// Always defined currently,
#define SYSTEM_WIFI_WANT  // currently always wanted

// Define boards which have built in OLED and should include automatically
#ifndef ACTUATOR_OLED_WANT
  #if defined(ARDUINO_TTGO_LoRa32) || defined(ARDUINO_LILYGO_T3_S3_V1_X) || defined(ARDUINO_heltec_wifi_lora_32_V3) || defined(ARDUINO_heltec_wifi_lora_32_V32) || defined(ARDUINO_heltec_wifi_lora_32_V4) || defined(OLED_SDA)
    #define ACTUATOR_OLED_WANT
  #endif
#endif

// We test BUTTON_BUILTIN which is defined in all sorts of ways, add here. 
#ifndef BUTTON_BUILTIN
  #if defined(ARDUINO_heltec_wifi_lora_32_V3)
    #define BUTTON_BUILTIN (0)
  #elif defined(ARDUINO_LILYGO_T3_S3_V1_X) // e.g. lilygo_t3_s3_sx127x which defines BUTTON_1 as a const so can't test that
    #define BUTTON_BUILTIN BUTTON_1
  #endif
#endif

// Frugal-IoT sensor board V0.2 (frugal_iot_sensor_v02, github.com/mitra42/frugal-iot-hw-sensor).
// Built on the stock esp32c3 variant (PlatformIO esp32-c3-devkitm-1, Arduino "ESP32C3 Dev Module");
// these are its differences from that variant. The LED (GPIO8, plain, LOW-on) is in actuator/ledbuiltin.h.
// Has to come before the I2C defaults below, and after platform.h, which defines ARDUINO_FIOT02 in the IDE.
#ifdef ARDUINO_FIOT02
  #ifndef I2C_SDA
    #define I2C_SDA 6               // J2 pin 2; pull-ups on 3V3_SW
  #endif
  #ifndef I2C_SCL
    #define I2C_SCL 7               // J2 pin 3
  #endif
  #ifndef SYSTEM_POWER0_PIN
    #define SYSTEM_POWER0_PIN 5     // nRAIL_EN: LOW = 3V3_SW on - every sensor, the I2C pull-ups and RS485
  #endif
  #if !defined(SENSOR_BATTERY_PIN) && !defined(SENSOR_BATTERY_NONE)
    #define SENSOR_BATTERY_PIN 3    // VBAT_SENSE
  #endif
  #ifndef SENSOR_BATTERY_VOLTAGE_DIVIDER
    #define SENSOR_BATTERY_VOLTAGE_DIVIDER 2 // 1M / 1M
  #endif
  #ifdef SYSTEM_MODBUS_WANT
    // RS485 (SP3485 fitted) on J3 pins 2 (A) / 3 (B). System_RS485 releases these pins in its
    // powerDown() - the transceiver is on 3V3_SW, which they would otherwise back-power.
    #ifndef SYSTEM_RS485_RX_PIN
      #define SYSTEM_RS485_RX_PIN 20
    #endif
    #ifndef SYSTEM_RS485_TX_PIN
      #define SYSTEM_RS485_TX_PIN 21
    #endif
    #ifndef SYSTEM_RS485_DE_PIN
      #define SYSTEM_RS485_DE_PIN 10  // HIGH = transmit; RE tied to DE; pulled to receive at reset
    #endif
    #ifndef SYSTEM_RS485_UART
      #define SYSTEM_RS485_UART Serial1 // Serial is the USB
    #endif
  #else
    /* Not using RS485: GPIO20/21 are UART0, which the ROM bootloader leaves as RX and a TX idling
     * HIGH. Through the transceiver's input diodes that held the "off" 3V3_SW rail at 2.28V in
     * deep sleep. See SYSTEM_RELEASE_PINS in system/power.h.
     */
    #ifndef SYSTEM_RELEASE_PINS
      #define SYSTEM_RELEASE_PINS 20, 21
    #endif
  #endif
  // Sensor inputs, not defaulted - set per sketch: SENS1 = GPIO0 (J2 pin 6, 4.7k pull-up fitted, e.g.
  // DS18B20), SENS2 = GPIO1 (J2 pin 9, 100nF filter fitted, e.g. analog soil), and spares on J13:
  // GPIO2 (strapping pin, must not be pulled low at reset) and GPIO4.
#endif

// Frugal-IoT LoRa board V0.3 (frugal_iot_v03, github.com/mitra42/frugal-iot-hw-lora), ESP32-S3-WROOM-1U-N4
// and an Ai-Thinker Ra-01SH (SX1262). Built on the stock esp32s3 variant (PlatformIO esp32-s3-devkitc-1,
// Arduino "ESP32S3 Dev Module") - these are its differences, from the board's DECISIONS.md L3/L19. The
// LED (GPIO21, LOW-on) is in actuator/ledbuiltin.h, the radio pins in system/loramesher.cpp.
#ifdef ARDUINO_FIOT03
  #ifndef I2C_SDA
    #define I2C_SDA 17              // J2 pin 2; pull-ups on 3V3_SW
  #endif
  #ifndef I2C_SCL
    #define I2C_SCL 18              // J2 pin 3
  #endif
  #ifndef SYSTEM_POWER0_PIN
    #define SYSTEM_POWER0_PIN 15    // nRAIL_EN: LOW = 3V3_SW on - sensors, I2C pull-ups and RS485. Not the radio
  #endif
  #if !defined(SENSOR_BATTERY_PIN) && !defined(SENSOR_BATTERY_NONE)
    #define SENSOR_BATTERY_PIN 6    // VBAT_SENSE
  #endif
  #ifndef SENSOR_BATTERY_VOLTAGE_DIVIDER
    #define SENSOR_BATTERY_VOLTAGE_DIVIDER 2 // R8/R9, 1M / 1M
  #endif
  #ifdef SYSTEM_MODBUS_WANT
    // RS485 (SP3485 fitted) on J3 pins 2 (A) / 3 (B), as on V0.2
    #ifndef SYSTEM_RS485_RX_PIN
      #define SYSTEM_RS485_RX_PIN 44
    #endif
    #ifndef SYSTEM_RS485_TX_PIN
      #define SYSTEM_RS485_TX_PIN 43
    #endif
    #ifndef SYSTEM_RS485_DE_PIN
      #define SYSTEM_RS485_DE_PIN 38  // HIGH = transmit; RE tied to DE
    #endif
    #ifndef SYSTEM_RS485_UART
      #define SYSTEM_RS485_UART Serial1 // Serial is the USB
    #endif
  #else
    // UART0 (GPIO43/44) idles as on V0.2, so would back-power the off 3V3_SW through the transceiver
    #ifndef SYSTEM_RELEASE_PINS
      #define SYSTEM_RELEASE_PINS 43, 44
    #endif
  #endif
  // Sensor inputs, not defaulted - set per sketch: SENS1 = GPIO4 (J2 pin 6, 4.7k pull-up fitted, e.g.
  // DS18B20), SENS2 = GPIO5 (J2 pin 9, 100nF filter fitted). Spares GPIO1, GPIO2 (J13 pins 6, 9) and
  // 36, 39, 41, 42, 47, 48 (J5). All the sensor and spare inputs are on ADC1, none are strapping pins.
#endif

// A number of sensors will want to default to the boards I2C, 
// But some boards have the pre-defined SDA and SCL wrong
// So .... these settings define I2C_SDA and I2C_SCL so that a library can be explicit about 
// using something other than the default
#if !((defined I2C_WIRE) && defined(I2C_SDA))
  #ifdef LILYGOHIGROW
    // TODO-115 note there could be conflicts with other use of I2C and the Wire.h header which I think is where "Wire" is defined
    // I think this is a lilygo specific thing - need to check with BH1750 on other boards
    #define I2C_SDA (25)
    #define I2C_SCL (26)
    #define I2C_WIRE Wire
  #elif defined(ARDUINO_LILYGO_T3_S3_V1_X)
    // The T2_S3 has a small pair of connectors, same form factor as Lolin but different pins, using SDA1=10 SCL1=21 or SDA=TX=43 SCL=RX=44
    #define I2C_WIRE Wire // Use Wire1 for the OLED
    #define I2C_SDA TX // 43
    #define I2C_SCL RX  // 44
    // Cant get it to work on this socket, read somewhere about board surgery (resistor removal or addition) required but cant find the reference now
    //#define I2C_SDA SDA1 // 10
    //#define I2C_SCL SCL1  // 21
  #else // confirmed for ARDUINO_TTGO_LoRa32_v2, ARDUINO_TTGO_LoRa32_v21new, ARDUINO_LOLIN_S2_MINI
    // Use system defined ones
    #ifndef I2C_WIRE
      #define I2C_WIRE Wire
    #endif
    #ifndef I2C_SDA
     #define I2C_SDA SDA
    #endif
    #ifndef I2C_SCL
      #define I2C_SCL SCL
    #endif
  #endif
#endif


// Pin definitions that should really be in the variant files could submit PR
#ifdef ARDUINO_SONOFF_BASICR4 // Uses the stock esp32c3 variant; its own is in examples/sonoff/variants
  #define BUILTIN_BUTTON 9
  #define BUTTON_BUILTIN 9
  #define RELAY_BUILTIN 4
#endif
#ifdef ARDUINO_LOLIN_S2_MINI
  #define BUILTIN_BUTTON 0 // This is GPIO0, on pin 5, 
#endif
#ifdef ARDUINO_C3_OLED_72x40
  #define BUILTIN_BUTTON 9
  // Its antenna is badly matched: at full power the router hears nothing back (disconnect reason 2,
  // AUTH_EXPIRE, at -72) and the AP is invisible even close up. Lower power, as the SuperMini also needs.
  // Override in platformio.ini, e.g. -D SYSTEM_WIFI_TX_POWER=WIFI_POWER_11dBm, if this is not enough or too much.
  #ifndef SYSTEM_WIFI_TX_POWER
    #define SYSTEM_WIFI_TX_POWER WIFI_POWER_8_5dBm
  #endif
#endif

// 802.11 LR (docs/MESSAGE_ROUTING.md) is only used by ESP-NOW, and the ESP32-C2 has none
#ifdef SYSTEM_WIFI_LR_WANT
  #ifndef SYSTEM_ESPNOW_WANT
    #error "SYSTEM_WIFI_LR_WANT only changes how ESP-NOW sends - it needs SYSTEM_ESPNOW_WANT"
  #endif
  #if defined(CONFIG_IDF_TARGET_ESP32C2) && CONFIG_IDF_TARGET_ESP32C2
    #error "SYSTEM_WIFI_LR_WANT: the ESP32-C2 has no 802.11 LR"
  #endif
#endif

#endif // _SETTINGS_H
