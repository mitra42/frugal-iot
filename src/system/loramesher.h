// Deep Sleep issues: the mesh has to be re-joined on every wake and routing tables are lost, so deep sleep and a LoRa mesh do not combine well.
/* Frugal IoT - LoRaMesher wrapper
 *
 * Based on examples at https://github.com/LoRaMesher/LoRaMesher
 *
 * Issues: https://github.com/mitra42/frugal-iot/issues/137
 *
 * Notes:
 *    This uses the "radio" library for LoRa rather than Sandeep Mishra's
 *
 * Structure (see "The structure" in docs/MESSAGE_ROUTING.md): System_LoraMesher is the link module - the
 * one object in the system group. It owns the radio, the receive task and the gateway role, and it
 * HAS a router (System_Router_LoRaMesher, below) that serves the nodes for which it is the gateway.
 */
#ifndef SYSTEM_LORAMESHER_H
#define SYSTEM_LORAMESHER_H

#include "_settings.h"
// defined in _settings.h if board has LoRa, can also define in platformio.ini if e.g. have a LoRa shield
#ifdef SYSTEM_LORAMESHER_WANT  // defined in platformio.ini

#include <atomic>
#include <mutex>
#include "loramesher.hpp" // defines namespace loramesher
#include "system/base.h"
#include "system/io.h"
#include "system/router.h"
#include "system/uplink.h"

enum LoraMesherMode {
    LORAMESHER_GATEWAY,
    LORAMESHER_NODE,
    LORAMESHER_UNCONNECTED,
};

extern const __FlashStringHelper* LMstatus[7]; // Size should match .pio/libdeps/heltec_wifi_lora_32_V3/LoRaMesher/src/protocols/lora_mesh/interfaces/i_network_service.hpp

class System_LoraMesher;

// The router half: what a gateway does for the nodes below it. Sends down over LoRa.
class System_Router_LoRaMesher : public System_Router {
  public:
    System_Router_LoRaMesher(System_LoraMesher* link);
  protected:
    System_LoraMesher* link;
    bool sendDown(Node* node, const String& topicPath, const String& payload) override;
};

// The uplink half: this node's way to the broker through a gateway - see system/uplink.h
class System_Uplink_LoRaMesher : public System_Uplink {
  public:
    System_Uplink_LoRaMesher(System_LoraMesher* link) : link(link) { }
    bool connected() override;
    bool publish(const String& topicPath, const String& payload, bool retain, int qos) override;
    bool subscribe(const String& topicPath) override;
    uint8_t cost() override; // SYSTEM_COST_LORAMESHER + the gateway's own cost (its "route" frame)
    const char* uplinkName() override { return "LoRaMesher"; }
    uint8_t hops() override;  // The gateway's own hops + 1, from its "route" frame
    String parent() override; // The gateway's nodeid, from its "route" frame - empty until one comes
  protected:
    System_LoraMesher* link;
};

class System_LoraMesher : public System_Base {
  public:
    System_LoraMesher();
    std::unique_ptr<loramesher::LoraMesher> mesher = nullptr;
    System_Router_LoRaMesher* router;
    System_Uplink_LoRaMesher* uplink; // Registered with System_Messages by System_Frugal
    #ifdef SYSTEM_LORAMESHER_DEBUG
      void printRouteTable();
      void printNetworkStatus();
    #endif
    // == INCOMING (up or downstream)
    // public only because called from the callback - do not use externally
    #ifdef SYSTEM_LORAMESHER_DEBUG
      String lastTopicPath = String(); // Used by printAppData - written on App_LoRa_Recv, unlocked
      String lastPayload = String(); // Used by printAppData - written on App_LoRa_Recv, unlocked
    #endif
    void processReceivedPacket(loramesher::AddressType source, const std::vector<uint8_t>& data);
    // == OUTGOING (up or downstream)
    bool connected();
    // Match mqtt.client profile
    bool publish(const String &topicPath, const String &payload, const bool retain, const int qos);
    // Common to upstream (publish) and downstream (the router's sendDown). Public for the router.
    bool buildAndSend(uint16_t destn, const String &topic, const String &payload, bool retain, int qos);
    // == UPSTREAM
    LoraMesherMode checkRole();
    const __FlashStringHelper* checkRoleString();
    /* Node: our gateway's own cost to the broker, from its "route" frame - see System_Router::loop().
     * Until one arrives, assume a gateway on MQTT, which is what every gateway is today. Set on
     * App_LoRa_Recv, read on the main task, hence atomic. Reset when the gateway changes.
     * Public for System_Uplink_LoRaMesher::cost().
     */
    std::atomic<uint8_t> gatewayCost{SYSTEM_COST_MQTT};
    // The rest of the "route" frame, for display: the gateway's hops and nodeid. Reset with gatewayCost.
    // hops is atomic, as gatewayCost; the String is guarded by gatewayLock. Public for the uplink.
    std::atomic<uint8_t> gatewayHops{1};
    // LoRa hops from us to the gateway, 1 for a neighbour - from LoRaMesher's routing table, in
    // findGatewayNode(). Each costs SYSTEM_COST_LORAMESHER, so a node far out on the mesh does not look
    // as cheap as one beside the gateway when compared with ESP-NOW or mDNS. Public for the uplink.
    std::atomic<uint8_t> gatewayMeshHops{1};
    std::mutex gatewayLock;
    String gatewayNodeid;
    void statusLines(Print* out, bool full) override;
    bool isGateway(); // Public for Control_Oled_Network

  protected:
    unsigned long lostMQTTat = 0;
    bool initialize(); // Try and create the LoraMesher instance
    void setup() override;
    void loop() override;
    void periodically() override;
    bool okToSleep(unsigned long ms, uint16_t how) override;
    void createReceiveMessages();
    void PromoteToNetworkManager();
    bool in_network();
    bool joined(); // Fully in the mesh - unlike in_network(), not while still JOINING. See okToSleep()
    // == INCOMING (up or downstream)
    uint16_t rcvdPacketCounter = 0;
    /*
     * The node's half of getting subscriptions back to a gateway that has lost them - the gateway's
     * half is in System_Router (resubscribePending). The node resends when it goes from not being a
     * node to being one, or its gateway changes (see periodically), or when its gateway asks
     * ("resubscribe", recorded here on App_LoRa_Recv and acted on in loop() on the main task).
     */
    LoraMesherMode lastRole = LORAMESHER_UNCONNECTED;
    uint16_t lastGatewayNodeAddress = loramesher::kBroadcastAddress;
    std::atomic<bool> resubscribeRequested{false}; // Node: our gateway has asked
    // == OUTGOING (up or downstream)
    uint16_t sentPacketCounter = 0;
    bool findGatewayNode();
    // == UPSTREAM
    uint16_t gatewayNodeAddress = loramesher::kBroadcastAddress;
    void dispatch(System_Message &msg) override;

    #ifdef TODO_189_NOT_NEEDED
      LoraMesher::LoraMesherConfig config = LoraMesher::LoraMesherConfig();
    #endif
};

#endif // SYSTEM_LORAMESHER_WANT
#endif // SYSTEM_LORAMESHER_H
