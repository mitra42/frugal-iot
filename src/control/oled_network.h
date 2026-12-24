/* Control_Oled_Network - how this node's links are doing, for walking a node away from its gateway
 * (examples/network). Redrawn once a second, and a summary line to Serial every
 * CONTROL_OLED_NETWORK_LOG_MS, so a board left on a laptop records its side of the walk.
 *
 *   16:58:21          the time, large - local once NTP has set it, else seconds since boot
 *   ESP-NOW c3 60f075 the uplink in use, its cost, and the node at its other end
 *   W EXETEL 8BF -67  WiFi: SSID and RSSI, if the station is connected
 *   E f075 LR 90% -82 3s ESP-NOW relay: end of its nodeid, LR or 1M (the rate sent to it), the
 *                     share of the last SYSTEM_ESPNOW_LINK_SENDS sends it acked, and RSSI and age of
 *                     the last frame heard from it ("-82L": it came at LR), while that is recent -
 *                     the relay sends down only now and then. DOWN after three sends in a row with
 *                     no ack, which is what says whether the link is there
 *   L f060 67% -93/5 12s LoRaMesher: the next hop towards the gateway, LoRaMesher's link quality
 *                     (received / expected) as a %, RSSI/SNR of the last packet from it, and the
 *                     time since the last sync beacon
 * then, on a relay or gateway, a line per node below: "e" ESP-NOW or "l" LoRa, with its RSSI and age.
 *
 * A link with nothing for CONTROL_OLED_NETWORK_DOWN_MS shows DOWN instead of its age: the beacon and
 * the readings are regular, so missing about three of them means it has gone (an uplink can still be
 * "connected" by its own test long after that - LoRaMesher was, the whole of walk 3).
 *
 * Only what is known is shown: a link that is not built in, or not up, is left out.
 * In a Control_Carousel (examples/gps) it draws only while it is the page selected; the log goes on.
 * Deep Sleep issues: none - it is a test display for a node that stays awake.
 */
#ifndef CONTROL_OLED_NETWORK_H
#define CONTROL_OLED_NETWORK_H

#include "_settings.h"
#ifdef ACTUATOR_OLED_WANT
#include "control/oled.h"

#ifndef CONTROL_OLED_NETWORK_REDRAW_MS
  #define CONTROL_OLED_NETWORK_REDRAW_MS 1000 // A frame is ~25ms of I2C at 400kHz
#endif
#ifndef CONTROL_OLED_NETWORK_LOG_MS
  #define CONTROL_OLED_NETWORK_LOG_MS 10000   // Summary line to Serial; 0 = none
#endif
#ifndef CONTROL_OLED_NETWORK_DOWN_MS
  #define CONTROL_OLED_NETWORK_DOWN_MS 45000  // About three LoRaMesher superframes (~14s each), or four readings at 10s
#endif

class Control_Oled_Network : public Control_Oled {
  public:
    Control_Oled_Network(const char* name);
    void loop() override;
  protected:
    unsigned long drawnAt = 0;
    unsigned long loggedAt = 0;
    std::vector<String> lines(); // The lines below the time - the same text drawn and logged
    static String age(unsigned long ms); // "12s", or "DOWN" past CONTROL_OLED_NETWORK_DOWN_MS
    static String shortId(const String& nodeid); // "esp32-60f075" -> "60f075", a hostname to its first part
};

#endif // ACTUATOR_OLED_WANT
#endif // CONTROL_OLED_NETWORK_H
