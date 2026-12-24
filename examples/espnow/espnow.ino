/*
 *  Frugal IoT example - ESP-NOW: a relay, and a node below it with no WiFi
 *
 *  One sketch, two roles, chosen by env in platformio.ini:
 *    relay  (c3_pico, nodemcu-32s)  On WiFi and the broker, always awake. Answers ESP-NOW probes and
 *                                   passes its nodes' messages up and down.
 *    leaf   (c3_pico_leaf)          No WiFi credentials - do not upload data/wifi to it. Finds the
 *                                   relay by probing each channel, sends its readings up through it,
 *                                   and deep-sleeps between them.
 *
 *  Neither role is fixed in the code: every node with SYSTEM_ESPNOW_WANT picks the cheapest way up
 *  it has (MQTT 1, ESP-NOW 2 plus the relay's own cost), so a leaf given WiFi just uses it, and a
 *  relay that loses its WiFi looks for a relay of its own. Only nodes on Power_Loop relay by default,
 *  as the other power modes turn the radio off; set/espnow/relay overrides that.
 *
 *  What to look for:
 *    - On the dashboard, the leaf appears like any other node, with "Uplink: ESP-NOW esp32-xxxxxx
 *      (cost 3, 2 hops)" - the relay's nodeid.
 *    - The leaf's built-in LED can be turned on from the dashboard: the set/ comes down through the
 *      relay, and reaches the leaf in its next wake.
 *    - The relay's /status page (on its access point) lists "espnow/below <nodeid> <address>".
 *
 *  Optional: SENSOR_SHT_WANT - an SHT temperature/humidity sensor on the leaf.
 *            SYSTEM_ESPNOW_LEAF - read only by this sketch: deep sleep instead of always awake.
 */

#include "Frugal-IoT.h"

// Change the parameters here to match your ...
// organization, project, id, description
System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "espnow", "ESP-NOW relay and leaf");

void setup() {
  // Battery sensor has to come before pre_setup, all others should come after
  #ifdef SENSOR_BATTERY_PIN
    frugal_iot.configure_battery(SENSOR_BATTERY_PIN); // Adds default battery sensor can specify (pin, Scale)
  #endif

  // Configure power handling - type, cycle_ms, wake_ms
  #ifdef SYSTEM_ESPNOW_LEAF
    // A reading every 5 minutes, deep sleep between. On each wake it goes straight back to the relay
    // it had (kept in RTC memory), so 20 seconds is plenty - the first wake after a reset is longer,
    // as the captive portal stays up for 3 minutes.
    frugal_iot.configure_power(Power_Deep, 300000, 20000);
  #else
    // Always awake - a relay that slept would miss its nodes' messages
    frugal_iot.configure_power(Power_Loop, 30000, 30000);
  #endif

  // Encapsulate setting up and starting serial and read main config also checks power ok.
  frugal_iot.pre_setup();
  // The node fetches its OWN broker credential rather than sharing the organization's password.
  // Host and secret both come from platformio.ini; the secret belongs in the uncommitted
  // <name>-local.ini, never in a sketch. A leaf with no WiFi never uses it - the relay sends its
  // messages up with the relay's own credential - but given WiFi, it would go direct with this.
  frugal_iot.configure_mqtt_enrolled(SYSTEM_MQTT_HOST, SYSTEM_MQTT_ENROL_SECRET);

  // ESP-NOW is added automatically when SYSTEM_ESPNOW_WANT is defined (platformio.ini), as are
  // actuator_ledbuiltin and actuator_oled on boards that have them.

  #ifdef SENSOR_SHT_WANT
    Sensor_SHT* sht = new Sensor_SHT("SHT", SENSOR_SHT_ADDRESS, &I2C_WIRE, true);
    frugal_iot.sensors->add(sht)
      -> powerPins(SENSOR_SHT_POWER3v3_PIN, SENSOR_SHT_POWER0_PIN);
  #endif

  // Dont change below here - should be after setup the actuators, controls and sensors
  frugal_iot.setup(); // Has to be after setup sensors and actuators and controls and system
  Serial.println(F("FrugalIoT Starting Loop"));
}

void loop() {
  frugal_iot.loop(); // Do not delete this call to frugal_iot.loop
}
