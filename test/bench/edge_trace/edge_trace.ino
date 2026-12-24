// Bench sketch: every edge of a reed switch (e.g. a tipping-bucket rain gauge), to see where the
// bounce is - on the close, or on the slow release ramp of a pull-up charging a filter capacitor
// on an input without hysteresis. Standalone - no Frugal-IoT - and never sleeps.
//
// Switch from TRACE_PIN to GND, internal pull-up (as Sensor_Pulse). An ISR on CHANGE timestamps
// each edge and reads the level just after it. After 500 ms with no edge, the burst is printed as
// clusters - edges less than CLUSTER_US apart:
//   +ms     start of the cluster from the first edge of the burst
//   dur     first to last edge of the cluster, in us
//   edges   falling / rising (by the level read after each - approximate when edges are < ~2us apart)
//   end     the level after the cluster
// Typically: one cluster at the close (falling first), one at the release some ms later.
// TRACE_RAIL_LOW_PIN: a pin that turns a switched sensor rail on when LOW (fiot03 15), for an external pull-up on it.
// Set TRACE_PULLUP 0 to use only an external pull-up (e.g. fitting R17), 1 (default) for the internal one.

#include <Arduino.h>
#include "isr.h"

#ifndef TRACE_PIN
  #define TRACE_PIN 5
#endif
#ifndef TRACE_PULLUP
  #define TRACE_PULLUP 1
#endif
#define QUIET_MS 500
#define CLUSTER_US 2000

void setup() {
  Serial.begin(115200);
  delay(2000);
  #ifdef TRACE_RAIL_LOW_PIN // a switched sensor rail, on when LOW - an external pull-up on it is dead otherwise
    pinMode(TRACE_RAIL_LOW_PIN, OUTPUT);
    digitalWrite(TRACE_RAIL_LOW_PIN, LOW);
    delay(10);
  #endif
  tracePin = TRACE_PIN;
  pinMode(TRACE_PIN, TRACE_PULLUP ? INPUT_PULLUP : INPUT);
  attachInterrupt(digitalPinToInterrupt(TRACE_PIN), onEdge, CHANGE);
  Serial.printf("edge_trace on GPIO%d, internal pull-up %d, idle level %d - tip away\n",
    TRACE_PIN, TRACE_PULLUP, digitalRead(TRACE_PIN));
}

static Edge burst[TRACE_MAX];

void loop() {
  static uint32_t seen = 0;
  static uint32_t lastChange = 0;
  const uint32_t n = edgeCount;
  if (n != seen) {
    seen = n;
    lastChange = millis();
    return;
  }
  if (!n || (millis() - lastChange < QUIET_MS)) {
    delay(5);
    return;
  }
  // Quiet: take the burst and reset
  noInterrupts();
  const uint32_t total = edgeCount;
  const uint32_t stored = (total < TRACE_MAX) ? total : TRACE_MAX;
  for (uint32_t i = 0; i < stored; i++) {
    burst[i].us = edges[i].us;
    burst[i].level = edges[i].level;
  }
  edgeCount = 0;
  interrupts();
  seen = 0;

  const uint32_t t0 = burst[0].us;
  Serial.printf("Burst: %lu edges over %.1f ms%s\n", (unsigned long)total,
    (burst[stored - 1].us - t0) / 1000.0, (total > stored) ? " (only the first 1024 stored)" : "");
  uint32_t i = 0;
  while (i < stored) {
    const uint32_t start = i;
    uint32_t falls = 0, rises = 0;
    do {
      if (burst[i].level) { rises++; } else { falls++; }
      i++;
    } while (i < stored && (burst[i].us - burst[i - 1].us) < CLUSTER_US);
    Serial.printf("  +%8.2f ms  dur %6lu us  edges %3lu (%lu fall, %lu rise)  end %d\n",
      (burst[start].us - t0) / 1000.0, (unsigned long)(burst[i - 1].us - burst[start].us),
      (unsigned long)(i - start), (unsigned long)falls, (unsigned long)rises, burst[i - 1].level);
  }
  Serial.printf("  level now %d\n", digitalRead(TRACE_PIN));
}
