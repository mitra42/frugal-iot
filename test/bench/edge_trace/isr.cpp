#include "isr.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

volatile Edge edges[TRACE_MAX];
volatile uint32_t edgeCount = 0;
uint8_t tracePin = 0;

void IRAM_ATTR onEdge() {
  const uint32_t n = edgeCount;
  if (n < TRACE_MAX) {
    edges[n].us = micros();
    edges[n].level = gpio_ll_get_level(&GPIO, tracePin); // level just after the edge
  }
  edgeCount = n + 1;
}
