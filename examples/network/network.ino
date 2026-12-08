/*
 *  Frugal IoT example - Network: how far does each link reach?
 *
 *  A range test. Leave a gateway in place, carry a node away from it, and watch which way the node's
 *  readings go up - ESP-NOW (with 802.11 LR), LoRa through LoRaMesher, or WiFi - and how well each
 *  link is doing, on the node's own display. See README.md for how to walk it.
 *
 *  One sketch, two roles, chosen by env in platformio.ini:
 *    gateway  On WiFi and the broker. Relays ESP-NOW and is the LoRaMesher gateway. Leave it plugged
 *             into a laptop: every CONTROL_OLED_NETWORK_LOG_MS it prints a "net ..." line of what it
 *             hears from each node below.
 *    node     No broker (SYSTEM_NETWORK_NODE), so the only ways up are through the gateway.
 *
 *  Each node sends "seq/seq", a count that goes up by one every reading (10s), so a gap in the
 *  numbers at the broker is a lost reading, whichever way it went.
 *
 *  Optional, node only:
 *    SYSTEM_WIFI_FORGET  Delete every stored WiFi network at boot. A node that knows a network will
 *                        join it as it walks past, and then searches for an ESP-NOW relay only on
 *                        that network's channel. This DELETES the passwords - put them back through
 *                        the portal or with uploadfs afterwards.
 */

#include "Frugal-IoT.h"

System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "Network", "Network range test");

// A reading that is different every time, so every one is sent, and a missing one shows as a gap
class Sensor_Sequence : public Sensor_Float {
  public:
    Sensor_Sequence() : Sensor_Float("seq", "Sequence", 0, 0, 1000000, "black", true) { }
  protected:
    float count = 0;
    float readFloat() override { count = count + 1; return count; }
};

#ifdef SYSTEM_WIFI_FORGET
// Every WiFi network the node knows is a file "/wifi.<ssid>" - see System_WiFi
void forgetWiFi() {
  std::vector<String> names;
  File root = frugal_iot.fs_LittleFS->open("/", "r");
  if (root) {
    while (true) {
      File entry = root.openNextFile();
      if (!entry) {
        break;
      }
      const String name = entry.name();
      if (!entry.isDirectory() && name.startsWith("wifi.")) {
        names.push_back(name);
      }
      entry.close();
    }
    root.close();
  }
  for (const String& name : names) {
    frugal_iot.fs_LittleFS->remove(String("/") + name);
  }
  Serial.print(F("SYSTEM_WIFI_FORGET: forgot ")); Serial.print(names.size()); Serial.println(F(" WiFi networks"));
}
#endif

void setup() {
  #ifdef SENSOR_BATTERY_PIN
    frugal_iot.configure_battery(SENSOR_BATTERY_PIN);
  #endif
  // Always awake, a reading every 10s: a relay or gateway that slept would miss its nodes, and a
  // node that slept would not show its links between readings
  frugal_iot.configure_power(Power_Loop, 10000, 10000);

  frugal_iot.pre_setup(); // Mounts LittleFS
  #ifdef SYSTEM_WIFI_FORGET
    forgetWiFi(); // After pre_setup (LittleFS), before setup (which reads the networks)
  #endif

  #ifdef SYSTEM_NETWORK_NODE
    // A broker that does not exist: WiFi still connects if it can, MQTT never does, so the node
    // goes up through the gateway - which is what is being measured
    frugal_iot.configure_mqtt("mqtt.invalid", "test", "test");
  #else
    frugal_iot.configure_mqtt_enrolled(SYSTEM_MQTT_HOST, SYSTEM_MQTT_ENROL_SECRET);
  #endif

  // The clock on the display: from NTP when on WiFi, or from a phone with the portal's
  // "Set time from browser" button - which a node with no WiFi needs before the walk
  frugal_iot.system->add(frugal_iot.time = new System_Time());

  frugal_iot.sensors->add(new Sensor_Sequence());
  frugal_iot.controls->add(new Control_Oled_Network("Network"));

  frugal_iot.setup();
  Serial.println(F("FrugalIoT Starting Loop"));
}

void loop() {
  frugal_iot.loop();
}
