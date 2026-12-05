/* Frugal-IoT - System_Uplink: a way towards the broker
 *
 * See docs/NETWORK_ROUTING_PHASE0_PLAN.md. System_Messages holds a list of these and sends every
 * outgoing message and subscription through the active one - the connected uplink with the fewest
 * hops to the broker.
 *
 * Not a System_Base: a link module (System_MQTT, System_LoraMesher...) is what sits in the system
 * group, and it HAS an uplink - a small subclass of this, defined beside the module, that calls it.
 */
#ifndef SYSTEM_UPLINK_H
#define SYSTEM_UPLINK_H

#include <Arduino.h>

class System_Uplink {
  public:
    virtual ~System_Uplink() = default;
    virtual bool connected() = 0;  // Could take a message right now
    // As MQTT: false if it could not be sent now, so it stays queued and is retried
    virtual bool publish(const String& topicPath, const String& payload, bool retain, int qos) = 0;
    virtual bool subscribe(const String& topicPath) = 0;
    // Hops to the broker: 0 means this IS the broker connection. Fixed in Phase 0 (MQTT 0, LoRa 1),
    // which is what makes System_Messages prefer MQTT, as it always has.
    virtual uint8_t hops() = 0;
    virtual const char* uplinkName() = 0;  // For /status and debug
};

#endif // SYSTEM_UPLINK_H
