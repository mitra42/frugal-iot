/* Frugal-IoT - System_Uplink: a way towards the broker
 *
 * See docs/MESSAGE_ROUTING.md (rule 1) and docs/NETWORK_ROUTING_PHASE1_PLAN.md. System_Messages holds
 * a list of these and sends every outgoing message and subscription through the active one - the
 * connected uplink with the lowest route cost, chosen in System_Messages::chooseUplink().
 *
 * Route cost: each link has a cost, and a route's cost is the sum along the path to the broker, so a
 * cheap link with a costly one behind it loses to a direct one. SYSTEM_ROUTE_NONE means no route at
 * all: such an uplink can still deliver to the node it reaches (the LCD case), so it is used, but
 * only when nothing with a route is connected.
 *
 * Not a System_Base: a link module (System_MQTT, System_LoraMesher...) is what sits in the system
 * group, and it HAS an uplink - a small subclass of this, defined beside the module, that calls it.
 */
#ifndef SYSTEM_UPLINK_H
#define SYSTEM_UPLINK_H

#include <Arduino.h>

#define SYSTEM_ROUTE_NONE 255 // cost(): no route to the broker

// Cost of each link - see "Route cost" in docs/NETWORK_ROUTING_PHASE1_PLAN.md
#ifndef SYSTEM_COST_MQTT
  #define SYSTEM_COST_MQTT 1        // MQTT over WiFi
#endif
#ifndef SYSTEM_COST_ESPNOW
  #define SYSTEM_COST_ESPNOW 2
#endif
#ifndef SYSTEM_COST_LORAMESHER
  #define SYSTEM_COST_LORAMESHER 10
#endif
#ifndef SYSTEM_COST_MDNS
  #define SYSTEM_COST_MDNS 1        // To a peer on the same WiFi - a LAN hop, as MQTT's
#endif

#ifndef SYSTEM_UPLINK_CONFIRM_MS
  #define SYSTEM_UPLINK_CONFIRM_MS 10000 // confirmTimeoutMs() default: unconfirmed this long, a message goes back
#endif

class System_Message; // system/message.h, which includes this file

/* What send() did with a message - see docs/UPLINK_ASYNC_PLAN.md, "A message's life" */
enum System_Send : uint8_t {
  SEND_NOT_NOW,   // Not taken - it stays queued and is retried
  SEND_DONE,      // Delivered, or as far as this uplink can tell: never enters inFlight
  SEND_IN_FLIGHT, // Taken, and will be confirmed later with System_Messages::confirmed(this, id, ok)
};

// A link's cost added to the cost of the route behind it - SYSTEM_ROUTE_NONE if there is none, or the
// sum would reach it
inline uint8_t routeCost(const uint8_t linkCost, const uint8_t behind) {
  const unsigned int sum = (unsigned int)linkCost + behind;
  return ((behind >= SYSTEM_ROUTE_NONE) || (sum >= SYSTEM_ROUTE_NONE)) ? SYSTEM_ROUTE_NONE : (uint8_t)sum;
}

class System_Uplink {
  public:
    virtual ~System_Uplink() = default;
    virtual bool connected() = 0;  // Could take a message right now
    // As MQTT: false if it could not be sent now, so it stays queued and is retried
    virtual bool publish(const String& topicPath, const String& payload, bool retain, int qos) = 0;
    virtual bool subscribe(const String& topicPath) = 0;
    /* What System_Messages calls to send a message or subscription up. The default calls publish()
     * or subscribe() and returns SEND_DONE or SEND_NOT_NOW - synchronous, as ESP-NOW, LoRaMesher and
     * MQTT on ESP8266 are. An uplink that confirms later overrides it, returns SEND_IN_FLIGHT with an
     * id of its choosing, and calls System_Messages::confirmed(this, id, ok) - from any task - when it
     * knows. Defined in message.cpp, which has System_Message. */
    virtual System_Send send(System_Message& m, uint32_t& id);
    virtual uint8_t room() { return 1; } // How many more it can take now. Asked before each send()
    virtual bool overWiFi() { return false; } // MQTT and mDNS: a peer's subscription is not sent up it (rule 5)
    virtual unsigned long confirmTimeoutMs() { return SYSTEM_UPLINK_CONFIRM_MS; } // Then it goes back
    // Route cost from this node to the broker through this uplink, or SYSTEM_ROUTE_NONE. May change
    // at any time, e.g. when what is behind it changes; System_Messages asks each loop().
    virtual uint8_t cost() = 0;
    virtual const char* uplinkName() = 0;  // For /status and debug
    /* For display only - frugal_iot/hops and frugal_iot/uplink, /status, the portal. Nothing chooses
     * by them: cost() does that. hops: links from this node to the broker through this uplink - 1 for
     * MQTT, the relay's or gateway's own hops plus 1 for the others. parent: what is at the other end
     * of this link - the relay's or gateway's nodeid, or for MQTT the broker's host name. Empty if not
     * known yet (a LoRa gateway on older firmware does not say). */
    virtual uint8_t hops() { return 1; }
    virtual String parent() { return String(); }
};

#endif // SYSTEM_UPLINK_H
