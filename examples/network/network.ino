/*
 *  Frugal IoT example - Network: LoRaMesher, ESP-NOW and WiFi, and how far each reaches
 *
 *  A node on a LoRa board, with its links on its display (Control_Oled_Network): which way its
 *  readings go up - LoRa through LoRaMesher, ESP-NOW (relayed by a node on WiFi), mDNS or straight to
 *  the broker over WiFi - and how well each link is doing. A node with a broker becomes the
 *  LoRaMesher gateway for the nodes that have none; that is found out at runtime, so one build
 *  serves as either. Until 2026-12 this was two examples, loramesher and network.
 *
 *  Two modes, chosen by env in platformio.ini:
 *    ordinary  A reading every 10 minutes, with Power_Lora: sensors and WiFi off between readings,
 *              and LoRaMesher light-sleeping the CPU between its slots. A gateway stays awake.
 *    walk      SYSTEM_NETWORK_WALK - a range test, see README.md. Always awake, and a reading every
 *              10s of "seq/seq", a count that goes up by one each time, so a gap in the numbers at
 *              the broker is a lost reading, whichever way it went. Leave the gateway plugged into
 *              a laptop: every CONTROL_OLED_NETWORK_LOG_MS it prints a "net ..." line of what it
 *              hears from each node below. The walk's node also has SYSTEM_NETWORK_NODE: no
 *              broker, so the only ways up are through the gateway.
 *
 *  Optional, walk node only:
 *    SYSTEM_WIFI_FORGET  Delete every stored WiFi network at boot. A node that knows a network will
 *                        join it as it walks past, and then searches for an ESP-NOW relay only on
 *                        that network's channel. This DELETES the passwords - put them back through
 *                        the portal or with uploadfs afterwards.
 */

#include "Frugal-IoT.h"

System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "Network", "LoRaMesher, ESP-NOW and WiFi node");

#ifdef SYSTEM_NETWORK_WALK
// A reading that is different every time, so every one is sent, and a missing one shows as a gap
class Sensor_Sequence : public Sensor_Float {
  public:
    Sensor_Sequence() : Sensor_Float("seq", "Sequence", 0, 0, 1000000, "black", true) { }
  protected:
    float count = 0;
    float readFloat() override { count = count + 1; return count; }
};
#endif // SYSTEM_NETWORK_WALK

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
  #ifdef SYSTEM_NETWORK_WALK
    // Always awake, a reading every 10s: a relay or gateway that slept would miss its nodes, and a
    // node that slept would not show its links between readings
    frugal_iot.configure_power(Power_Loop, 10000, 10000);
  #else
    // A reading every 10 minutes, awake 30 seconds of it. A node that turns out to be the gateway
    // (it has MQTT) stays awake regardless
    frugal_iot.configure_power(Power_Lora, 600000, 30000);
  #endif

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

  #ifdef SYSTEM_NETWORK_WALK
    frugal_iot.sensors->add(new Sensor_Sequence());
  #endif
  #ifdef ACTUATOR_OLED_WANT // Not on a T-Beam without its add-on display
    frugal_iot.controls->add(new Control_Oled_Network("Network"));
  #endif

  frugal_iot.setup();
  Serial.println(F("FrugalIoT Starting Loop"));
}

void loop() {
  #ifdef SYSTEM_LORAMESHER_DEBUG
    if (frugal_iot.timeForPeriodic) {
      frugal_iot.loramesher->printNetworkStatus();
      frugal_iot.loramesher->printRouteTable();
    }
  #endif
  frugal_iot.loop(); // Do not delete this call to frugal_iot.loop
}
