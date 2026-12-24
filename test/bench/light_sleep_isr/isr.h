// The bench sketch's ISR - in a .cpp, because the .ino prototype generator adds a declaration
// whose IRAM_ATTR section clashes with the definition's.
#pragma once
#include <Arduino.h>
extern volatile uint32_t isrCount;    // every call
extern volatile uint32_t gapCount;    // calls at least GAP_MS after the last counted one - what Sensor_Pulse counts
extern volatile bool fixInIsr;        // put the edge back in the ISR, as System_Power::pinFired() does
extern uint8_t isrPin;
#define GAP_MS 250
void onPulse();
