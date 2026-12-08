// Deep Sleep issues: none - re-announced in setup(), though anything browsing sees the node disappear and come back.
/* Frugal-IoT - mDNS peer-to-peer messaging
 *
 * Discovers other Frugal-IoT devices on the same LAN via mDNS (_frugaliot._tcp)
 * and exchanges messages directly over HTTP, in parallel with MQTT.
 *
 * Enable with -D SYSTEM_MDNS_WANT in platformio.ini (ESP32 only).
 *
 * Configurable defines (set before including or in platformio.ini):
 *   SYSTEM_MDNS_ENDPOINT   HTTP path for incoming peer messages (default "/")
 *   SYSTEM_MDNS_PORT       Port to register and POST to (default 80)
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
#include <forward_list>
#include <mutex>
#include "system/base.h"
#include "system/router.h"

class System_MDNS;

/* Pushing to peers what they subscribed to on this node. A peer is not below this node - it has its
 * own way to the broker - so only what THIS node sends is passed on: its own messages, and what it
 * relays up from nodes below (System_MDNS::dispatch gives the router loopbacks only). A message from
 * the broker has reached the peer directly in most topologies, and so has one from another peer.
 * And a peer's subscription is not made upstream on its behalf (subscribesUpstream false).
 * A peer is known by its nodeid, so its router address is a hash of that - see addressOf().
 */
class System_Router_MDNS : public System_Router {
  public:
    explicit System_Router_MDNS(System_MDNS* mdns);
    static uint64_t addressOf(const String& nodeId);
    // A peer subscribes to a topic on this node: records its nodeid, then subscribeFrom(). Any task.
    void subscribeFromPeer(const String& nodeId, const String& topicPath);
  protected:
    System_MDNS* const mdns;
    bool sendDown(Node* node, const String& topicPath, const String& payload) override;
};

#ifndef SYSTEM_MDNS_ENDPOINT
  #define SYSTEM_MDNS_ENDPOINT "/"
#endif
#ifndef SYSTEM_MDNS_PORT
  #define SYSTEM_MDNS_PORT 80
#endif

class System_MDNS : public System_Base {
public:
  System_MDNS();
  void setup() override;
  void periodically() override;
  void dispatch(System_Message& msg) override; // Loopbacks on to the router
  void loop() override;                        // Router's loop - sends what is queued for peers
  System_Router_MDNS* router;

  // True when station WiFi is connected (can reach LAN peers)
  bool connected();

  // Called by System_Message::attemptMdns() — route a message to the peer whose nodeId
  // appears as the third segment of the topic path (org/project/nodeId/...).
  // Returns true if a matching peer was found and the HTTP POST succeeded.
  bool publishToPeer(const String& topicPath, const String& payload,
                     bool retain, uint8_t qos);

  // Called by the STA-side POST handler (AsyncTCP task) when a peer asks for our subscriptions again -
  // see "resubscribe" in mdns.cpp. Only records it; loop() sends them, on the main task.
  void resubscribeRequested(const String& peerNodeId);

  // Called by the STA-side POST handler (AsyncTCP task) when a peer registers a subscription.
  // subscriberNodeId comes from the peer's X-Frugal-Device request header (set on
  // every httpPost() this library sends) rather than a reverse IP lookup in _peers —
  // that would race against our own mDNS discovery of the subscribing peer.
  void addPeerSubscription(const String& topicPath, const String& subscriberNodeId);

  // Called by attemptMdns() — notifies any already-known mDNS peer whose nodeId
  // matches this subscription's topic prefix. Returns true if a matching peer was
  // found and the HTTP POST succeeded.
  bool notifyPeersOfSubscription(const String& topicPath);

  // HTTP POST helper — also used by System_Messages::subscribeViaMdns.
  bool httpPost(IPAddress ip, uint16_t port,
                const String& name, const String& value);

  // Public so System_Router_MDNS::sendDown can find a peer's current address. Main task only.
  struct MdnsPeer {
    String  nodeId;
    IPAddress ip;
    uint16_t port;
  };
  std::forward_list<MdnsPeer>         _peers;

private:
  // Peers that asked for our subscriptions again. Filled on the AsyncTCP task, emptied in loop().
  std::mutex resubscribeLock;
  std::forward_list<String> resubscribePending;
  void onNewPeer(const String& nodeId, IPAddress ip, uint16_t port);
  void onPeerLost(const String& nodeId);
  static String urlEncode(const String& s);
};

#endif // SYSTEM_MDNS_H
#endif // SYSTEM_MDNS_WANT
