/* Frugal-IoT - System_Router: serving the nodes below this one, whatever link they are on
 *
 * See docs/MESSAGE_ROUTING.md ("The structure", and rules 4-6 and 23-28).
 *
 * A node relays for the nodes below it - those that reach the broker through it. For them it has to:
 *  - check what they send up (relayPermitted), and pass it on with messages->send()
 *  - remember what they subscribed to, and subscribe upstream on their behalf
 *  - send them every message matching one of those subscriptions (dispatch), queueing what cannot go
 *    yet, and keeping only the newest value per topic while it waits
 *  - ask a node for its subscriptions again if this node has lost them (resubscribe)
 * None of that depends on the link, so it lives here. A link subclass supplies sendDown(), and its
 * receive path calls subscribeFrom() and upstreamFrom().
 *
 * Not a System_Base: a link module (System_LoraMesher, System_MDNS...) is what sits in the system
 * group, and it HAS a router. Its dispatch() and loop() call the router's.
 *
 * Threads: a link may call subscribeFrom()/upstreamFrom() from its own receive task (LoRaMesher's
 * App_LoRa_Recv does). routerLock guards everything both sides touch. It is taken inside
 * System_Messages' lock (dispatch() runs under it), so it must NEVER be held while calling into
 * frugal_iot.messages - that would take the two locks in the other order.
 *
 * -D SYSTEM_ROUTER_DEBUG prints routing changes on every link: a node moving address, a peer gaining a
 * route of its own, the mDNS uplink peer chosen or dropped, a loop dropped, a control frame ignored.
 */
#ifndef SYSTEM_ROUTER_H
#define SYSTEM_ROUTER_H

#include "_settings.h"
#ifdef ESP32 // std::mutex, and every link with a router is ESP32 only

#include <Arduino.h>
#include <algorithm>
#include <forward_list>
#include <list>
#include <mutex>
#include <vector>

class System_Message;

// Most messages a router holds for nodes it cannot reach yet. Bounded because a node that has gone
// for good would otherwise collect them forever. Was SYSTEM_LORAMESHER_DOWNSTREAM_MAX.
#ifndef SYSTEM_ROUTER_DOWNSTREAM_MAX
  #define SYSTEM_ROUTER_DOWNSTREAM_MAX 16
#endif
// After a failed send down to a node, wait this long before trying it again - or until it is heard from.
// Was SYSTEM_ESPNOW_CHILD_RETRY_MS.
#ifndef SYSTEM_ROUTER_DOWN_RETRY_MS
  #define SYSTEM_ROUTER_DOWN_RETRY_MS 10000
#endif

/* One node below, as a router knows it. Created the first time an address is heard from; nodeid is
 * empty until the node claims one (see relayPermitted). Records are never erased while the router
 * exists, so a pointer held by a subscription or a queued message cannot dangle.
 * An address may speak for more than one node: a relay below sends up for the nodes below it as well
 * as for itself, and nothing in a frame says which is which. nodeid is the first one claimed -
 * normally the node's own - and relayed the rest. forgetNode() releases all of them.
 * Top level rather than nested in System_Router so that system/message.h can declare it - a
 * System_Message remembers which node it came up from (fromNode), for split horizon.
 */
struct System_RouterNode {
  const uint64_t address;  // the link's own address - a LoRa address, a MAC...
  String nodeid;
  std::vector<String> relayed; // Other node ids this address has claimed - nodes below it, if a relay
  unsigned long lastHeard = 0;  // millis() of its last subscription or message up, for expireNodes()
  bool resubscribeAsked = false; // Asked for its subscriptions since it last sent one - see upstreamFrom
  // Does this address speak for that node id?
  bool speaksFor(const String& id) const {
    return (nodeid == id) || (std::find(relayed.begin(), relayed.end(), id) != relayed.end());
  }
  // What was last told to this node in a "route" frame (see System_Router::loop), so a change is
  // sent once. Empty means "not told yet". Under routerLock, as subscribeFrom clears it on any task.
  String routeTold;
  // millis() of the last send down to it that failed, 0 if the last one got through - see
  // sendDownstreamQueued. Main task only.
  unsigned long downFailedAt = 0;
  System_RouterNode(uint64_t address) : address(address) { }
};

class System_Router {
  public:
    using Node = System_RouterNode;
    explicit System_Router(const char* routerName);
    virtual ~System_Router() = default;

    // == From the link's receive path - any task
    // A node asks for a topic: remember it, and subscribe upstream on its behalf
    void subscribeFrom(uint64_t from, const String& topicPath);
    // A node sends a message up: check it, and pass it on
    void upstreamFrom(uint64_t from, const String& topicPath, const String& payload, bool retain, int qos);
    /* May this address have this topic relayed for it? Checks the organization/project prefix, and
     * that it is not this node's own id come back round a loop, and records the node id as this
     * address's. One address may claim several node ids (a relay speaks for the nodes below it), and
     * a node id belongs to the last address to claim it - a node that changes relay moves with it.
     * Reports and returns false when it may not. Public so the tests can ask directly.
     */
    bool relayPermitted(uint64_t from, const String& topicPath, const String& payload = String());
    bool subscribePermitted(const String& topicPath); // Within org/project? Reports if not

    // == From the link module, main task
    void dispatch(System_Message& msg);   // Match a message against subscriptions - queue it down
    void loop();                          // Ask for resubscriptions, tell nodes our cost, send what is queued
    /* A node has gone (mDNS: its peer stopped answering). Drops its subscriptions, and anything queued
     * for it or waiting to ask it to resubscribe, and releases the node ids it claimed. Its record
     * stays, so a message already in flight
     * with fromNode pointing at it is still safe, and a node that comes back gets its old record.
     * Main task (it touches the downstream queue). */
    void forgetNode(uint64_t address);
    /* Forget every node not heard from (no subscription, no message up) for timeoutMs - see
     * forgetNode. For a link with no other way to tell that a node has gone: LoRaMesher. A node that
     * comes back is asked for its subscriptions with its first message. Main task. */
    void expireNodes(unsigned long timeoutMs);
    /* One line per live node below - one holding a subscription, as every node does while it is there
     * (its set/#) - for /status, as the link module's: "<moduleId>/below <nodeid> <address>". A relay
     * gets a line for each node id it speaks for, all with its address. Main task. */
    void statusLines(Print* out, const char* moduleId);
    size_t nodesBelow(); // How many lines statusLines() would print

  protected:
    // Send one message down to a node. False if it could not go now - it stays queued and is retried.
    virtual bool sendDown(Node* node, const String& topicPath, const String& payload) = 0;
    /* The "route" frame's payload, "<cost> <hops> <nodeid>" - see loop(). This node's own route by
     * default; a link may offer less, as mDNS does not pass on a route learned over mDNS. Main task. */
    virtual String routeAdvert();
    /* Does a message matching this node's subscription go to it? Always, but back to the node it came
     * up from (split horizon, in dispatch()). mDNS also holds back what came over WiFi. Caller holds
     * routerLock. */
    virtual bool passesOn(System_Message& msg, Node* node) { return true; }
    /* Is this node below us, for statusLines() and nodesBelow()? On a tree link every node holding a
     * subscription is. On mDNS a peer subscribes without being below. Caller holds routerLock. */
    virtual bool below(Node& node) { return hasSubscriptionFrom(&node); }
    const char* routerName;  // for messages, e.g. "LoRaMesher"
    uint16_t subscribeFlags = 0; // On the subscriptions made upstream for its nodes: MsgFromMDNS on mDNS - see System_Messages::subscribe
    // Guards nodes, subscriptions and resubscribePending. See the note at the top about lock order.
    std::mutex routerLock;
    std::forward_list<Node> nodes;  // forward_list: elements never move, so a Node* stays valid
    Node* nodeAt(uint64_t address); // Find or create. Caller holds routerLock
    struct Subscription { String topicPath; Node* node; };
    std::forward_list<Subscription> subscriptions;
    bool hasSubscriptionFrom(Node* node); // Caller holds routerLock
    /*
     * Getting subscriptions back to a router that has lost them.
     *
     * A router holds its nodes' subscriptions only in RAM, so they are gone when it restarts. Two
     * triggers, for the two ways that can go:
     * - The node notices: e.g. on LoRa it goes from not being a node to being one, or its gateway
     *   changes. It resends its subscriptions. That is the link's (uplink side's) business.
     * - The node does not notice, because the router was back before its route timed out, or because
     *   the router forgot it (expireNodes) while it slept. The router notices instead: a message
     *   arrives from a node it holds no subscriptions for (every node subscribes to at least its own
     *   set/#), and it sends that node "resubscribe". Once until the node sends a subscription, as
     *   the node may send several more before the answer comes back; but a discovery packet always
     *   asks again, in case the first ask was lost.
     * The receive path only records who to ask, here; loop() asks, on the main task.
     */
    std::forward_list<Node*> resubscribePending;
    // Waiting to go down to nodes, so a send the link refuses (queue full, no route yet) is retried
    // from loop() rather than lost. Main task only (dispatch and loop), so not locked.
    struct Downstream { Node* node; String topicPath; String payload; };
    std::list<Downstream> downstream;
    void queueDownstream(Node* node, const String& topicPath, const String& payload);
    void sendDownstreamQueued();
};

#endif // ESP32
#endif // SYSTEM_ROUTER_H
