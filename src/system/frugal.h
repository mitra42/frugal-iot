// Deep Sleep issues: none - setup() running afresh on every wake is what makes deep sleep work at all.
/* Frugal-Iot main controller class 
 * 
 * One class to rule them all .... 
 * You should be able to get to any data structure from here.
 * 
 * DRAFT: This is a first-cut, it will be incrementally added to while (hopefully) maintaining 
 * working code, though potentially at the risk of inconsistency 
 * i.e. some things will be handled the OLD way, and some the new - through here.
 * 
 * See https://github.com/mitra42/frugal-iot/issues/141 for discussion and task list
 * 
 */

 #ifndef FRUGAL_IOT_H
 #define FRUGAL_IOT_H

#include <vector>
// Frugal-iot headers - ESPAsyncWebServer.h (for AsyncResponseStream) comes via system/base.h, see comment there
#include "_settings.h"
#include "actuator/ledbuiltin.h"
#include "sensor/battery.h"
#include "sensor/health.h"
#include "system/base.h"
#include "system/io.h"
#include "system/buttons.h"
#include "system/captive.h"
#include "system/discovery.h"
#include "system/fs.h"
#include "system/group.h"
#include "system/language.h"
#ifdef ESP32
#include "system/loramesher.h"
#endif
#ifdef SYSTEM_ESPNOW_WANT
#include "system/espnow.h"
#endif
#ifdef SYSTEM_MDNS_WANT
#include "system/mdns.h"
#endif
#include "system/message.h"
#include "system/mqtt.h"
#include "actuator/oled.h"
#include "system/ota.h"
#include "system/power.h"
#include "system/serialconfig.h"
#include "system/time.h"
#include "system/watchdog.h"
#include "system/wifi.h"

class System_Frugal : public System_Group {
  public:
    // Configuration strings 
    String org;
    // A change that needs a restart, made over serial: held until the batch ends so one profile can
    // set org, project and WiFi without the node resetting between them - see System_SerialConfig
    bool restartPending = false;
    String project;
    String description;
    String location; // "lat,lon" set from the UI, never parsed here - empty means not set
    /* The web server this node enrols with and fetches OTA from, e.g. http://frugaliot.local:8080; its
     * host is the broker too. Empty is Auto: the compiled SYSTEM_MQTT_ENROL_URL, SYSTEM_OTA_SERVERPORTPATH
     * and broker, unless autoServer() finds a box first. So one image serves production, a bridge or an
     * offline box. Only from the cable, the portal, disk or autoServer() - whoever sets it chooses who
     * may reflash this node. See LOCAL_OTA_PLAN.md O-3, O-4 in frugal-iot-server. */
    String server;
    String serverUrl(const char* path, const char* fallback) { return server.length() ? server + path : String(fallback); }
    void autoServer(); // Before a first enrolment: frugaliot.local if it answers
    const String nodeid; // Unique id - starts esp32- or esp8266-
    // Pointers to other Frugal_Base objects or groups of objects
    System_Group* actuators;
    System_Group* sensors;
    System_Group* controls;
    System_Group* system;
    System_Buttons* buttons;
    System_Captive* captive;
    System_Power* powercontroller; // Must be before discovery
    System_Discovery* discovery; // Must be after powercontroller
    #ifdef SYSTEM_LORAMESHER_WANT // This is automatically defined on LoRa compatable boardss
      System_LoraMesher* loramesher; // Will be nullptr if no loramesher
    #endif
    #ifdef SYSTEM_ESPNOW_WANT
      System_ESPNow* espnow;
    #endif
    #ifdef SYSTEM_MDNS_WANT
      System_MDNS* mdns;
    #endif
    System_Messages* messages;
    System_MQTT* mqtt;
    #ifdef ACTUATOR_OLED_WANT
      Actuator_OLED* oled;
    #endif
    #if defined(SYSTEM_OTA_PREFIX) && defined(SYSTEM_OTA_SUFFIX)
      System_OTA* ota;
    #endif
    Sensor_Battery* battery = nullptr; // Set by configure_battery() - a sketch may test it
    // The board's built-in LED, added automatically - nullptr on a board with no LED_BUILTIN.
    // Actuator* rather than Actuator_Ledbuiltin*, as that class compiles to nothing on such a board.
    // So a sketch can write cb->wireTo(frugal_iot.led) - its default input is "on".
    Actuator* led = nullptr;
    System_LittleFS* fs_LittleFS; 
    System_Time* time; // Optional - may be nullptr if not set up
    System_WiFi* wifi;
    // Operational
    bool timeForPeriodic = true;
    System_Frugal(const char* org, const char* project, const char* name, const char* description);
    void configure_mqtt(const char* hostname, const char* username, const char* password);
    // Preferred over configure_mqtt's username/password: the node fetches its OWN broker credential
    // from the server at first boot, so no shared password is compiled into the image. The three
    // argument form still works, for a sketch that has not been changed and for a server too old to
    // enrol anything.
    void configure_mqtt_enrolled(const char* hostname, const char* enrolment_secret);
    void configure_power(System_Power_Type t, unsigned long cycle_ms, unsigned long wake_ms);
    #if defined(SENSOR_BATTERY_PIN) && defined(SENSOR_BATTERY_VOLTAGE_DIVIDER) // Only support default constructor if PIN and DIVIDER defined
      // min/max are the display range in millivolts - see the note on Sensor_Battery
      // Returns the sensor (also kept in `battery`) so it can be chained: ->takeMedian(10)
      Sensor_Battery* configure_battery(const uint8_t pin = SENSOR_BATTERY_PIN, float_t voltage_divider = SENSOR_BATTERY_VOLTAGE_DIVIDER,
                             float min = DEFAULT_battery_battery_min, float max = DEFAULT_battery_battery_max);
    #else
      Sensor_Battery* configure_battery(const uint8_t pin, float_t voltage_divider,
                             float min = DEFAULT_battery_battery_min, float max = DEFAULT_battery_battery_max);
    #endif
    void startSerial(uint32_t baud, uint16_t serial_delay);
    void startSerial(); // Encapsulate setting up and starting serial
    // Deprecated
    // Moving to below
    void dispatch(System_Message &msg);
    // ---
    void pre_setup(); // Setup done before Messages tries to access "project"
  protected:
    static String normalizeServer(String s);
    void setServer(const String& s);
    void serverChoice(AsyncResponseStream* response);
  public:
    void setup() override;
    void setup_after_wifi();
    void setup_after_mqtt();
    void loop() override; // Call this from main.cpp
    void infrequently() override;
    void periodically() override;
    void captiveLines(AsyncResponseStream* response) override;
    // Whole-node plain text dump - a header identifying the node, then every module's IO.
    // Reached at /status on the captive portal, or call it with &Serial.
    void statusLines(Print* out, bool full) override; 
    bool canOTA();
    bool canMQTT();
    void discover() override;
    // System_Frugal::discover() is re-entered each time discovery resumes, so its own two topics
    // need a marker of their own - System_Base::discovered belongs to the whole group and is not
    // set until every member is done.
    bool discoveredSelf = false;
};

extern System_Frugal frugal_iot;

 #endif // FRUGAL_IOT_H
