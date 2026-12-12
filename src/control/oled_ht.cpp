#include "control/oled_ht.h"
#include "Frugal-IoT.h"

#ifdef ACTUATOR_OLED_WANT // Only compile if have an OLED

Control_Oled_HT::Control_Oled_HT(const char* name)
  :
  Control_Oled("control_oled_ht", name, std::vector<IN*> { }),
  temperature(new INfloat("control_oled_ht", "temperature", "Temperature", 0, 1, IO_DEFAULTS(control_oled_ht_temperature), true)),
  humidity(new INfloat("control_oled_ht", "humidity", "Humidity", 0, 1, IO_DEFAULTS(control_oled_ht_humidity), true)),
  battery(new INfloat("control_oled_ht", "battery", "Battery", 0, 0, IO_DEFAULTS(control_oled_ht_battery), true))
  {
      inputs.push_back(temperature);
      inputs.push_back(humidity);
      inputs.push_back(battery);
  }

void Control_Oled_HT::act() {
  if (enabled) {
    // Called when any of the inputs change
    auto* display = &frugal_iot.oled->display; // auto: the concrete driver is chosen at compile time, see actuator/oled.h
    #ifdef ACTUATOR_OLED_DEBUG
      Serial.println(F("Writing fresh to oLED"));
    #endif
    display->clearDisplay();
    display->setCursor(0,0);
    #ifdef OLED_IS_HW675
      display->setTextSize(2);
    #else
      display->setTextSize(3);
    #endif

    //TODO-149 just comes up black despite good value of color565 return
    //display->setTextColor(color565(temperature->color));
    display->print(temperature->floatValue(),temperature->width);
    display->print("C");
    #ifdef OLED_IS_HW675
      display->setCursor(0,20);
    #else
      display->setCursor(0,25);
    #endif
    display->print(humidity->floatValue(), humidity->width);
    display->print("%");
    #ifndef OLED_IS_HW675
      display->setCursor(0,50);
      display->setTextSize(1);
      display->print(battery->floatValue(), battery->width);
      display->print("mV");
    #endif

    display->display();
  }
}
#endif // ACTUATOR_OLED_WANT
