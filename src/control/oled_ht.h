// Deep Sleep issues: none - redrawn on the next act().
/* Frugal IoT - Control OLED HT
 *
 * Temperature and humidity, large, on the node's OLED, with a battery voltage in small text below
 * (not on the 72x40 HW675, which has no room for it):
 *
 *     21.5C
 *     63.2%
 *     3950mV
 *
 * Three wireable inputs, so there is no default - name each one. They can come from a sensor on this
 * node or from one on another node:
 *
 *   Control_Oled_HT* cos = new Control_Oled_HT("Control OLED");
 *   frugal_iot.controls->add(cos);
 *   cos->temperature->wireFrom(sht->temperature);
 *   cos->humidity->wireFrom(sht->humidity);
 *   cos->battery->wireFrom(frugal_iot.battery);   // only if configure_battery() was called
 *   // or, for a sensor on another node:  cos->temperature->wireFrom("<topic path>");
 *
 * Until 2026-12 each example that used it (sht, remotedisplay, loramesher) carried its own copy.
 *
 * Only declared with ACTUATOR_OLED_WANT, so wrap its use in the sketch in #ifdef ACTUATOR_OLED_WANT.
 * One per node, as the module id is fixed.
 */
#ifndef CONTROL_OLED_HT_H
#define CONTROL_OLED_HT_H

#include "_settings.h"
#ifdef ACTUATOR_OLED_WANT // Using it on a board with no OLED is a compile error, not a link error

#include "control/oled.h"
// DEFAULT_control_oled_ht_* come from defaults.h, generated from the server's modules.yaml

class Control_Oled_HT : public Control_Oled {
  public:
    INfloat* temperature;
    INfloat* humidity;
    INfloat* battery;
    Control_Oled_HT(const char* name);
    void act() override;
};

#endif // ACTUATOR_OLED_WANT
#endif // CONTROL_OLED_HT_H
