#include "isr.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

volatile uint32_t isrCount = 0;
volatile uint32_t gapCount = 0;
volatile bool fixInIsr = false;
uint8_t isrPin = 0;
static volatile uint32_t lastMs = 0;

void IRAM_ATTR onPulse() {
  if (fixInIsr) {
    gpio_ll_set_intr_type(&GPIO, isrPin, GPIO_INTR_NEGEDGE); // as System_Power::pinFired()
  }
  isrCount = isrCount + 1; // not ++: deprecated on a volatile in C++20
  const uint32_t now = millis();
  if (!gapCount || (now - lastMs >= GAP_MS)) {
    gapCount = gapCount + 1;
    lastMs = now;
  }
}
