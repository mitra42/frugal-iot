// Deep Sleep issues: as Actuator_Digital - the pin is held if preserveDuringSleep is set, which it is by default.
/* Frugal IoT - LED control 
 *
 * LEDs have some historical problems, and legacy bugs so some of this code may look weird, 
 * please be careful about un-weirding it if you do not have all the options to test on.
 * 
 * Using RBB_BUILTIN as the indicator of whether its RGB or not and using that for calls to neopixelwrite or rgbLedWrite
 * Using LED_BUILTIN for the digital pin and calls to digitalWrite
 * Use RGB_BRIGHTNESS as default brightness typically set to around 64 on bright LEDs
 * If ACTUATOR_LEDBUILTIN_INVERT is defined then digital output inverted (SONOFF-R2 and ESP8266-D1)
 * 
 * Note that for RGB Leds LED_BUILTIN=RGB_BUILTIN and is set to a higher value 
 *
 * ODDITIES KNOWN AND HOW CORRECTED
 * lolin_c3_pico board definition is missing - its provided in boards/ and defines LED_BUILTIN=RGB_BUILTIN=29 (7+SOC_GPIO_PIN_COUNT)
 * ITEAD_ARDUINO_ESP8266_SONOFF_BASIC SONOFF and ESP8266_D1 are inverted - 1 is off, 0 is on // TODO-141 confirm
 * Some legacy boards (Arduino Uno?) define BUILTIN_LED instead
 * 
 * Expect from platformio.ini
 * ACTUATOR_LEDBUILTIN_DEBUG - if want detailed debugging - needed surprisingly often given oddities.
 *
 * Outout from .h 
 *
 * KNOWN PINS For reference the LED is on the following pins for boards we have been working with .... 
 * TODO-ADD-BOARD please check and add below
 * Digital: ARDUINO_LOLIN_S2_MINI (15) TODO check); ARDUINO_TTGO_LoRa32 (25);
 * Inverted Digital: Sonoff: 13 (TODO-CHECK THEN DEFINE BELOW); esp8266-D1 (2); 
 * RGB: LILYGOHIGROW: 18 - but have not been able to get it to work 
 */

#ifndef ACTUATOR_LEDBUILTIN_H
#define ACTUATOR_LEDBUILTIN_H

/*
 * Sonoff: 13   
 * D1-mini and D1-mini-pro: 2 
*/

#include "actuator/digital.h" // for class Actuator_Digital

// On some older boards - esp Arduino Uno LED_BUILTIN is not defined but BUILTIN_LED=13, *but* is a constant so does not show up with ifdef
#if !defined(LED_BUILTIN) && defined(BUILTIN_LED)
  // May put a board test in here if find this is problematic on boards with no LED_BUILTIN defined because there is no LED
  #define LED_BUILTIN BUILTIN_LED // BUILTIN_LED probably a constant
#endif

#if defined(LILYGOHIGROW)
  #define LED_BUILTIN 18 // TODO test if this actually works - see notes that have failed - also try as Neopixel 
  //#define LED_BUILTIN 18+SOC_GPIO_PIN_COUNT // TODO test if this actually works - see notes that have failed - also try as Neopixel 
  #define RGB_BUILTIN LED_BUILTIN
#endif

/* C3 with the 0.42" 72x40 OLED. Its env borrows the lolin_c3_pico variant for SDA/SCL/USB, and that
 * variant says the LED is a WS2812 on GPIO7 (LED_BUILTIN = RGB_BUILTIN = 7+SOC_GPIO_PIN_COUNT = 29).
 * This board has a plain blue LED on GPIO8 that LOW turns on - the same as the supermini. Without this
 * the node drove rgbLedWrite() at an LED that is not there, the real one never lit, and gpio_hold_dis(29)
 * put an IDF error in every boot log.
 */
#ifdef ARDUINO_C3_OLED_72x40
  #undef RGB_BUILTIN
  #undef LED_BUILTIN
  #define LED_BUILTIN 8
  #define ACTUATOR_LEDBUILTIN_INVERT
#endif

/* Sonoff Basic R4 - built on the stock esp32c3 variant, which says the LED is a WS2812 on GPIO8.
 * The R4 has a plain LED on GPIO6; ARDUINO_ESP32C3_DEV below makes it LOW-on, as before.
 */
#ifdef ARDUINO_SONOFF_BASICR4
  #undef RGB_BUILTIN
  #undef LED_BUILTIN
  #define LED_BUILTIN 6
#endif

/* Frugal-IoT sensor board V0.2 (ARDUINO_FIOT02) - also on the stock esp32c3 variant, whose LED is a
 * WS2812 on GPIO8. This board has a plain LED on GPIO8, LOW-on; ARDUINO_ESP32C3_DEV below inverts it.
 * Its other pins are in _settings.h.
 */
#ifdef ARDUINO_FIOT02
  #undef RGB_BUILTIN
  #undef LED_BUILTIN
  #define LED_BUILTIN 8
#endif

/* Frugal-IoT LoRa board V0.3 (ARDUINO_FIOT03) - on the stock esp32s3 variant, whose LED is a WS2812 on
 * GPIO48. This board has a plain LED on GPIO21, LOW-on. Its other pins are in _settings.h.
 */
#ifdef ARDUINO_FIOT03
  #undef RGB_BUILTIN
  #undef LED_BUILTIN
  #define LED_BUILTIN 21
  #define ACTUATOR_LEDBUILTIN_INVERT
#endif

/* Everything below needs LED_BUILTIN, and a board is allowed not to have one.
 *
 * This used to #error instead. Since the header is included unconditionally, that made an LED pin
 * mandatory on every board - yet System_Frugal only adds the actuator inside #ifdef LED_BUILTIN
 * and nothing else refers to it, so the requirement bought nothing and the only way past it was
 * to name a pin that does not exist. On a custom board that pin is likely to be doing something
 * else: on the FF-ESP32-OpenMPPT the obvious guess, GPIO 2, is its 1-Wire bus.
 */
#ifdef LED_BUILTIN

// Oddity - some digital boards are inverted 
// TODO-141 reconfirm this  - including checking definition of HIGH and LOW 
// Also check which pin SONOFF is on and make sure set somewhere as LED_BUILTIN probably wrong
// ARDUINO_ESP32C3_DEV is defined on SUPERMINI, but possibly other boards as well - may need to define something more spexific in platform.ini e.g. SUPERMINI
#if defined(ARDUINO_ESP8266_SONOFF_BASIC) || defined(ESP8266_D1) || defined(ARDUINO_ESP32C3_DEV)
  #define ACTUATOR_LEDBUILTIN_INVERT 
#endif

#ifdef ARDUINO_LOLIN_C3_PICO
  #ifdef NOLONGERNEEDED_COS_IN_VARIANT_FILE
    #undef LED_BUILTIN
    //static const uint8_t LED_BUILTIN = 7+SOC_GPIO_PIN_COUNT;
    #define BUILTIN_LED  LED_BUILTIN // backward compatibility
    #define LED_BUILTIN (7+SOC_GPIO_PIN_COUNT)  // allow testing #ifdef LED_BUILTIN
    #define RGB_BUILTIN LED_BUILTIN
    #define RGB_BRIGHTNESS 64
  #endif
  // Note this has to be defined in Platformio as required to compile rgbledwrite correctly
  //#define RGB_BUILTIN_LED_COLOR_ORDER LED_COLOR_ORDER_RGB // default (or GRB) is wrong TODO-131 get fixed in variant file
#endif

class Actuator_Ledbuiltin : public Actuator_Digital {
  // Actuator_Digital value is on/off for LED
  public: 
    Actuator_Ledbuiltin(const uint8_t p, uint8_t brightness = 255, const char* color = "0xFFFFFF");
    IN* defaultInput() override { return input; } // "on" - color and brightness are settings. See System_Base
  protected:
    void writeOutput(const bool on) override; // RGB or plain, inverted or not
    INuint16* brightness; // Brightness of LED  0-255  // TODO-INuint8
    #ifdef RGB_BUILTIN
      INcolor* color;
    #endif
};

#endif // LED_BUILTIN - board has no built-in LED, so no actuator and nothing to configure

#endif // ACTUATOR_LEDBUILTIN_H