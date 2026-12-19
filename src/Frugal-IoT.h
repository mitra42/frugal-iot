/* Frugal IoT - main .h file - includes all the others */

#include "_settings.h" // Load board definitions first

// Did the sketch's settings actually reach this build?
//
// On PlatformIO flags come straight from platformio.ini
// On Arduino IDE on ESP32 `platform.h` is on the include path
//
// On ESP8266 it requires a file `<sketch>.ino.globals.h` next to the .ino, which includes `platform.h`
// This file is in examples as `X_<sketch>.ino.globals.h` because Arduino IDE ignores an example if it 
// contains `<sketch>.ino.globals.h`. So on ESP8266 copy the example, and rename the file 
//
// Writing your own sketch? Copy an example's X_<sketch>.ino.globals.h beside your .ino, named
// <your sketch>.ino.globals.h, and put your settings in a platform.h beside it. Happy with the
// defaults, it can hold just:  #define FRUGAL_IOT_GLOBALS_FOUND

#if !defined(PLATFORMIO) && defined(ESP8266) && !defined(FRUGAL_IOT_GLOBALS_FOUND)
  #error "ESP8266 + Arduino IDE: no <sketch>.ino.globals.h reached this build, so none of the sketch's settings did either. For a bundled example, open Sketch > Show Sketch Folder and rename X_<sketch>.ino.globals.h to <sketch>.ino.globals.h - remove the X_, and if you saved the sketch under a new name use that name. For your own sketch, see the note above this line in Frugal-IoT.h."
#endif

//TO_ADD_ACTUATOR - follow the pattern below and add any variables and search for other places tagged TO_ADD_ACTUATOR
#include "actuator/analog.h"
#include "actuator/ledbuiltin.h"
#include "actuator/digital_expander.h" // Actuator_Digital on a TCA9534 I2C expander pin
#include "actuator/lcd.h"
#include "actuator/oled.h"

//TO-ADD-SENSOR - add any new sensors here (in alphabetical order)
#include "sensor/aht.h" // Sensor_AHT20 and Sensor_AHT21 share one implementation
#include "sensor/voltage.h" // Any DC voltage through a divider; Sensor_Battery subclasses it
#include "sensor/battery.h"
#include "sensor/bh1750.h"
#include "sensor/bmx280.h" // Sensor_BMP280 and Sensor_BME280 share one implementation
#include "sensor/bme680.h"
#include "sensor/button.h"
#include "sensor/dht.h"
#include "sensor/ens160.h"
#include "sensor/sht.h"
#include "sensor/soil.h"
#include "sensor/ds18b20.h"
#include "sensor/soilmodbus.h" // Compiles to nothing unless SENSOR_SOILMODBUS_WANT
#include "sensor/dissolvedoxygen.h"
#include "sensor/gps.h"
#include "sensor/ina219.h" // Freestanding over System_I2C, no external library
#include "sensor/loadcell.h"
#include "sensor/ms5803.h"
#include "sensor/ultrasonic.h" // Base class for the three below
#include "sensor/ultrasonicmodbus.h" // Compiles to nothing unless SENSOR_ULTRASONIC_SLAVE_ID is defined
#include "sensor/hcsr04.h"
#include "sensor/a01nyub.h"
#include "sensor/sds011.h" // ESP32 only - compiles to nothing elsewhere
#include "sensor/hm3301.h"
#include "sensor/rain.h"
#include "sensor/pulse.h" // Base class for the two below
#include "sensor/raintipping.h"
#include "sensor/anemometer.h"

//TO-ADD-CONTROL
#include "control/control.h"
#include "control/blinken.h"
#include "control/carousel.h"
#include "control/menu.h" // Control_Menu, the menu items, and Menu_Display_Serial
#include "control/menu_display.h" // Menu_Display_LCD, and Menu_Display_OLED with ACTUATOR_OLED_WANT
#include "control/httppost.h" // Post readings to any web server; Control_Gsheets is built on it
#include "control/gsheets.h"
#include "control/hysteresis.h"
#include "control/logger_fs.h"
#include "control/oled_single.h" // Compiles to nothing unless ACTUATOR_OLED_WANT
#include "control/oled_network.h" // Compiles to nothing unless ACTUATOR_OLED_WANT
#include "control/oled_ht.h" // Compiles to nothing unless ACTUATOR_OLED_WANT

//TO-ADD-SYSTEM - note dont need to add here if adding in system_frugal.h
#include "system/modbus.h" // Compiles to nothing unless SYSTEM_MODBUS_WANT
#include "system/onewire.h" // Shared 1-Wire bus, used by Sensor_DS18B20
#include "system/fs.h"
#include "system/frugal.h"

#include "misc.h" // for lprintf and StringF
