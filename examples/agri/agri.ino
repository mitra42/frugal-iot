/* 
 *  Frugal IoT example - Agriculture sensor - soil and air, temperature and humidity. 
 * 
 */

#include "Frugal-IoT.h"

// Change the parameters here to match your ... 
// organization, project, device name, description
System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "Agri", "Agri Sensor"); 

void setup() {
  // Battery sensor has to come before pre_setup, all others should come after
  #ifdef SENSOR_BATTERY_PIN
    frugal_iot.configure_battery(SENSOR_BATTERY_PIN); // Adds default battery sensor can specify (pin, Scale)
  #endif

    // Configure power handling - type, cycle_ms, wake_ms 
  // power will be awake wake_ms then for the rest of cycle_ms be in a mode defined by type 
  // Power_Loop= awake all the time; 
  // Light = Light Sleep;  Good for frequent measurements e.g. every 30 seconds as usually keeps WiFi & MQTT alive
  // Power_LightWiFi=Light + WiFi on (not working); 
  // Power_Modem=Modem sleep - works but negligable power saving
  // Power_Deep - works but slow recovery and slow response to UX so do not use except for multi minute cycles. 
  frugal_iot.configure_power(Power_Deep, 600000, 30000); // Take a reading every 10 mins deep sleep between
  //frugal_iot.configure_power(Power_Loop, 10000, 10000); // For debugging sensors - 10 second loop
  
  // Encapsulate setting up and starting serial and read main config also checks power ok.
  // This has to happen AFTER battery and power are setup, and before mqtt and adding sensors actuators etc. 
  frugal_iot.pre_setup();

  // The node fetches its OWN broker credential rather than sharing the organization's password.
  // Host and secret both come from platformio.ini; the secret belongs in the uncommitted
  // <name>-local.ini, never in a sketch. Built with no secret, the node is refused and listed on
  // the dashboard's Nodes card for an administrator to approve - that is by design.
  // The shared-password form still works - comment the last line and uncomment this to go back:
  //frugal_iot.configure_mqtt(SYSTEM_MQTT_HOST, SYSTEM_MQTT_USER, SYSTEM_MQTT_PASSWORD);
  frugal_iot.configure_mqtt_enrolled(SYSTEM_MQTT_HOST, SYSTEM_MQTT_ENROL_SECRET);


  // actuator_oled and actuator_ledbuiltin added automatically on boards that have them.

  // Add local wifis here, or see instructions in the wiki for adding via the /data
  //frugal_iot.wifi->addWiFi(F("mywifissid"),F("mywifipassword"));
  
  // Add sensors, actuators and controls
  frugal_iot.sensors->add(new Sensor_SHT("SHT", SENSOR_SHT_ADDRESS, &I2C_WIRE, true))->powerPins(SENSOR_SHT_POWER3v3_PIN, SENSOR_SHT_POWER0_PIN);
  #ifdef SENSOR_DS18B20_PIN
    frugal_iot.sensors->add(new Sensor_DS18B20("ds18b20", "Soil Temperature", SENSOR_DS18B20_PIN, true))->powerPins(SENSOR_DS18B20_POWER3v3_PIN, SENSOR_DS18B20_POWER0_PIN);
  #endif
  #ifdef SENSOR_SOIL_PIN
    frugal_iot.sensors->add(new Sensor_Soil("soil", "Soil",SENSOR_SOIL_PIN, 4095, -100.0/4095, "brown", true))->powerPins(SENSOR_SOIL_POWER3v3_PIN, SENSOR_SOIL_POWER0_PIN);
  #endif
  #ifdef SENSOR_SOILMODBUS_WANT
    System_RS485* rs485 = new System_RS485(&Serial1);
    frugal_iot.sensors->add(new Sensor_SoilModbus("soilmodbus", "Soil probe", 2, Sensor_SoilModbus::TEMP_FIRST, rs485, true)); // the cheap unlabelled probe
  #endif
  #ifdef SENSOR_RAIN_PIN
    // max=500 assumes 500mm/day is a reasonable upper bound for the accumulated total between tares
    frugal_iot.sensors->add(new Sensor_Rain("rain", "Rain", SENSOR_RAIN_PIN, 500.0, SENSOR_RAIN_SCALE, DEFAULT_rain_rain_color, true))
      -> powerPins(SENSOR_RAIN_POWER3v3_PIN, SENSOR_RAIN_POWER0_PIN);
  #endif
  // If required, add a control - this is just an example
  //Control_Hysteresis* cb = new Control_Hysteresis("controlhysteresis", "Control", 50, 1, 0, 100);
  //frugal_iot.controls->add(cb);
  //cb->wireTo(frugal_iot.led);

  // Dont change below here - should be after setup the actuators, controls and sensors
  frugal_iot.setup(); // Has to be after setup sensors and actuators and controls and sysetm
  //#ifdef SENSOR_SOILMODBUS_WANT
  //  rs485->scan(1); // TEMPORARY - dumps what the probe at slave id 1 reports; holds up boot ~20s
  //#endif
  Serial.println(F("FrugalIoT Starting Loop"));
}

void loop() {
  frugal_iot.loop(); // Should be running watchdog.loop which will call esp_task_wdt_reset()
}

