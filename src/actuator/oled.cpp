/* Frugal IoT - OLED Display hanler
 * This is a port of code from demo for TTGO Lora board - expand as needed
 * 
 * See https://github.com/mitra42/frugal-iot/issues/149
 * 
 */
#include "_settings.h"
#include <Wire.h>
#ifdef ACTUATOR_OLED_WANT
#include "actuator/oled.h"
//Libraries for OLED Display
#include <Adafruit_GFX.h>
#if defined(ACTUATOR_OLED_IS_SSD1306) || defined(OLED_IS_HW675)
  #include <Adafruit_SSD1306.h>
#elif defined(ACTUATOR_OLED_IS_SSD1327)
  #include <Adafruit_SSD1327.h>
  #include <SPI.h>
#else
  #error have not defined OLED chip driver
#endif

// Note these are RELATIVE to the offset in the .h file
#define TEST_X 0
#define TEST_Y 0
#define TEST_WIDTH (ACTUATOR_OLED_WIDTH-ACTUATOR_OLED_OFFSET_X) // ACTUATOR_OLED_WIDTH 66 too small
#define TEST_HEIGHT (ACTUATOR_OLED_HEIGHT-ACTUATOR_OLED_OFFSET_Y) // ACTUATOR_OLED_HEIGHT


Actuator_OLED::Actuator_OLED(TwoWire* wire)
: System_Base("oled", "OLED"),
  #if defined(ACTUATOR_OLED_IS_SSD1306) || defined(OLED_IS_HW675)
    display(ACTUATOR_OLED_WIDTH, ACTUATOR_OLED_HEIGHT, wire, OLED_RST_X)
  #elif defined(ACTUATOR_OLED_IS_SSD1327) && defined(ACTUATOR_OLED_SPI_CS)
    // Hardware SPI. dc/rst/cs come from build flags because no board has one of these built in.
    display(ACTUATOR_OLED_WIDTH, ACTUATOR_OLED_HEIGHT, &SPI, ACTUATOR_OLED_SPI_DC, ACTUATOR_OLED_SPI_RST, ACTUATOR_OLED_SPI_CS)
  #elif defined(ACTUATOR_OLED_IS_SSD1327)
    display(ACTUATOR_OLED_WIDTH, ACTUATOR_OLED_HEIGHT, wire, OLED_RST_X) // I2C SSD1327
  #else
    #error have not defined how to construct the OLED driver for this chip
  #endif
  , wire(wire) // After display, which is declared first - display is passed the parameter, not the member
{}

void Actuator_OLED::setup() {
  System_Base::setup();

  // TODO experimenting for heltec - parameterize this 
  // TODO move to use standard power mechanism
  #ifdef OLED_ENABLE_LOW //  e.g. Heltec Lora Wifi V3
    pinMode(OLED_ENABLE_LOW,OUTPUT);
    digitalWrite(OLED_ENABLE_LOW,LOW); // This is on heltec v3, note v3.2 wants it high
    //delay(20);
  #endif
  #ifdef OLED_ENABLE_HIGH // e.g. Heltec Lora Wifi V3.2
    pinMode(OLED_ENABLE_HIGH,OUTPUT);
    digitalWrite(OLED_ENABLE_HIGH,HIGH); // This is on heltec v3, note v3.2 wants it high
    //delay(20);
  #endif
  // Nothing to read from disk so not calling readConfigFromFS 
  // Setup code here, if needed
  // defined() as well as the value test: an SPI SSD1327 has no OLED_RST_X at all (its reset is a
  // constructor argument), and an undefined macro evaluates to 0 here, which is != -1 - so
  // without the guard this block would compile on exactly the configuration that lacks the pin.
  #if defined(OLED_RST_X) && (OLED_RST_X != -1) // If OLED_RST is defined, use it (e.g. on ARDUINO_TTGO_LoRa32_V1)
    //reset OLED display via software
    pinMode(OLED_RST_X, OUTPUT);
    digitalWrite(OLED_RST_X, LOW);
    delay(20);
    digitalWrite(OLED_RST_X, HIGH);
  #endif 
    //initialize OLED
  //Serial.printf("Wire pointer: %p, Wire1 address: %p\n", wire, &Wire1);
  #if defined(ACTUATOR_OLED_IS_SSD1327)
    #if defined(ACTUATOR_OLED_SPI_CS)
      SPI.begin(ACTUATOR_OLED_SPI_SCLK, -1, ACTUATOR_OLED_SPI_MOSI, ACTUATOR_OLED_SPI_CS); // No MISO - write only
      const bool ok = display.begin(0, false); // i2caddr ignored on SPI; reset handled by the rst pin
    #else
      wire->begin(OLED_SDA, OLED_SCL);
      address = findAddress();
      static const uint8_t addresses[] = ACTUATOR_OLED_I2C_ADDRESSES;
      const bool ok = display.begin(address ? address : addresses[0]) && address; // begin() anyway - see the SSD1306 case
    #endif
    if (!ok) {
      setupFailed();
    }
  #elif defined(ACTUATOR_OLED_IS_SSD1306) || defined(OLED_IS_HW675)
    wire->begin(OLED_SDA, OLED_SCL); // Note that on ARDUINO_TTGO_LoRa32_V1, this is NOT the hardware I2C pins on ESP32
    address = findAddress();
    static const uint8_t addresses[] = ACTUATOR_OLED_I2C_ADDRESSES;
    // begin() even when nothing answered, at the first candidate: it allocates the buffer every control
    // draws into, so skipping it would crash them rather than leave a blank panel.
    // ALso worth trying SSD1306_EXTERNALVCC to see if get better contrast but on some OLEDs (HW675) just blanks it
    if (!display.begin(SSD1306_SWITCHCAPVCC, address ? address : addresses[0], false, false) || !address) {
      setupFailed();
    } else {
      #if defined(OLED_IS_HW675) // Untested on regular SSD1306
        display.ssd1306_command(SSD1306_SETCONTRAST);
        display.ssd1306_command(0xFF); // Maximum brightness (default is 0xCF)
        display.ssd1306_command(SSD1306_SETCOMPINS);
        display.ssd1306_command(0x12); // Alternative COM config; library sends 0x02 for height!=64, but 40-row panels may need 0x12
      #endif
    }
  #else
    #error have not defined how to start the OLED driver for this chip
  #endif
  // Some pretty boring default settings.
  display.setTextColor(OLED_FG); // Portable - "white" is 1 on an SSD1306 and 0xF on an SSD1327
  display.setTextSize(1);
  display.setCursor(0, 0); // OLED_Offset maps (0,0) to first visible pixel via ACTUATOR_OLED_OFFSET_X/Y
  #ifdef ACTUATOR_OLED_DEBUG
    // Use this diagnostic to check if writing display, but the HELLO is turning up in non-readable part
    // If still dark: The 72×40 physical pixels are probably on a part of the controller that needs SSD1306_SETMULTIPLEX = 39 (for 40 rows), not 63 (for 64 rows). The Adafruit library uses SETCOMPINS = 0x12 (interleaved COM config) when height=64, but a 40-row panel typically needs SETCOMPINS = 0x02 (sequential). As a quick test, change ACTUATOR_OLED_HEIGHT 64 → 32 in actuator_oled.h:81 — that switches the library to sequential COM config and SETMULTIPLEX=31, which is closer to what a 40-row panel needs.
    display.fillScreen(OLED_FG);
    delay(500);

    // Useful sometimes to create a flash to off between old state and new write when debugging
    display.clearDisplay();
    display.display();
    delay(500);

    // Write HELLO 
    display.println("HELLO");

    // Draw a box across the screen, this helps adjust width,height and offsets
    drawXbox(TEST_X,TEST_Y, TEST_X+TEST_WIDTH-1, TEST_Y+TEST_HEIGHT-1, OLED_FG);    
  #endif
  #ifdef ACTUATOR_OLED_DEBUG
    Serial.println("Written to OLED");
  #endif
  display.display();
}

/* The address of the panel - see ACTUATOR_OLED_I2C_ADDRESS in oled.h. A zero length write, which the
 * ESP32 core logs only at log_v, so an empty candidate costs no error line. Not System_I2C_Bus::ack():
 * that bus is begun on I2C_SDA/I2C_SCL, and a built-in panel is often on its own pins and Wire1.
 */
#if !(defined(ACTUATOR_OLED_IS_SSD1327) && defined(ACTUATOR_OLED_SPI_CS)) // No address on SPI
uint8_t Actuator_OLED::findAddress() {
  static const uint8_t addresses[] = ACTUATOR_OLED_I2C_ADDRESSES;
  uint8_t found = 0;
  for (const uint8_t a : addresses) {
    if (!found) {
      wire->beginTransmission(a);
      if (wire->endTransmission() == 0) {
        found = a;
      }
    }
  }
  if (!found) {
    Serial.print(id); Serial.print(F(": no display found at"));
    for (const uint8_t a : addresses) {
      Serial.print(F(" 0x")); Serial.print(a, HEX);
    }
    Serial.print(F(" on SDA=")); Serial.print(OLED_SDA); Serial.print(F(" SCL=")); Serial.print(OLED_SCL);
    Serial.println(F(" - check wiring, power and the address jumper"));
  }
  #ifdef ACTUATOR_OLED_DEBUG
    if (found) {
      Serial.print(id); Serial.print(F(": display at 0x")); Serial.println(found, HEX);
    }
  #endif
  return found;
}
#endif // not SPI

// Two functions useful for debugging when cannot use Serial
void Actuator_OLED::debug(const bool clear, const uint row, const char* s) {
    if (clear) { display.clearDisplay(); 
      UBaseType_t uxHighWaterMark;
      uxHighWaterMark = uxTaskGetStackHighWaterMark( NULL );
      display.setCursor(0,0);
      display.print(uxHighWaterMark);
    }

    display.setCursor(0,row);
    display.setTextSize(1);
    display.print(s);
    display.display();
}
void Actuator_OLED::debug(const bool clear, const uint row, const uint n) {
    if (clear) { display.clearDisplay(); }
    display.setCursor(0,row);
    display.setTextSize(1);
    display.print(n);
    display.display();
}
/* UTF-8 characters the built-in font has a glyph for. The font is CP437, not UTF-8, so anything
 * beyond ASCII in a sketch's source would otherwise draw as one unrelated glyph per byte.
 * The glyph is one less than CP437's code, because unless cp437(true) is set Adafruit_GFX shifts
 * every code >= 176 up by one. Add a row to handle another character.
 */
static const struct { const char* utf8; uint8_t glyph; } oledGlyphs[] = {
  { "\xC2\xB0", 0xF7 }, // ° degree
};

// Print a UTF-8 string at the cursor, using the font's glyph for anything in oledGlyphs
void Actuator_OLED::printUTF8(const char* s) {
  while (*s) {
    size_t len = 0;
    for (const auto& g : oledGlyphs) {
      const size_t n = strlen(g.utf8);
      if ((len == 0) && (strncmp(s, g.utf8, n) == 0)) {
        display.write(g.glyph);
        len = n;
      }
    }
    if (len == 0) { // Not in the table - pass the byte through
      display.write(*s);
      len = 1;
    }
    s += len;
  }
}

void Actuator_OLED::drawXbox(const int16_t x0, const int16_t y0, const int16_t x1, const int16_t y1, const uint16_t color) {
    // Uses its own `color` argument, which it previously ignored in favour of WHITE - a
    // SSD1306-only macro, and the one caller passes the foreground colour anyway
    display.drawLine(x0, y0, x1, y1, color);
    display.drawLine(x0, y0, x1, y0, color);
    display.drawLine(x0, y0, x0, y1, color);
    display.drawLine(x0, y1, x1, y1, color);
    display.drawLine(x1, y0, x1, y1, color);
    display.drawLine(x0, y1, x1, y0, color);
}

/* May incorporate some of the following to get lines */
#ifdef NOTUSEDYET
  void drawThickLine(Adafruit_SSD1306& d, int x0, int y0, int x1, int y1, uint8_t thickness, uint16_t color) {
    for (int i = -(thickness / 2); i <= thickness / 2; i++) {
        // offset perpendicular to the line direction
        bool steep = abs(y1 - y0) > abs(x1 - x0);
        if (steep) {
            d.drawLine(x0 + i, y0, x1 + i, y1, color);
        } else {
            d.drawLine(x0, y0 + i, x1, y1 + i, color);
        }
    }
  }
  or 
  / Horizontal bar of height `thickness`:
  display.fillRect(x, y - thickness/2, length, thickness, WHITE);
#endif
#endif // ACTUATOR_OLED_WANT'

