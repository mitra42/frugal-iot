// edge_trace's ISR - in a .cpp, because the .ino prototype generator clashes with IRAM_ATTR
#pragma once
#include <Arduino.h>
#define TRACE_MAX 1024
struct Edge { uint32_t us; uint8_t level; };
extern volatile Edge edges[TRACE_MAX];
extern volatile uint32_t edgeCount; // may exceed TRACE_MAX - the rest are counted, not stored
extern uint8_t tracePin;
void onEdge();
