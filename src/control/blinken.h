// Deep Sleep issues: blink timing uses millis(), which resets, so a pattern restarts from the beginning after each wake.
/* Frugal IoT - Blinken demo, a simple control that blinks a light
 *
 * Optional: CONTROL_BLINKEN_DEBUG
 */

 #ifndef CONTROL_BLINKEN_H
#define CONTROL_BLINKEN_H

#include "control/control.h"

class Control_Blinken : public Control {
  public:
    unsigned long blinkOn = 0; // in milliseconds (converted from seconds in act)
    unsigned long blinkOff = 0; // in milliseconds (converted from seconds in act)
    Control_Blinken(const char* const id, const char* const name, float secsOn, float secsOff);
    void act() override; // Override in Control
    void loop() override; // Override in FrugalBase
  private:
    void timer_set(unsigned long ms); // next toggle in ms from now
    bool timer_expired();
    unsigned long blink_next_ms; // millis() value when next toggle is due
};

#endif // CONTROL_BLINKEN_H
