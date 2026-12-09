/* Frugal-IoT - mDNS: peer-to-peer messaging, and a peer as an uplink - see mdns.h */

#include "_settings.h"

#ifdef SYSTEM_MDNS_WANT

#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <AsyncUDP.h>
#include "system/mdns.h"
#include "system/frugal.h" // for frugal_iot
#include "system/frame.h"

System_Router_MDNS::System_Router_MDNS(System_MDNS* const mdns)
: System_Router("mDNS"),
  mdns(mdns)
{
  subscribeFlags = MsgFromMDNS; // Not sent back out to the peers: the one that sent it did that (rule 5)
}

// FNV-1a over the nodeid. Only has to tell this LAN's peers apart, and a nodeid is unique already.
uint64_t System_Router_MDNS::addressOf(const String& nodeId) {
  uint64_t hash = 0xcbf29ce484222325ULL;
  for (size_t i = 0; i < nodeId.length(); i++) {
    hash ^= (uint8_t)nodeId[i];
    hash *= 0x100000001b3ULL;
  }
  return hash;
}

// As a frame marked downstream - "route" and "resubscribe" included - to the peer at wherever it is
// now. False, so it stays queued, while that peer is not (yet) found or does not ack.
bool System_Router_MDNS::sendDown(Node* const node, const String& topicPath, const String& payload) { // Main task
  bool sent = false;
  if (mdns->connected()) {
    for (const auto& peer : mdns->_peers) {
      if (addressOf(peer.nodeId) == node->address) {
        sent = mdns->sendFrame(peer.nodeId, topicPath, payload, false, QOS_DOWNSTREAM);
      }
    }
  }
  return sent;
}

/* Nothing that came over WiFi goes back out over mDNS: the peer is on the same WiFi, so has it already.
 * From another peer over mDNS, the sender sends it to every peer that subscribed. From the broker, the
 * peer has its own connection - unless it goes up through us, having none that works. */
bool System_Router_MDNS::passesOn(System_Message& msg, Node* const node) { // Caller holds routerLock
  bool overMdns = msg.isFromMDNS(); // Down from a peer
  for (Node& n : nodes) {
    if (&n == msg.fromNode) {
      overMdns = true; // Up from a node going up through us
    }
  }
  return !overMdns && (!msg.isFromMQTT() || below(*node));
}

// Goes up through us: it has claimed a node id here (relayPermitted). A peer that only subscribed has not.
bool System_Router_MDNS::below(Node& node) { // Caller holds routerLock
  return node.nodeid.length() || !node.relayed.empty();
}

/* A peer that went up through us has a route of its own now: its claims go, so it no longer keeps
 * our WiFi awake or is sent what we hear from the broker. Its subscriptions stay. Main task. */
void System_Router_MDNS::releaseClaims(const uint64_t address) {
  std::lock_guard<std::mutex> guard(routerLock);
  Node* const node = nodeAt(address);
  if (below(*node)) {
    #ifdef SYSTEM_ROUTER_DEBUG
      Serial.print(routerName); Serial.print(F(": ")); Serial.print(node->nodeid);
      Serial.println(F(" has a route of its own now"));
    #endif
    node->nodeid = String();
    node->relayed.clear();
  }
}

bool System_Router_MDNS::goesUpThrough(const uint64_t address) {
  bool found = false;
  std::lock_guard<std::mutex> guard(routerLock);
  for (Node& node : nodes) {
    found = found || ((node.address == address) && below(node));
  }
  return found;
}

// Called from System_Messages::sendOutgoingQueued, inside its lock - the allowed order (router.h)
bool System_Router_MDNS::heldForBelow(const String& topicPath) {
  bool found = false;
  std::lock_guard<std::mutex> guard(routerLock);
  for (const Subscription& sub : subscriptions) {
    found = found || ((sub.topicPath == topicPath) && below(*sub.node));
  }
  return found;
}

/* No route learned over mDNS is passed on over mDNS. Every peer on the LAN can see the node we learned
 * it from, so it gains nothing - and without this, two peers that lose their route would each take the
 * other's, counting up to SYSTEM_ROUTE_NONE a "route" frame at a time. */
String System_Router_MDNS::routeAdvert() { // Main task
  return mdns->upstreamActive()
    ? (String(SYSTEM_ROUTE_NONE) + " 0 " + frugal_iot.nodeid)
    : System_Router::routeAdvert();
}

// ====== Us, up through a peer ======

bool System_Uplink_MDNS::connected() {
  return mdns->connected() && mdns->upstreamPeer.length() && (mdns->upstreamCost < SYSTEM_ROUTE_NONE);
}
uint8_t System_Uplink_MDNS::cost() {
  return mdns->upstreamPeer.length() ? routeCost(SYSTEM_COST_MDNS, mdns->upstreamCost) : SYSTEM_ROUTE_NONE;
}
uint8_t System_Uplink_MDNS::hops() {
  return (mdns->upstreamHops < 254) ? (mdns->upstreamHops + 1) : 255;
}
String System_Uplink_MDNS::parent() {
  return mdns->upstreamPeer;
}
bool System_Uplink_MDNS::publish(const String& topicPath, const String& payload, const bool retain, const int qos) { // Main task
  bool ok = false;
  if (connected()) {
    ok = mdns->sendFrame(mdns->upstreamPeer, topicPath, payload, retain, qos);
    if (ok) {
      mdns->upstreamFails = 0;
    } else if (++mdns->upstreamFails >= SYSTEM_MDNS_FAILS) {
      mdns->dropUpstream(F("not answering"));
    }
  }
  return ok;
}
// A subscription every peer has already - our uplink peer among them - is not sent to it again
System_Send System_Uplink_MDNS::send(System_Message& m, uint32_t& id) {
  return (m.isSubscription() && m.isMdnsDelivered()) ? SEND_DONE : System_Uplink::send(m, id);
}
// A subscription goes to the peer as a "subscribe" frame - see System_Router::subscribeFrom
bool System_Uplink_MDNS::subscribe(const String& topicPath) {
  return publish("subscribe", topicPath, false, 1);
}

// ====== Link module ======

System_MDNS::System_MDNS()
: System_Base("mdns", "mDNS"),
  router(new System_Router_MDNS(this)),
  uplink(new System_Uplink_MDNS(this))
{ }

bool System_MDNS::upstreamActive() {
  return (frugal_iot.messages->activeUplink() == (System_Uplink*)uplink) && upstreamPeer.length();
}

System_MDNS::MdnsPeer* System_MDNS::peerNamed(const String& nodeId) {
  MdnsPeer* found = nullptr;
  for (auto& peer : _peers) {
    if (peer.nodeId == nodeId) {
      found = &peer;
    }
  }
  return found;
}

bool System_MDNS::sendFrame(const String& nodeId, const String& topicPath, const String& payload, const bool retain, const int qos) { // Main task
  bool sent = false;
  const MdnsPeer* const peer = peerNamed(nodeId);
  if (peer) {
    std::vector<uint8_t> bytes = frameEncode(topicPath, payload, retain, qos, SYSTEM_MDNS_MAXFRAME);
    if (!bytes.empty() && (bytes.back() == 0)) {
      bytes.pop_back(); // The NUL ends the frame on a radio; in a form field the length does
    }
    sent = sendDatagram(peer->ip, peer->port, bytes);
  }
  return sent;
}

/* One frame, one datagram: "F<seq> <our nodeid> <frame>". The peer answers "A<seq>" as soon as it has
 * it, and we wait up to SYSTEM_MDNS_ACK_MS for that - so a false return means as much as a failed POST
 * did, and every caller retries as before. A lost ack means the frame is sent again: a repeated
 * subscription is dropped, a repeated message is published twice, as MQTT's QoS 1 allows. Main task. */
bool System_MDNS::sendDatagram(const IPAddress ip, const uint16_t port, const std::vector<uint8_t>& frame) {
  const uint16_t seq = ++txSeq;
  const String head = "F" + String(seq) + " " + frugal_iot.nodeid + " ";
  std::vector<uint8_t> datagram(head.begin(), head.end());
  datagram.insert(datagram.end(), frame.begin(), frame.end());
  acked = false;
  awaiting = seq;
  #ifdef SYSTEM_MDNS_DEBUG
    const unsigned long started = millis();
  #endif
  const unsigned long sentAt = millis();
  if (udp.writeTo(datagram.data(), datagram.size(), ip, port) == datagram.size()) {
    while (!acked && ((millis() - sentAt) < SYSTEM_MDNS_ACK_MS)) {
      delay(1);
    }
  }
  awaiting = 0; // A late ack is ignored
  #ifdef SYSTEM_MDNS_DEBUG
    Serial.print(F("mDNS: sent ")); Serial.print(ip.toString()); Serial.print(' ');
    Serial.write(frame.data(), frame.size());
    Serial.print(acked ? F(" -> ack ") : F(" -> no ack ")); Serial.print(millis() - started); Serial.println(F("ms"));
  #endif
  return acked;
}

/* The async_udp task. A frame is acked at once and queued for loop(); an ack ends sendDatagram's wait.
 * Anything else is not ours, and ignored. */
void System_MDNS::packetReceived(AsyncUDPPacket& packet) {
  const char* const data = (const char*)packet.data();
  const size_t len = packet.length();
  if ((len > 1) && (data[0] == 'A')) {
    const long seq = String(data + 1, len - 1).toInt();
    if ((seq > 0) && (seq == awaiting)) {
      acked = true;
    }
  } else if ((len > 1) && (data[0] == 'F')) {
    const char* const end = data + len;
    const char* const sp1 = (const char*)memchr(data, ' ', len);
    const char* const sp2 = sp1 ? (const char*)memchr(sp1 + 1, ' ', end - sp1 - 1) : nullptr;
    if (sp2 && (sp2 > sp1 + 1)) {
      const String ack = "A" + String(data + 1, sp1 - data - 1);
      packet.write((const uint8_t*)ack.c_str(), ack.length());
      frameReceived(String(sp1 + 1, sp2 - sp1 - 1), packet.remoteIP(), String(sp2 + 1, end - sp2 - 1));
    }
  }
}

/* A subscription to one peer. One that is not acked is kept in unsent and tried again each
 * periodically(), until it gets through or the peer is lost - not left until the peer next asks, by
 * when the subscription may long since have gone up the uplink and out of outgoing. Main task. */
void System_MDNS::subscribePeer(const String& nodeId, const String& topicPath) {
  if (!sendFrame(nodeId, "subscribe", topicPath, false, 1)) {
    bool known = false;
    for (const Unsent& u : unsent) {
      known = known || ((u.peer == nodeId) && (u.topicPath == topicPath));
    }
    if (!known) {
      unsent.push_front({nodeId, topicPath});
    }
  }
}

bool System_MDNS::subscribeToPeers(const String& topicPath) { // Main task
  const bool sent = connected();
  if (sent) {
    for (const auto& peer : _peers) {
      subscribePeer(peer.nodeId, topicPath);
    }
  }
  return sent;
}

// A peer that fails once this pass is not tried again in it: each try can wait the whole of SYSTEM_MDNS_ACK_MS
void System_MDNS::retryUnsent() { // Main task
  std::forward_list<String> failing;
  auto prev = unsent.before_begin();
  for (auto it = unsent.begin(); it != unsent.end(); ) {
    bool skip = false;
    for (const String& f : failing) {
      skip = skip || (f == it->peer);
    }
    const bool sent = !skip && sendFrame(it->peer, "subscribe", it->topicPath, false, 1);
    if (sent) {
      it = unsent.erase_after(prev);
    } else {
      if (!skip) {
        failing.push_front(it->peer);
      }
      prev = it;
      ++it;
    }
  }
}

void System_MDNS::forgetUnsent(const String& nodeId) { // Main task
  unsent.remove_if([&nodeId](const Unsent& u) { return u.peer == nodeId; });
}

// The async_udp task: only noted, handled in loop()
void System_MDNS::frameReceived(const String& fromNodeId, const IPAddress ip, const String& frame) {
  std::lock_guard<std::mutex> guard(rxLock);
  rxFrames.push_front({fromNodeId, ip, frame});
}

void System_MDNS::handleFrame(const String& fromNodeId, const String& frame) { // Main task
  std::vector<uint8_t> data(frame.begin(), frame.end());
  data.push_back(0);
  String topicPath;
  String payload;
  bool retain;
  int qos;
  bool downstream;
  if (frameDecode(data, SYSTEM_MDNS_MAXFRAME, topicPath, payload, retain, qos, downstream)) { // Reports if not
    const bool fromUpstream = upstreamPeer.length() && (fromNodeId == upstreamPeer);
    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: frame from ")); Serial.print(fromNodeId); Serial.print(downstream ? F(" down ") : F(" up "));
      Serial.print(topicPath); Serial.print(F("=")); Serial.println(payload);
    #endif
    if (downstream && (topicPath == "route")) {
      if (fromUpstream) { // An advert from anyone else - we choose by TXT record (rule 37)
        // "<cost> <hops> <nodeid>" - see System_Router::loop()
        const long c = payload.toInt();
        const uint8_t cost = ((c >= 0) && (c < SYSTEM_ROUTE_NONE)) ? (uint8_t)c : SYSTEM_ROUTE_NONE;
        if (cost != upstreamCost) {
          #ifdef SYSTEM_ROUTER_DEBUG
            Serial.print(F("mDNS: uplink peer cost ")); Serial.print(upstreamCost); Serial.print(F(" -> ")); Serial.println(cost);
          #endif
        }
        upstreamCost = cost;
        const int sp1 = payload.indexOf(' ');
        if (sp1 > 0) {
          const int sp2 = payload.indexOf(' ', sp1 + 1);
          const long h = payload.substring(sp1 + 1, (sp2 > 0) ? sp2 : payload.length()).toInt();
          upstreamHops = ((h >= 0) && (h < 255)) ? (uint8_t)h : 255;
        }
      }
    } else if (downstream && (topicPath == "resubscribe")) {
      #ifdef SYSTEM_ROUTER_DEBUG
        Serial.print(F("mDNS: ")); Serial.print(fromNodeId); Serial.println(F(" asked for our subscriptions"));
      #endif
      frugal_iot.messages->subscribeViaMdns(fromNodeId);
    } else if (downstream) {
      frugal_iot.messages->queueIncoming(topicPath, payload, MsgFromMDNS);
    } else if (topicPath == "subscribe") { // From any peer - see mdns.h
      router->subscribeFrom(System_Router_MDNS::addressOf(fromNodeId), payload);
    } else if (fromUpstream && upstreamActive()) {
      // The peer we go up through is sending up through us: a loop of two. Drop it, as ESP-NOW does.
      dropUpstream(F("is sending up through us - a loop"));
    } else {
      const uint64_t address = System_Router_MDNS::addressOf(fromNodeId);
      const bool wasBelow = router->goesUpThrough(address);
      router->upstreamFrom(address, topicPath, payload, retain, qos);
      System_Uplink* const active = frugal_iot.messages->activeUplink();
      if (!wasBelow && router->goesUpThrough(address) && active && active->overWiFi()) {
        // It goes up through us now, so its subscriptions go up our WiFi uplink too (rule 5)
        frugal_iot.messages->reQueueSubscriptions();
      }
    }
  }
}

void System_MDNS::dropUpstream(const __FlashStringHelper* why) { // Main task
  if (upstreamPeer.length()) {
    #ifdef SYSTEM_ROUTER_DEBUG
      Serial.print(F("mDNS: uplink peer ")); Serial.print(upstreamPeer); Serial.print(' '); Serial.print(why);
      Serial.println(F(", dropping it"));
    #endif
    // Not chosen again until its TXT record says it has a route - one not through us, as ours is gone
    MdnsPeer* const peer = peerNamed(upstreamPeer);
    if (peer) {
      peer->cost = SYSTEM_ROUTE_NONE;
    }
  }
  upstreamPeer = String();
  upstreamCost = SYSTEM_ROUTE_NONE;
  upstreamHops = 0;
  upstreamFails = 0;
}

/* The peer with the cheapest route, from the TXT records of the last query. The current one is kept
 * unless another is strictly cheaper; chooseUplink()'s hysteresis decides whether to use mDNS at all.
 * A peer that goes up through us says it has no route (routeAdvert), so is never chosen. */
void System_MDNS::chooseUpstreamPeer() { // Main task
  const MdnsPeer* best = nullptr;
  for (const auto& peer : _peers) {
    if ((peer.cost < SYSTEM_ROUTE_NONE) && (!best || (peer.cost < best->cost))) {
      best = &peer;
    }
  }
  const MdnsPeer* const current = upstreamPeer.length() ? peerNamed(upstreamPeer) : nullptr;
  if (best && (best != current) && (!current || (best->cost < upstreamCost))) {
    #ifdef SYSTEM_ROUTER_DEBUG
      Serial.print(F("mDNS: uplink peer ")); Serial.print(best->nodeId);
      Serial.print(F(" cost ")); Serial.println(best->cost);
    #endif
    const bool wasActive = upstreamActive();
    upstreamPeer = best->nodeId;
    upstreamCost = best->cost;
    upstreamHops = best->hops;
    upstreamFails = 0;
    if (wasActive) { // Still our uplink, but a different peer: it holds none of our subscriptions
      frugal_iot.messages->reQueueSubscriptions();
    }
  } else if (current && !upstreamActive()) {
    // Not in use, so its "route" frames are not reaching us - follow its TXT record instead
    upstreamCost = current->cost;
    upstreamHops = current->hops;
  }
}

// Our own route in our TXT record, for peers choosing an uplink. Only when it changes.
void System_MDNS::advertiseRoute() { // Main task
  const String route = router->routeAdvert(); // "<cost> <hops> <nodeid>"
  const int sp1 = route.indexOf(' ');
  const int sp2 = route.indexOf(' ', sp1 + 1);
  const String costHops = route.substring(0, sp2);
  if (costHops != advertised) {
    advertised = costHops;
    MDNS.addServiceTxt("frugaliot", "udp", "cost", route.substring(0, sp1));
    MDNS.addServiceTxt("frugaliot", "udp", "hops", route.substring(sp1 + 1, sp2));
    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: advertising route ")); Serial.println(costHops);
    #endif
  }
}

bool System_MDNS::okToSleep(const unsigned long /*ms*/, const uint16_t how) {
  // Nodes going up through us need the WiFi - as an ESP-NOW relay with children
  return !router->nodesBelow() || !(how & (PauseWiFiBit | LightSleepBit | DeepSleepBit));
}

void System_MDNS::statusLines(Print* out, const bool full) {
  System_Base::statusLines(out, full);
  if (full) {
    statusLine(out, "peers", String(std::distance(_peers.begin(), _peers.end())));
    statusLine(out, "uplink", upstreamPeer.length()
      ? (upstreamPeer + " cost " + String(uplink->cost()) + " hops " + String(uplink->hops()))
      : String("none"));
  }
  router->statusLines(out, id); // The nodes going up through us, whenever there are any
}

void System_MDNS::dispatch(System_Message& msg) {
  System_Base::dispatch(msg);
  router->dispatch(msg); // Which holds back what came over WiFi - see passesOn
}

void System_MDNS::loop() {
  router->loop();
  std::forward_list<RxFrame> frames;
  {
    std::lock_guard<std::mutex> guard(rxLock);
    frames.swap(rxFrames);
  }
  frames.reverse(); // In the order they came
  for (const RxFrame& f : frames) {
    heardFrom(f.from, f.ip);
    handleFrame(f.from, f.frame);
  }
  if (started) {
    advertiseRoute();
  }
}

void System_MDNS::setup() {
  if (!MDNS.begin(frugal_iot.nodeid.c_str())) {
    Serial.println(F("mDNS: failed to start responder"));
  } else {
    MDNS.addService("frugaliot", "udp", SYSTEM_MDNS_PORT);
    started = true; // advertiseRoute() puts our route in the TXT record from loop()
    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: started as ")); Serial.print(frugal_iot.nodeid);
      Serial.print(F(".local udp port ")); Serial.println(SYSTEM_MDNS_PORT);
    #endif
    if (udp.listen(SYSTEM_MDNS_PORT)) {
      udp.onPacket([this](AsyncUDPPacket& packet) { packetReceived(packet); });
    } else {
      Serial.println(F("mDNS: failed to listen for frames"));
    }
  }
}

void System_MDNS::periodically() {
  if (connected()) {
    // queryService blocks briefly while collecting mDNS responses.
    // On a quiet LAN this typically completes well under 1 s.
    int n = MDNS.queryService("frugaliot", "udp");

    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: query found ")); Serial.print(n); Serial.println(F(" peer(s)"));
    #endif

    // Build a fresh peer list from this query's results
    std::forward_list<MdnsPeer> foundPeers;
    std::forward_list<String> newPeers; // Told after _peers is updated, so sendFrame() can find them
    for (int i = 0; i < n; i++) {
      String nodeId = MDNS.hostname(i);
      if (nodeId.endsWith(".local")) {
        nodeId = nodeId.substring(0, nodeId.length() - 6);
      }
      if (nodeId == frugal_iot.nodeid) {
        continue; // Skip ourselves
      }
      bool alreadyFound = false;
      for (const auto& f : foundPeers) {
        if (f.nodeId == nodeId) {
          alreadyFound = true; // mDNS can report the same host more than once per query
        }
      }
      if (alreadyFound) {
        continue;
      }
      // MDNS.IP() is not available in all ESP32 core versions; resolve via WiFi stack instead.
      IPAddress ip;
      if (!WiFi.hostByName((nodeId + ".local").c_str(), ip)) {
        #ifdef SYSTEM_MDNS_DEBUG
          Serial.print(F("mDNS: can't resolve ")); Serial.println(nodeId);
        #endif
        continue;
      }
      uint16_t port = MDNS.port(i);
      MdnsPeer found{nodeId, ip, port};
      // Its route - none from older firmware, which has no "cost"
      if (MDNS.hasTxt(i, "cost")) {
        const long c = MDNS.txt(i, "cost").toInt();
        found.cost = ((c >= 0) && (c < SYSTEM_ROUTE_NONE)) ? (uint8_t)c : SYSTEM_ROUTE_NONE;
        const long h = MDNS.txt(i, "hops").toInt();
        found.hops = ((h >= 0) && (h < 255)) ? (uint8_t)h : 255;
      }
      foundPeers.push_front(found);

      bool alreadyKnown = false;
      for (const auto& p : _peers) {
        if (p.nodeId == nodeId) {
          alreadyKnown = true;
        }
      }
      if (!alreadyKnown) {
        newPeers.push_front(nodeId);
      }
    }

    // Detect peers that have disappeared. Not on one query that misses it: on a quiet LAN about one
    // query in 18 does (seen 2026-12-10), which dropped an mDNS uplink every few minutes. Kept as it
    // was, route and all, until SYSTEM_MDNS_MISSES in a row have.
    for (const auto& existing : _peers) {
      bool stillPresent = false;
      for (const auto& found : foundPeers) {
        if (found.nodeId == existing.nodeId) {
          stillPresent = true;
        }
      }
      if (!stillPresent) {
        if ((existing.missed + 1) >= SYSTEM_MDNS_MISSES) {
          onPeerLost(existing.nodeId);
        } else {
          MdnsPeer kept = existing;
          kept.missed++;
          foundPeers.push_front(kept);
        }
      }
    }

    _peers = foundPeers;
    for (const String& nodeId : newPeers) {
      onNewPeer(nodeId);
    }
    // A peer advertising a route is not going up through us: that is learned over mDNS, so advertised
    // as none (routeAdvert). Gone to MQTT, say - it does not tell us, and is still on the LAN.
    for (const auto& peer : _peers) {
      if (peer.cost < SYSTEM_ROUTE_NONE) {
        router->releaseClaims(System_Router_MDNS::addressOf(peer.nodeId));
      }
    }
    chooseUpstreamPeer();
    retryUnsent();
  }
}

/* A peer is "new" when this node has just started, or the peer has. If we started, it may hold our
 * old subscriptions - a reflash or a rewire changes them - and has not noticed, so would never ask:
 * send it ours. If it started, it lost what it held for us, and what we held for it went with
 * forgetNode: ask it, as LoRa's "resubscribe" does. When both find each other at once, each sends its
 * subscriptions twice - accepted. Main task. */
void System_MDNS::onNewPeer(const String& nodeId) {
  #ifdef SYSTEM_MDNS_DEBUG
    Serial.print(F("mDNS: new peer ")); Serial.println(nodeId);
  #endif
  forgetUnsent(nodeId); // All of them go now, and any that fail are kept again
  frugal_iot.messages->subscribeViaMdns(nodeId);
  sendFrame(nodeId, "resubscribe", String(), false, QOS_DOWNSTREAM);
}

/* Whoever sends us a frame is a peer, at the address it came from - so a "resubscribe" from a peer our
 * own query has not found yet is answered, rather than dropped. A new one is asked for its
 * subscriptions too, as if our query had found it; the query, when it does, keeps it. Its route is
 * not known until then, so it is not chosen as an uplink before. Main task. */
void System_MDNS::heardFrom(const String& nodeId, const IPAddress ip) {
  MdnsPeer* const peer = peerNamed(nodeId);
  if (peer) {
    peer->ip = ip; // Follows a new DHCP lease at once
    peer->missed = 0;
  } else {
    _peers.push_front({nodeId, ip, SYSTEM_MDNS_PORT});
    onNewPeer(nodeId);
  }
}

void System_MDNS::onPeerLost(const String& nodeId) {
  #ifdef SYSTEM_MDNS_DEBUG
    Serial.print(F("mDNS: lost peer ")); Serial.println(nodeId);
  #endif
  // Its subscriptions, anything queued for it, and ours that it never got, go
  router->forgetNode(System_Router_MDNS::addressOf(nodeId));
  forgetUnsent(nodeId);
  if (nodeId == upstreamPeer) {
    dropUpstream(F("lost"));
  }
}

bool System_MDNS::connected() {
  return WiFi.status() == WL_CONNECTED;
}

#endif // SYSTEM_MDNS_WANT
