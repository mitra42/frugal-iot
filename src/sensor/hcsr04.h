// Deep Sleep issues: none - nothing is carried between reads, and setup() sets the pins up again each wake.
/*
 * HC-SR04 ultrasonic distance sensor - trigger / echo timing. Also the AJ-SR04M and SR04M-2, see below.
 *
 * NOTE - AS OF 2026-09-29 THIS IS UNTESTED CODE, on either module
 *
 * Freestanding - no external library. robtillaart/SRF05 supports this module, but was looked at
 * and not used: a timed-out ping returns 0 and its average/median modes fold those zeros into
 * the result, its pulseIn timeout is fixed at 200ms, its default 1ms between samples is far
 * below the 60ms this module needs, and an echo pin of 0 means "single pin mode", so GPIO0
 * cannot be the echo pin. The measurement itself is a dozen lines, below.
 *
 * How it measures: a SENSOR_HCSR04_TRIGGER_US pulse on TRIG makes the module send a 40kHz burst
 * and then hold ECHO high until the echo returns. The time ECHO is high is the round trip, so
 *     distance_mm = echo_us * speed_of_sound_m_per_s / 2000
 * Each read pings SENSOR_HCSR04_INTERVAL_MS apart (long enough for a stray echo from the last ping
 * to die away), drops the ones that timed out or fell outside SENSOR_HCSR04_MIN_MM ..
 * SENSOR_HCSR04_MAX_MM, and carries on until it has SENSOR_HCSR04_SAMPLES good echoes or has sent
 * SENSOR_HCSR04_MAX_PINGS pings. It publishes the median of the echoes it got - or "nan" if none
 * came back. A module that answers every ping costs SAMPLES pings; one that misses some (the first
 * SR04M-2 tried managed 0-1 in 5) gets more chances. The loop and the median are Sensor_Sampled's
 * (sensor/sampled.h) - this class supplies one ping, as readRaw(), and the constructor calls
 * takeMedian(SAMPLES, MAX_PINGS, INTERVAL_MS), which a sketch can call again to override.
 *
 * Temperature: the speed of sound is 331.3 + 0.606 * T m/s, about 0.17% per degree C - 3.4cm at
 * 2m for a 10 degree error, which matters for the depth of a tank. So there is a wireable
 * `temperature` input. Wire it to any temperature sensor on the node or elsewhere, in the sketch,
 * (hcsr04->wireFrom(sht)) or the UX. Until something arrives on it,
 * SENSOR_HCSR04_DEFAULT_TEMPERATURE is used.
 *
 * Supported modules
 * ─────────────────
 * The defaults suit the HC-SR04. The AJ-SR04M figures are from vendor listings and reports, not
 * yet checked against one here - treat them as a starting point.
 *
 *                   | HC-SR04                      | AJ-SR04M (waterproof, probe on a cable)
 *   ----------------+------------------------------+------------------------------------------
 *   Blind zone      | ~2cm                         | ~20-25cm - one transducer sends AND listens,
 *                   |                              |   and cannot hear while it is still ringing.
 *                   |                              |   Closer gives false readings, not none.
 *   Range           | 2cm - 4m                     | ~20cm - 4.5m
 *   Power supply    | 5V only; ECHO outputs 5V     | 3.0 - 5.5V; ECHO follows VCC
 *   ECHO wiring     | divider needed (see WIRING)  | none if powered from 3V3
 *   Mode            | trigger/echo only            | set by resistor R19 (check the silkscreen,
 *                   |                              |   it varies by batch) - see below
 *   Recommended     | the defaults                 | -D SENSOR_HCSR04_MIN_MM=200 (250 if false
 *   settings        |                              |      close readings still get through)
 *                   |                              | -D SENSOR_HCSR04_MAX_MM=4500
 *                   |                              | -D SENSOR_HCSR04_TRIGGER_US=20 if it never
 *                   |                              |      returns an echo at the default 10us
 *                   |                              | -D SENSOR_HCSR04_INTERVAL_MS=100 if readings
 *                   |                              |      jump about (the probe rings for longer)
 *
 *   The HC-SR04P, and boards built on the single RCWL-9610A chip that look like an HC-SR04 from
 *   the front, run at 3.0 - 5.5V and are otherwise the HC-SR04 column.
 *
 *   The SR04M-2 is a later AJ-SR04M board (an STM8 on it, hence a SWIM pad) and is the AJ-SR04M
 *   column. Its header is labelled 5V / RX / TX / GND: RX is TRIG and TX is ECHO. Some sellers
 *   rate it 5V only, so expect ECHO at 5V and use the divider unless it works from 3V3.
 *
 * AJ-SR04M / SR04M-2 modes, set by R19. Sources disagree on the low-power values (300k vs 47k),
 * but agree that empty is trigger/echo and that 120k is continuous serial:
 *   R19 empty (as shipped) - trigger/echo, the same protocol as the HC-SR04 - this class
 *   300k or 47k            - low-power trigger/echo (longer TRIG pulse) or serial on request
 *   120k                   - serial, 9600 baud, a frame about every 100ms - use Sensor_A01NYUB,
 *                            the frame is the same (0xFF H L SUM) - with MIN_MM=200 MAX_MM=4500
 *
 * For a tank, mount an AJ-SR04M at least its blind zone above the highest the water will reach.
 *
 * EXPERIMENTAL, from one bench test (SR04M-2 over a 100mm pipe, 2026-11): with a wall close beside
 * the transducer face - a cap it sits in, or the top of a pipe - it reads a steady ~230-280mm
 * (1300-1650us) whatever the distance. The sound is still bouncing off the walls when the module
 * starts listening at the end of its blind zone, and it stops timing there, so the real echo never
 * reaches us and no filter here can recover it. Fixed by the face sitting just above the pipe, or
 * by lining the top 100mm of the pipe with something soft. See examples/ultrasonic/README.md,
 * "Readings stuck at 20-30cm".
 *
 * The limits are build flags, so they apply to every Sensor_HCSR04 on the node - one node cannot
 * run an HC-SR04 and an AJ-SR04M with different limits without making them constructor arguments.
 *
 * WIRING - the standard HC-SR04 is a 5V part: VCC to 5V, and ECHO drives 5V, which an ESP32 or
 * ESP8266 pin is not rated for. Put a divider on ECHO - e.g. 1k in series from ECHO to the pin,
 * and 2k from the pin to GND. TRIG is fine driven at 3.3V. The 3.3V-capable modules above need no
 * divider when powered from 3V3.
 *
 * Blocking: roughly SENSOR_HCSR04_SAMPLES * SENSOR_HCSR04_INTERVAL_MS per read when every ping
 * echoes - 0.6s at the defaults. At worst, when nothing echoes, MAX_PINGS * (INTERVAL_MS +
 * TIMEOUT_US) - 1000 * 90ms = 90s at the defaults, so lower MAX_PINGS on a node that does
 * anything else.
 *
 * Output published to MQTT - see sensor/ultrasonic.h for offset and scale:
 *   <id>/<id>          - distance in mm (offset + raw * scale)
 * Input:
 *   <id>/temperature   - air temperature in C, wireable
 *
 * Build flags:
 *   (the library reads no pin flags - the pins are constructor arguments; examples/ultrasonic passes
 *    SENSOR_ULTRASONIC_TRIG_PIN and SENSOR_ULTRASONIC_ECHO_PIN)
 *   SENSOR_HCSR04_TRIGGER_US     (10)    - length of the TRIG pulse
 *   SENSOR_HCSR04_SAMPLES        (10)    - good echoes wanted per read, median taken
 *   SENSOR_HCSR04_MAX_PINGS      (100*SAMPLES) - give up after this many pings
 *   SENSOR_HCSR04_INTERVAL_MS    (60)    - wait between pings
 *   SENSOR_HCSR04_TIMEOUT_US     (30000) - give up on an echo (30ms is about 5m)
 *   SENSOR_HCSR04_MIN_MM (20), SENSOR_HCSR04_MAX_MM (4000) - valid range
 *   SENSOR_HCSR04_DEFAULT_TEMPERATURE (20) - C, until the temperature input has a value
 *   SENSOR_HCSR04_DEBUG            - Serial debug output: each ping's us ("r" before it if out of
 *                                    range), 0 no echo, - not fired, b busy; then the median
 */

#ifndef SENSOR_HCSR04_H
#define SENSOR_HCSR04_H

#include "_settings.h"  // Settings for what to include etc
#include <Arduino.h>
#include "sensor/ultrasonic.h"

#ifndef SENSOR_HCSR04_TRIGGER_US
  #define SENSOR_HCSR04_TRIGGER_US 10 // Datasheet minimum for the HC-SR04; some AJ-SR04Ms want 20
#endif
#ifndef SENSOR_HCSR04_SAMPLES
  #define SENSOR_HCSR04_SAMPLES 10
#endif
#ifndef SENSOR_HCSR04_MAX_PINGS
  #define SENSOR_HCSR04_MAX_PINGS (100 * SENSOR_HCSR04_SAMPLES) // Must fit a uint16_t
#endif
#ifndef SENSOR_HCSR04_INTERVAL_MS
  #define SENSOR_HCSR04_INTERVAL_MS 60
#endif
#ifndef SENSOR_HCSR04_TIMEOUT_US
  #define SENSOR_HCSR04_TIMEOUT_US 30000
#endif
#ifndef SENSOR_HCSR04_MIN_MM
  #define SENSOR_HCSR04_MIN_MM 20
#endif
#ifndef SENSOR_HCSR04_MAX_MM
  #define SENSOR_HCSR04_MAX_MM 4000
#endif
#ifndef SENSOR_HCSR04_DEFAULT_TEMPERATURE
  #define SENSOR_HCSR04_DEFAULT_TEMPERATURE 20.0
#endif

// TODO - not in the server's modules.yaml yet, so defaults.h has no DEFAULT_hcsr04_* macros.
// These stand in until it does, and then defaults.h (included via _settings.h) takes over.
#ifndef DEFAULT_hcsr04_hcsr04_color
  #define DEFAULT_hcsr04_hcsr04_color "#0000ff"
#endif
#ifndef DEFAULT_hcsr04_hcsr04_max
  #define DEFAULT_hcsr04_hcsr04_max 4000
#endif

// What one ping saw - see Sensor_HCSR04::ping(). pulseIn() returns 0 for the last three alike.
enum Sensor_HCSR04_Ping : uint8_t {
  HCSR04_PING_ECHO,      // ECHO rose and fell - the time it was high is the round trip
  HCSR04_PING_NO_ECHO,   // ECHO rose but was still high after SENSOR_HCSR04_TIMEOUT_US - fired, heard nothing
  HCSR04_PING_NOT_FIRED, // ECHO never rose - the module missed the trigger
  HCSR04_PING_BUSY       // ECHO was still high from the last ping, so no trigger was sent
};

class Sensor_HCSR04 : public Sensor_Ultrasonic {
  public:
    Sensor_HCSR04(const char* const id, const char * const name, uint8_t trigger_pin, uint8_t echo_pin,
      float max = DEFAULT_hcsr04_hcsr04_max, const char* color = DEFAULT_hcsr04_hcsr04_color,
      const bool retain = true, float offset = 0.0, float scale = 1.0);
    INfloat* temperature; // Air temperature, for the speed of sound - public so a sketch can wire it
    IN* defaultInput() override { return temperature; } // So hcsr04->wireFrom(sht) works
  protected:
    const uint8_t trigger_pin;
    const uint8_t echo_pin;
    void setup() override;
    void discover() override;
    void dispatch(System_Message &msg) override;
    bool readRaw(int &mm) override;   // One ping: whole mm, false unless it echoed within MIN_MM..MAX_MM
    Sensor_HCSR04_Ping ping(uint32_t &us); // One ping; us is the round trip, 0 unless HCSR04_PING_ECHO
    float speedOfSound();             // m/s at the current temperature input
};

#endif // SENSOR_HCSR04_H
