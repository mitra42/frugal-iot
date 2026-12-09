/* Frugal IoT - message class
 *
 * This is a common class used by MQTT and LoraMesher 
 * 
 * Messages are either:
 * Upstream. Module -> outgoing queue -> MQTT or LoRaMesher
 * Relayed Upstream: LoRaMesher -> MQTT -> Broker
 * 
 * And for Upstream each of these is split between subscriptions and 
 * 
 * or Downstream Broker -> MQTT -> module
 * or Relayed Downstream: MQTT -> LoRaMesher -> Module 
 *
 * There is also some reflection - i.e. where an Upstream message is reflected downstream 
 * to a different subscriber instead of going via the broker. 
 * 
 * Rules: (TODO)
 * 
 */

#include <Arduino.h>
#include <list>
#include <forward_list>
#include "system/message.h"
#include "system/uplink.h"
#include "system/frugal.h" // for frugal_iot
#include "misc.h" // heap_print
#ifdef ESP32
  #include "esp_task_wdt.h" // TODO-125
#endif


// Note Strings passed must be safe - copy before calling this if going to go out of scope.
System_Message::System_Message(const String& topicPath, const String& payload, const bool retain, const int qos, const uint16_t flags)
: topicPath(topicPath), payload(payload), retain(retain), qos(qos), flags_(flags) {}

// Called implicitly from outgoing.emplace in System_Messages::subscribe
System_Message::System_Message(const String& topicPath, const uint16_t flags) // For subscriptions only
: System_Message(topicPath, String(), false, 0, MsgIsSubscription | flags) {}

#ifdef ESP32
  #define LOCK_LISTS std::lock_guard<std::recursive_mutex> listsGuard(listsLock)
#else
  #define LOCK_LISTS // ESP8266 has only one task
#endif

System_Messages::System_Messages() 
: System_Base("messages", "Messages"),
topicPrefix()
{ }

void System_Messages::buildTopicPrefix() {
    topicPrefix = frugal_iot.org + F("/") + frugal_iot.project + F("/") + frugal_iot.nodeid + F("/");
    subscribe(path("set/#"));  // Main subscription to all changes sent to this node
}
// Note this setup might be done early (and called twice), rather than in frugal_iot.setup 
void System_Messages::setup() {
  if (!topicPrefix.length()) { // Check if already done
    // Nothing to read from disk so not calling readConfigFromFS 
    // e.g. "dev/developers/esp32-12345/" prefix of most topics
    buildTopicPrefix();
  }
}

void System_Messages::loop() {
  LOCK_LISTS;
  chooseUplink(millis());
  applyConfirmations();
  checkInFlight(millis()); // After chooseUplink(): what is in flight on an uplink just left goes back
  publishRoute();
  sendOutgoingQueued(); // Upstream
  dispatchIncomingQueued();
}

// =========== Helpers =====================
// Convert a twig e.g. "set/#" to path e.g. dev/developers/esp123/sht/temperature
String System_Messages::path(char const * const topicTwig) { // TODO find other places do this and replace with call to TopicPath
    setup(); // Allow control wiring before setup by doing setup early
  return topicPrefix + topicTwig;
}
// Convert a twig e.g. "set/#" to path e.g. dev/developers/esp123/sht/temperature
String System_Messages::setPath(char const * const topicTwig) { // TODO find other places do this and replace with call to TopicPath
    setup(); // Allow control wiring before setup by doing setup early
  return topicPrefix + "set/" + topicTwig;
}
// Convert a twig e.g. sht/temperature to path e.g. dev/developers/esp123/sht/temperature
String System_Messages::path(const String topicTwig) { // TODO find other places do this and replace with call to TopicPath
  setup(); // Allow control wiring before setup by doing setup early
  return topicPrefix + topicTwig; // e.g. dev/lotus/esp1234/sht/temperature or .../temperature/max
}
String System_Messages::path(const char* id, char const * const twig) { // TODO find other places do this and replace with call to TopicPath
  setup(); // Allow control wiring before setup by doing setup early
  return topicPrefix + id + "/" + twig; // Note topicPrefix ends in "/"
}
String System_Messages::path(const char* id, const String& twig) { // TODO find other places do this and replace with call to TopicPath
  setup(); // Allow control wiring before setup by doing setup early
  return topicPrefix + id + "/" + twig; // Note topicPrefix ends in "/"
}
String System_Messages::path(const char* id,  const char* const leaf, const char* const leafparm) { // TODO find other places do this and replace with call to TopicPath
  setup(); // Allow control wiring before setup by doing setup early
  return topicPrefix + id + "/" + leaf + "/" + leafparm; // Note topicPrefix ends in "/"
}

// ============ UPSTREAM ====== MODULES -> (queue -> LoRaMesher) -> queue -> MQTT -> Broker 

// Upstream: module => queued
void System_Messages::subscribe(const String topicPath, const uint16_t flags) { // flags: MsgFromMDNS, or 0
  LOCK_LISTS;
  /* Dont resubscribe - whether it has been sent, is queued, or is on its way. Not only the sent ones:
   * on a slow uplink (LoRa, ~14 s a frame) a router asked again for a node's subscriptions before the
   * first went queued a copy each time, and every copy went up (seen on the mDNS uplink check).
   * A copy made for an mDNS peer does not cover one of our own, or one for a node below: those go to
   * the peers as well (rule 24), and that one does not (rule 5). */
  #ifdef SYSTEM_MDNS_WANT
    const uint16_t peerOnly = MsgFromMDNS;
  #else
    const uint16_t peerOnly = 0;
  #endif
  auto covers = [&](System_Message& m) {
    return m.isSubscription() && (m.topicPath == topicPath) && (!(m.flags_ & peerOnly) || (flags & peerOnly));
  };
  bool known = false;
  for (System_Message& sub : subscriptions) {
    known = known || covers(sub);
  }
  for (System_Message& m : outgoing) {
    known = known || covers(m);
  }
  for (InFlight& f : inFlight) {
    known = known || covers(f.message);
  }
  // Send subscription upstream UNLESS its a purely local !set subscription, in which case it can only be created 
  // locally and will be reflected by Messages loopback without a subscription. 
  if (!known && (! topicPath.startsWith(frugal_iot.messages->topicPrefix) 
       || topicPath.substring(frugal_iot.messages->topicPrefix.length()).startsWith("set/"))) {
    outgoing.emplace(insertAt(PRIORITY_URGENT), topicPath, flags); // Implicit new Message (subscription)
  }
}

// Upstream: module => queue outgoing (no reflection)
void System_Messages::sendRemote(const String topicPath, const String payload, bool retain, uint8_t qos, uint16_t flags, const System_Priority priority) { // priority defaults to PRIORITY_URGENT
  LOCK_LISTS;
  // Instead of pushing a new message, update the payload - of a queued MESSAGE on this topic, not a
  // queued subscription to it. Matching a subscription folded the value into it, and the value was
  // never sent: e.g. a gateway relaying a node's reading up before a subscription to that reading
  // (from another node, or a wired input here) had gone. Found by test_router on network-routing.
  // The discovery topic, org/project, is shared by every node, with the nodeid as the payload, so
  // there only the same node's is replaced. Otherwise a relay's own discovery and a node's below it
  // replaced each other, and only one got sent (seen on hardware check 3).
  // (findQueued() is that match.)
  const auto it = findQueued(topicPath, payload);
  if (it != outgoing.end()) {
    System_Message& sm = *it;
    #ifdef SYSTEM_MESSAGE_DEBUG
      Serial.print(F("Updating queued ")); Serial.print(topicPath); Serial.print(" "); Serial.print(sm.payload); Serial.print("->"); Serial.println(payload);
    #endif
    sm.payload = payload;
    // A more urgent sender moves it up - e.g. a reading replacing a startup echo of the same
    // value. A less urgent one leaves it where it is: the topic was already wanted sooner.
    if (priority < sm.priority) {
      sm.priority = priority;
      outgoing.splice(insertAt(priority), outgoing, it);
    }
  } else {
    #ifdef SYSTEM_MESSAGE_DEBUG
      Serial.print("Queueing "); Serial.print(topicPath); Serial.print("="); Serial.println(payload);
    #endif
    auto added = outgoing.emplace(insertAt(priority), topicPath, payload, retain, qos, flags);  // Implicit new Message
    added->priority = priority;
  }
}

// The queued message one on this topic would replace: a MESSAGE, not a subscription to the topic, and
// on the shared discovery topic only the same node's (see sendRemote())
std::list<System_Message>::iterator System_Messages::findQueued(const String& topicPath, const String& payload) {
  const bool sharedTopic = (topicPath == (frugal_iot.org + "/" + frugal_iot.project));
  auto it = outgoing.begin();
  while ((it != outgoing.end()) && (it->isSubscription() || (it->topicPath != topicPath) || (sharedTopic && (it->payload != payload)))) {
    ++it;
  }
  return it;
}

// Where a message of this priority goes back in outgoing: before every message as urgent or less, so
// one that was sent and has to go again is next in its class
std::list<System_Message>::iterator System_Messages::insertFrontAt(const System_Priority priority) {
  auto it = outgoing.begin();
  while ((it != outgoing.end()) && (it->priority < priority)) {
    ++it;
  }
  return it;
}

// Where a message of this priority goes in outgoing: after every message as urgent or more, so
// outgoing stays in priority order, first in first out within each.
std::list<System_Message>::iterator System_Messages::insertAt(const System_Priority priority) {
  auto it = outgoing.begin();
  while ((it != outgoing.end()) && (it->priority <= priority)) {
    ++it;
  }
  return it;
}

// Upstream: module => queue for MQTT and queue loopback
void System_Messages::send(const String topicPath, const String payload, bool retain, uint8_t qos, const System_Priority priority) { // priority defaults to PRIORITY_URGENT
  // Note we have to make two messagesas they will be queued (and deleted) separately
  // TODO-210 may need to pass in flags to send, but not clear any but 0x00
  sendRemote(topicPath, payload, retain, qos, 0x00, priority);
  // This does a local loopback, if anything is listening for this message it will get it twice - once locally and once via server.
  queueLoopback(topicPath, payload);
}
void System_Messages::send(const String topicPath, const String payload, bool retain, uint8_t qos, System_RouterNode* const fromNode) {
  sendRemote(topicPath, payload, retain, qos, 0x00);
  queueLoopback(topicPath, payload, fromNode);
}

// Upstream queued => the active uplink (+ subscriptions to mDNS peers, independently, in parallel)
// Queued messages are offered in order, so one the uplink can't take yet (SEND_NOT_NOW) doesn't
// block later ones behind it, nor mDNS delivery. One the uplink takes is gone from outgoing:
// delivered (SEND_DONE), or into inFlight until confirmed (SEND_IN_FLIGHT) - docs/UPLINK_ASYNC_PLAN.md.
// An uplink that sends before returning (SEND_DONE - ESP-NOW, LoRaMesher, MQTT on ESP8266) gets only
// ONE per tick: an MQTT QoS 1 publish waits for the broker's ack, ~500ms here, and sending the whole
// queue in one tick held loop() up for seconds - long enough that a gateway's ESP-NOW answers missed
// every prober's window (docs/UPLINK_ASYNC_PLAN.md step 0). One that confirms later (SEND_IN_FLIGHT -
// MQTT on ESP32) returns at once, so takes as many as its room() allows. mDNS peers get every subscription each tick.
void System_Messages::sendOutgoingQueued() {
  // The countdown - see urgentBeforeNext in message.h
  uint16_t urgentQueued = 0;
  bool otherQueued = false;
  for (System_Message& m : outgoing) {
    if (m.priority == PRIORITY_URGENT) {
      urgentQueued++;
    } else {
      otherQueued = true;
    }
  }
  if (!otherQueued) {
    countdownArmed = false;
  } else if (!countdownArmed) {
    countdownArmed = true;
    urgentBeforeNext = urgentQueued; // Those queued before it go first
  }
  bool sentOne = false;
  for (auto it = outgoing.begin(); it != outgoing.end(); ) {
    System_Message& m = *it;
    #ifdef SYSTEM_MDNS_WANT
      if (frugal_iot.mdns) {
        m.attemptMdns(); // A subscription to every peer - doesn't affect whether m is popped below
      }
    #endif
    const bool urgent = (m.priority == PRIORITY_URGENT);
    const bool itsTurn = !(urgent && countdownArmed && (urgentBeforeNext == 0)); // Else a non-urgent one's
    System_Send result = SEND_NOT_NOW;
    #ifdef SYSTEM_MDNS_WANT
      // Rule 5: a peer's subscription does not go up over WiFi - the peer is on it, and did that itself -
      // unless the peer goes up through us. Taken as delivered, so it goes up a switch to LoRa or ESP-NOW.
      const bool notOverWiFi = active && active->overWiFi() && m.isSubscription() && m.isFromMDNS()
        && frugal_iot.mdns && !frugal_iot.mdns->router->heldForBelow(m.topicPath);
    #else
      const bool notOverWiFi = false;
    #endif
    if (notOverWiFi) {
      result = SEND_DONE;
      delivered(m);
    } else if (!sentOne && itsTurn && active && active->room()) { // Otherwise its turn upstream is a later tick
      uint32_t id = 0;
      result = active->send(m, id);
      if (result == SEND_IN_FLIGHT) {
        inFlight.push_back({m, active, id, millis()});
      } else if (result == SEND_DONE) {
        delivered(m);
      }
    }
    if (result == SEND_NOT_NOW) {
      ++it;
    } else {
      if (urgent) {
        urgentQueued--;
        if (urgentBeforeNext) { urgentBeforeNext--; }
      } else {
        urgentBeforeNext = urgentQueued; // Re-armed with the urgent ones waiting now
      }
      sentOne = sentOne || ((result == SEND_DONE) && !notOverWiFi);
      it = outgoing.erase(it); // Note this should delete m and free up the memory
    }
  }
}

// The default for an uplink that delivers before returning - see system/uplink.h. False from
// publish() means it could not be sent now; true that it was sent, or is unsendable (MQTT says so for
// one too big), so it is not retried.
System_Send System_Uplink::send(System_Message& m, uint32_t& id) {
  const bool ok = m.isSubscription() ? subscribe(m.topicPath) : publish(m.topicPath, m.payload, m.retain, m.qos);
  return ok ? SEND_DONE : SEND_NOT_NOW;
}

void System_Messages::delivered(System_Message& m) {
  if (m.isSubscription()) {
    subscriptions.push_front(m);
  }
}

// Back to the front of its priority, as it was next to go: unless a newer value of the topic has been
// queued since, which wins, or the subscription is queued again already (a switch re-queues them)
void System_Messages::putBack(System_Message& m) {
  bool queued = false;
  if (m.isSubscription()) {
    for (System_Message& q : outgoing) {
      queued = queued || (q.isSubscription() && (q.topicPath == m.topicPath));
    }
  } else {
    queued = (findQueued(m.topicPath, m.payload) != outgoing.end());
  }
  if (!queued) {
    outgoing.insert(insertFrontAt(m.priority), m);
  }
}

void System_Messages::confirmed(System_Uplink* const uplink, const uint32_t id, const bool ok) {
  LOCK_LISTS;
  confirmations.push_back({uplink, id, ok});
}

void System_Messages::applyConfirmations() {
  for (const Confirmation& c : confirmations) {
    auto it = inFlight.begin();
    while ((it != inFlight.end()) && !((it->uplink == c.uplink) && (it->id == c.id))) {
      ++it;
    }
    if (it != inFlight.end()) { // Else already put back - a duplicate will go, which is accepted
      if (c.ok) {
        delivered(it->message);
      } else {
        putBack(it->message);
      }
      inFlight.erase(it);
    }
  }
  confirmations.clear();
}

void System_Messages::checkInFlight(const unsigned long now) {
  LOCK_LISTS;
  // Put back newest first, each to the front of its class, so they go again in the order they went
  for (auto it = inFlight.end(); it != inFlight.begin(); ) {
    --it;
    if ((it->uplink != active) || !it->uplink->connected() || ((now - it->sentAt) >= it->uplink->confirmTimeoutMs())) {
      #ifdef SYSTEM_MESSAGE_DEBUG
        Serial.print(F("Unconfirmed, putting back ")); Serial.println(it->message.topicPath);
      #endif
      putBack(it->message);
      it = inFlight.erase(it);
    }
  }
}
#ifdef SYSTEM_MDNS_WANT
// A subscription goes to every mDNS peer as well as up the active uplink - see system/mdns.h - unless
// it was made for a peer, which sent it to every peer itself (rule 5). Tried every loop() until the WiFi
// is up; then MsgMdnsDelivered, and a peer whose POST failed gets it from System_MDNS's unsent list.
void System_Message::attemptMdns() {
  if (isSubscription() && !(flags_ & (MsgMdnsDelivered | MsgFromMDNS)) && frugal_iot.mdns->subscribeToPeers(topicPath)) {
    flags_ |= MsgMdnsDelivered;
  }
}
#endif

// In the order added, which only matters to break a tie in cost - see chooseUplink()
void System_Messages::addUplink(System_Uplink* const uplink) {
  uplinks.push_back(uplink);
}

/* Choose the active uplink. Rule 1 of docs/MESSAGE_ROUTING.md; "Uplink choice" in
 * docs/NETWORK_ROUTING_PHASE1_PLAN.md.
 *  - Of the connected uplinks, the lowest cost(). SYSTEM_ROUTE_NONE loses to any route, but is used
 *    when nothing else is connected (the LCD case). A tie goes to the one added first.
 *  - Hysteresis: the active one is kept while it is usable, unless another has been cheaper for
 *    SYSTEM_UPLINK_SWITCH_MS. Unusable - disconnected, or without a route while another has one -
 *    means switching at once.
 *  - Hold-down: when the active uplink loses its route, nothing costlier than the route lost is taken
 *    for SYSTEM_UPLINK_HOLDDOWN_MS. A node below us may still be advertising a route through us,
 *    which would cost more; by then it has heard we have none. See decision 2 in the plan.
 *  - On a switch, every subscription is sent again on the new one (rule 26).
 * Called with LOCK_LISTS held (from loop()), or from a test.
 */
void System_Messages::chooseUplink(const unsigned long now) {
  const bool activeConnected = active && active->connected();
  const uint8_t activeCost = activeConnected ? active->cost() : SYSTEM_ROUTE_NONE;
  // Notice a route lost: the active one had a route at the last choice, and now has none or is gone
  if ((lastCost < SYSTEM_ROUTE_NONE) && (activeCost >= SYSTEM_ROUTE_NONE)) {
    holdingDown = true;
    lostCost = lastCost;
    routeLostAt = now;
  }
  if (holdingDown && ((now - routeLostAt) >= SYSTEM_UPLINK_HOLDDOWN_MS)) {
    holdingDown = false;
  }
  // The cheapest connected uplink allowed now. A cost of 256 stands for "none found", so a
  // SYSTEM_ROUTE_NONE uplink is still found when it is all there is.
  System_Uplink* best = nullptr;
  unsigned int bestCost = 256;
  for (System_Uplink* const u : uplinks) {
    if (u->connected()) {
      const uint8_t c = u->cost();
      if ((c < bestCost) && !(holdingDown && (c > lostCost))) {
        best = u;
        bestCost = c;
      }
    }
  }
  const bool activeUsable = activeConnected && !(holdingDown && (activeCost > lostCost))
    && ((activeCost < SYSTEM_ROUTE_NONE) || (bestCost >= SYSTEM_ROUTE_NONE));
  System_Uplink* next = active;
  if (!activeUsable) {
    next = best; // At once - may be nullptr, and then messages wait in outgoing
    candidate = nullptr;
  } else if (best && (best != active) && (bestCost < activeCost)) {
    if (candidate != best) {
      candidate = best;
      candidateSince = now;
    }
    if ((now - candidateSince) >= SYSTEM_UPLINK_SWITCH_MS) {
      next = best;
      candidate = nullptr;
    }
  } else {
    candidate = nullptr;
  }
  if (next != active) {
    Serial.print(F("Uplink: ")); Serial.print(active ? active->uplinkName() : "none");
    Serial.print(F(" -> ")); Serial.print(next ? next->uplinkName() : "none");
    if (next) { Serial.print(F(" cost ")); Serial.print(next->cost()); }
    Serial.println();
    active = next;
    if (active) {
      reQueueSubscriptions(); // Rule 26: the new one may not hold them
    }
  }
  lastCost = (active && active->connected()) ? active->cost() : SYSTEM_ROUTE_NONE;
}

uint8_t System_Messages::ownCost() {
  return (active && active->connected()) ? active->cost() : SYSTEM_ROUTE_NONE;
}

uint8_t System_Messages::ownHops() {
  return (active && active->connected()) ? active->hops() : 0;
}

String System_Messages::ownUplink() {
  String s;
  if (active && active->connected()) {
    s = active->uplinkName();
    const String p = active->parent();
    if (p.length()) {
      s += ' ';
      s += p;
    }
  } else {
    s = F("none");
  }
  return s;
}

void System_Messages::publishRoute() {
  if (active && active->connected()) {
    const String uplink = ownUplink();
    const String cost = String(ownCost());
    const String hops = String(ownHops());
    const String now = uplink + '|' + cost + '|' + hops;
    if (now != routePublished) {
      routePublished = now;
      send(path("frugal_iot/uplink"), uplink, MQTT_RETAIN, MQTT_QOS_ATLEAST1);
      send(path("frugal_iot/cost"), cost, MQTT_RETAIN, MQTT_QOS_ATLEAST1);
      send(path("frugal_iot/hops"), hops, MQTT_RETAIN, MQTT_QOS_ATLEAST1);
    }
  }
}

// Upstream: queued => active uplink
// Send every subscription upstream again. LoRaMesher calls this when its gateway may not hold them:
// this node has just joined a gateway (new, or back after going away), or the gateway has asked.
// They go back on the outgoing queue rather than straight to the radio, so a send that fails is
// retried like any other, and sendOutgoingQueued() puts each back in subscriptions once it is sent.
void System_Messages::reQueueSubscriptions() {
  LOCK_LISTS;
  for (System_Message& sub : subscriptions) {
    outgoing.insert(insertAt(sub.priority), sub);
  }
  subscriptions.clear();
}

// MQTT calls this when it has re-established a connection and no session is found. 
bool System_Messages::reSubscribeAll() {
  LOCK_LISTS;
  // TODO-125 may put a flag on subscriptions then only resubscribe those not done
  // TODO-125 should probably check connected each time go around loop and only flag if sendInner succeeds
  Serial.print(F("Resubscribing: ")); 
  for (System_Message sub : subscriptions) {
    Serial.print(sub.topicPath); Serial.print(F(" "));
    if (!frugal_iot.mqtt->subscribe(sub.topicPath)) {
      // https://github.com/256dpi/lwmqtt/blob/master/include/lwmqtt.h#L15
      Serial.println(F("FAILED "));
      return false; // If fails there is either a coding problem. Or connection not working - don't keep pushing
    }
    #ifdef ESP32
      esp_task_wdt_reset();
    #endif
  }
  Serial.println(); // delay(1000);
  return true;
}

// ============ DOWNSTREAM ====== Broker -> MQTT -> (LoRaMesher) -> Modules

/* twig, module, leaf and the set flag describe a message to THIS node, and are left empty for any
 * other: everything that reads them compares module() with its own id, and a wired input matches
 * the whole topicPath instead. Until 2026-12-07 the prefix was cut off without checking it matched,
 * and every nodeid in a project is the same length ("esp32-" and six hex digits) - so a relay or
 * gateway passing dev/lotus/<node below>/set/ledbuiltin/on down took it as its own set/ledbuiltin/on,
 * and saved and echoed it. Found by the first set/ sent to an ESP-NOW node, step 7 of
 * docs/NETWORK_ROUTING_PHASE1_PLAN.md; LoRa gateways and mDNS peers had it too. */
void System_Message::parse() {
  twig_ = String();
  module_ = String();
  leaf_ = String();
  if (topicPath.startsWith(frugal_iot.messages->topicPrefix)) { // topicPrefix includes the trailing slash
    flags_ |= MsgIsThisNode;
    twig_ = topicPath.substring(frugal_iot.messages->topicPrefix.length());  // set/sht/temperature or sht/temperature or set/sht/temperature/max or sht/temperature/max
    if (twig_.startsWith("set/")) {
      flags_ |= MsgIsSet;
      twig_.remove(0, 4); // sht/temperature or sht/temperature/max
    }
    const int slashPos = twig_.indexOf('/'); // Find the position of the slash
    module_ = (slashPos == -1) ? String() : twig_.substring(0, slashPos);
    leaf_ = twig_.substring(slashPos + 1);
  }
}
// TODO-210 maybe should be inline
String System_Message::topicTwig() { return twig_; } // sht/temperature or sht/temperature/max
String System_Message::module() { return module_; } // sht
String System_Message::leaf() { return leaf_; } // temperature or temperature/max
bool System_Message::isSet() { return flags_ & MsgIsSet; } 
bool System_Message::isSubscription() { return flags_ & MsgIsSubscription; } 
bool System_Message::isFromCaptive() { return flags_ & MsgFromCaptive; } 
bool System_Message::isFromFS() { return flags_ & MsgFromFS; }
bool System_Message::isFromSerial() { return flags_ & MsgFromSerial; }
bool System_Message::isFromMQTT() { return flags_ & MsgFromMQTT; }
#ifdef SYSTEM_MDNS_WANT
  bool System_Message::isFromMDNS() { return flags_ & MsgFromMDNS; }
  bool System_Message::isMdnsDelivered() { return flags_ & MsgMdnsDelivered; }
#endif
bool System_Message::isLoopback() { return flags_ & MsgIsLoopback; }


// Downstream MQTT -> modules (note that LoRaMesher is a module that forwards based on subscriptions)
// Message is on the front of the queue and will be destroyed and memory freed by dispatchIncomingQueued once dispatched
void System_Message::dispatch() {
  parse(); 
  frugal_iot.dispatch(*this); // Send to all modules
}

/* An IO's own value arrives as set/<module>/<io> from the UX, but as set/<module>/<io>/value when
 * readConfigFromFS() replays the file it was saved in (<module>.<io>.value) - and IN::dispatch()
 * takes both. This is the IO's leaf either way. Until 2026-12-07 the replayed form was echoed as
 * <module>/<io>/value, a topic nothing knows, on every boot - every deep-sleep wake on a sleeping
 * node - for any saved value that was not the default (and the same message from MQTT would have
 * been saved as <io>.value.value). */
String System_Message::valueLeaf() {
  String l = leaf();
  if (l.endsWith("/value")) {
    l.remove(l.length() - 6);
  }
  return l;
}

void System_Message::maybeWriteToFS(bool appendValue) { // appendValue defaults to false
  if (!(flags_ & MsgFromFS)) {
    // e.g. temperature/max for a parameter; temperature/value for the IO's own value
    const String twig = appendValue ? (valueLeaf() + "/value") : leaf();
    const String path = frugal_iot.fs_LittleFS->configPath(module(), twig);
    #if defined(SYSTEM_FS_DEBUG) || defined(SYSTEM_MESSAGE_DEBUG)
      Serial.print(F("Writing config flags=")); Serial.print(flags_, HEX); Serial.print(F(" ")); Serial.print(path); Serial.print(F("=")); Serial.print(payload);
    #endif
    frugal_iot.fs_LittleFS->spurt(path, payload);
  }
}
void System_Message::maybeEcho(bool isValue) { // isValue defaults to false
  const String path = frugal_iot.messages->path(module() + "/" + (isValue ? valueLeaf() : leaf()));
  #if defined(SYSTEM_MESSAGE_DEBUG)
    Serial.print(F("Echoing flags=")); Serial.print(flags_, HEX); Serial.print(F(" ")); Serial.print(path); Serial.print(F("=")); Serial.println(payload);
  #endif
  // Rule 10: an echo is not urgent, and at startup (settings read back from the filesystem) even less
  frugal_iot.messages->send(path, payload, MQTT_RETAIN, MQTT_QOS_ATLEAST1, isFromFS() ? PRIORITY_BACKGROUND : PRIORITY_NORMAL);
}
void System_Message::maybeWriteToFSandEcho(bool appendValue) { // appendValue defaults to false
  maybeWriteToFS(appendValue);
  maybeEcho(appendValue); // appendValue means this is the IO's own value
}

// Downstream queued => dispatch
// Send any messages incoming
void System_Messages::dispatchIncomingQueued() {
  while (!incoming.empty()) {
    System_Message &m = incoming.front();
    m.dispatch();
    incoming.pop_front(); // Note this should delete m and free up the memory
  }
}
// Downstream queued => dispatch
// This is called by either the MQTT or LoRaMesher module on receiving a message
// also by send to implement a loopBack, and by captive
void System_Messages::queueIncoming(const String &topicPath, const String &payload, uint16_t flags) {
  LOCK_LISTS;
  incoming.emplace_back(topicPath, payload, false, 0, flags);  // Implicit new Message (freed in dispatch)
}
void System_Messages::queueFromCaptive(const String &twig, const String &payload) {
  queueIncoming(path(twig), payload, MsgFromCaptive);
}
void System_Messages::queueFromSerial(const String &twig, const String &payload) {
  queueIncoming(path(twig), payload, MsgFromSerial);
}
void System_Messages::queueLoopback(const String &topicPath, const String &payload, System_RouterNode* const fromNode) {
  LOCK_LISTS;
  incoming.emplace_back(topicPath, payload, false, 0, MsgIsLoopback);  // Implicit new Message (freed in dispatch)
  incoming.back().fromNode = fromNode;
}

#ifdef SYSTEM_MDNS_WANT
// Every subscription of ours - our own, and those made for nodes below us, not for peers - to one peer, which has
// just been found or has asked (a "resubscribe" frame). See System_MDNS::onNewPeer(). Main task.
void System_Messages::subscribeViaMdns(const String& peerNodeId) {
  LOCK_LISTS;
  // Both lists: a subscription only moves from outgoing to subscriptions once an uplink has taken it,
  // so with no broker - the case mDNS is most needed for - every subscription is still in outgoing.
  auto sendTo = [&](System_Message& sub) {
    if (sub.isSubscription() && !sub.isFromMDNS()) {
      frugal_iot.mdns->subscribePeer(peerNodeId, sub.topicPath);
    }
  };
  for (System_Message& sub : subscriptions) { sendTo(sub); }
  for (System_Message& m : outgoing) { sendTo(m); }
}
#endif // SYSTEM_MDNS_WANT
