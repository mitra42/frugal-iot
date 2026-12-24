// Deep Sleep issues: none - re-announced in setup(), though anything browsing sees the node disappear and come back.
/* Frugal-IoT - mDNS: peers on the same WiFi, and a peer as an uplink
 *
 * Discovers other Frugal-IoT devices on the same LAN via mDNS (_frugaliot._udp) and exchanges frames
 * (system/frame.h) with them, one UDP datagram each, acknowledged. One router, like every other link
 * (docs/MESSAGE_ROUTING.md):
 *  - A subscription goes to every peer as a "subscribe" frame: "send me what matches, and tell your
 *    uplink to do the same". A peer that has (re)started is sent them all again, and asked for its
 *    own with "resubscribe".
 *  - Anything matching a peer's subscription goes to it, except what this node received over WiFi
 *    (System_Router_MDNS::passesOn): the peer has the same WiFi, so got it directly.
 *  - A peer with a route of its own - one not learned over mDNS - says so in its TXT record (cost,
 *    hops), and a node with nothing cheaper goes up through it, like any other uplink
 *    (System_Uplink_MDNS). Route cost stops loops, as everywhere.
 *
 * Enable with -D SYSTEM_MDNS_WANT in platformio.ini (ESP32 only).
 *
 * Configurable defines (set before including or in platformio.ini):
 *   SYSTEM_MDNS_PORT       UDP port frames are sent to and received on (default 4242)
 *   SYSTEM_MDNS_ACK_MS     How long a send waits for its ack (default 200)
 *   SYSTEM_MDNS_DEBUG      Enable verbose debug prints
 */
#include "_settings.h" // Before the #ifdef - that is where SYSTEM_MDNS_WANT comes from on Arduino

#ifdef SYSTEM_MDNS_WANT

#ifndef SYSTEM_MDNS_H
#define SYSTEM_MDNS_H

#ifndef ESP32
  #error "SYSTEM_MDNS_WANT is only supported on ESP32"
#endif

#include <Arduino.h>
#include <IPAddress.h>
#include <AsyncUDP.h>
#include <atomic>
#include <vector>
#include <forward_list>
#include <mutex>
#include "system/base.h"
#include "system/router.h"
#include "system/uplink.h"

class System_MDNS;

#ifndef SYSTEM_MDNS_FAILS
  #define SYSTEM_MDNS_FAILS 3 // Frames in a row to the uplink peer that fail before it is dropped
#endif
#ifndef SYSTEM_MDNS_MISSES
  #define SYSTEM_MDNS_MISSES 3 // Queries in a row that must miss a peer before it is lost - about 1 in 18 misses one
#endif
#ifndef SYSTEM_MDNS_MAXFRAME
  #define SYSTEM_MDNS_MAXFRAME 1400 // One datagram, with our header, unfragmented in a 1500-byte MTU
#endif

/* The peers that subscribed to something on this node. A peer is addressed by a hash of its nodeid -
 * see addressOf(). One that goes up through us has claimed a node id (relayPermitted), which is what
 * below() tests: those are the nodes /status lists, and that keep the WiFi awake. */
class System_Router_MDNS : public System_Router {
  public:
    explicit System_Router_MDNS(System_MDNS* mdns);
    static uint64_t addressOf(const String& nodeId);
    String routeAdvert() override; // Public: System_MDNS puts it in our TXT record too
    void releaseClaims(uint64_t address); // It has a route of its own now - see System_MDNS::periodically
    bool goesUpThrough(uint64_t address); // below(), for one address. Any task
    bool heldForBelow(const String& topicPath); // A node going up through us subscribed to it. Any task
  protected:
    System_MDNS* const mdns;
    bool sendDown(Node* node, const String& topicPath, const String& payload) override;
    bool passesOn(System_Message& msg, Node* node) override;
    bool below(Node& node) override;
};

// Up through a peer on the same WiFi - the one with the cheapest route, from its TXT record and then its
// "route" frames. Connected only while that peer has a route.
class System_Uplink_MDNS : public System_Uplink {
  public:
    explicit System_Uplink_MDNS(System_MDNS* mdns) : mdns(mdns) { }
    bool connected() override;
    bool publish(const String& topicPath, const String& payload, bool retain, int qos) override;
    bool subscribe(const String& topicPath) override;
    System_Send send(System_Message& m, uint32_t& id) override; // Not a subscription every peer has - see mdns.cpp
    bool overWiFi() override { return true; }
    uint8_t cost() override;  // SYSTEM_COST_MDNS + the peer's own cost
    const char* uplinkName() override { return "mDNS"; }
    uint8_t hops() override;  // The peer's own hops + 1
    String parent() override; // The peer's nodeid
  protected:
    System_MDNS* const mdns;
};

#ifndef SYSTEM_MDNS_PORT
  #define SYSTEM_MDNS_PORT 4242
#endif
#ifndef SYSTEM_MDNS_ACK_MS
  #define SYSTEM_MDNS_ACK_MS 200 // A LAN peer acks in a few ms; this long only when it has gone
#endif

class System_MDNS : public System_Base {
public:
  System_MDNS();
  void setup() override;
  void periodically() override;
  void dispatch(System_Message& msg) override; // Everything to the router, which decides
  void loop() override;                        // The router's loop, frames received, the TXT route
  bool okToSleep(unsigned long ms, uint16_t how) override; // Not while nodes go up through us
  void statusLines(Print* out, bool full) override;
  System_Router_MDNS* router;   // Peers that subscribed here, and nodes going up through us
  System_Uplink_MDNS* uplink;   // Us, up through a peer. Registered with System_Messages by System_Frugal

  // == The peer we go up through - main task only
  String upstreamPeer;                    // Its nodeid; empty if none
  uint8_t upstreamCost = SYSTEM_ROUTE_NONE; // Its own cost, from its TXT record or "route" frames
  uint8_t upstreamHops = 0;
  uint8_t upstreamFails = 0;              // Frames to it in a row that failed
  bool upstreamActive();                  // It is our active uplink
  // A frame (system/frame.h) to a peer; true once it acks. Main task.
  bool sendFrame(const String& nodeId, const String& topicPath, const String& payload, bool retain, int qos);
  // A subscription of ours, to every peer. True once each has it or holds it in unsent - false only
  // with no WiFi. Main task (System_Message::attemptMdns)
  bool subscribeToPeers(const String& topicPath);
  // One subscription to one peer, kept in unsent if it is not acked. Main task
  void subscribePeer(const String& nodeId, const String& topicPath);
  // A frame sent to us - queued on the async_udp task, handled on the main task in loop()
  void frameReceived(const String& fromNodeId, IPAddress ip, const String& frame);
  void dropUpstream(const __FlashStringHelper* why); // The uplink peer failed, went, or looped back

  // True when station WiFi is connected (can reach LAN peers)
  bool connected();

  // Public so the router can find a peer's current address. Main task only.
  struct MdnsPeer {
    String  nodeId;
    IPAddress ip;
    uint16_t port;
    uint8_t cost = SYSTEM_ROUTE_NONE; // Its route, from its TXT record - SYSTEM_ROUTE_NONE if none or older firmware
    uint8_t hops = 0;
    uint8_t missed = 0; // Queries in a row that have not found it - see SYSTEM_MDNS_MISSES
  };
  MdnsPeer* peerNamed(const String& nodeId); // nullptr if not (yet) found. Main task
  std::forward_list<MdnsPeer>         _peers;

private:
  bool started = false;
  String advertised; // "<cost> <hops>" last put in our TXT record, so it is set on a change only
  void advertiseRoute();
  void chooseUpstreamPeer();
  void handleFrame(const String& fromNodeId, const String& frame); // Main task
  struct RxFrame { String from; IPAddress ip; String frame; };
  void heardFrom(const String& nodeId, IPAddress ip); // A frame from it: it is a peer, at that address
  std::mutex rxLock;
  std::forward_list<RxFrame> rxFrames; // Filled on the async_udp task, emptied in loop() - newest first, so reversed there
  struct Unsent { String peer; String topicPath; };
  std::forward_list<Unsent> unsent; // Subscriptions a peer did not ack. Main task only
  void retryUnsent();                       // From periodically()
  void forgetUnsent(const String& nodeId);  // The peer is lost, or is about to be sent them all
  void onNewPeer(const String& nodeId);
  void onPeerLost(const String& nodeId);
  AsyncUDP udp;
  uint16_t txSeq = 0;                  // Of the last frame sent. Main task
  std::atomic<uint16_t> awaiting{0};   // The seq sendDatagram is waiting on an ack for, 0 if none
  std::atomic<bool> acked{false};      // Set on the async_udp task
  bool sendDatagram(IPAddress ip, uint16_t port, const std::vector<uint8_t>& frame);
  void packetReceived(AsyncUDPPacket& packet); // The async_udp task
};

#endif // SYSTEM_MDNS_H
#endif // SYSTEM_MDNS_WANT
