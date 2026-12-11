# 1 "/var/folders/jq/b41bh3mn73b6_j5gj_4cs5qm0000gn/T/tmpwaeo6o1b"
#include <Arduino.h>
# 1 "/Users/mitra/Documents/Arduino/frugal-iot-demo/lib/Frugal-IoT/examples/sht/sht.ino"







#include "Frugal-IoT.h"

#ifdef ACTUATOR_OLED_WANT
  #include "control_oled_ht.h"
#endif


System_Frugal frugal_iot(SYSTEM_FRUGAL_ORG, SYSTEM_FRUGAL_PROJECT, "sht", "SHT Sensor");
void setup();
void loop();
#line 17 "/Users/mitra/Documents/Arduino/frugal-iot-demo/lib/Frugal-IoT/examples/sht/sht.ino"
void setup() {

  #ifdef SENSOR_BATTERY_PIN
    frugal_iot.configure_battery(SENSOR_BATTERY_PIN);
  #endif
# 31 "/Users/mitra/Documents/Arduino/frugal-iot-demo/lib/Frugal-IoT/examples/sht/sht.ino"
  frugal_iot.configure_power(Power_Deep, 600000, 30000);



  frugal_iot.pre_setup();






  frugal_iot.configure_mqtt_enrolled(SYSTEM_MQTT_HOST, SYSTEM_MQTT_ENROL_SECRET);
# 51 "/Users/mitra/Documents/Arduino/frugal-iot-demo/lib/Frugal-IoT/examples/sht/sht.ino"
  Sensor_SHT* sht = new Sensor_SHT("SHT", SENSOR_SHT_ADDRESS, &I2C_WIRE, true);
  frugal_iot.sensors->add(sht)
    -> powerPins(SENSOR_SHT_POWER3v3_PIN, SENSOR_SHT_POWER0_PIN);

  Control_Hysteresis* cb = new Control_Hysteresis("controlhysteresis", "Control", 50, 1, 0, 100);
  frugal_iot.controls->add(cb);
  cb->wireTo(frugal_iot.led);

  #ifdef ACTUATOR_OLED_WANT
    Control_Oled_HT* cos = new Control_Oled_HT("Control OLED");
    frugal_iot.controls->add(cos);
    cos->temperature->wireFrom(sht->temperature);
    cos->humidity->wireFrom(sht->humidity);
    #ifdef SENSOR_BATTERY_PIN
      cos->battery->wireFrom(frugal_iot.battery);
    #endif
  #endif


  frugal_iot.setup();
  Serial.println(F("FrugalIoT Starting Loop"));
}

void loop() {
  frugal_iot.loop();
}