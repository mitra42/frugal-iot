/* Frugal-IoT - System_Router - see router.h
 *
 * Moved out of System_LoraMesher (system/loramesher.cpp) in Phase 0 of the networking work, so that
 * every link that relays shares one implementation.
 */
#include "_settings.h"
#ifdef ESP32

#include "system/router.h"
#include "system/frugal.h"   // frugal_iot
#include "system/message.h"
#include "misc.h"            // match_topic

System_Router::System_Router(const char* routerName)
: routerName(routerName)
{ }

// Caller holds routerLock
System_Router::Node* System_Router::nodeAt(const uint64_t address) {
  Node* found = nullptr;
  for (Node& node : nodes) {
    if (node.address == address) {
      found = &node;
    }
  }
  if (!found) {
    nodes.emplace_front(address);
    found = &nodes.front();
  }
  return found;
}

// Caller holds routerLock
bool System_Router::hasSubscriptionFrom(Node* const node) {
  bool found = false;
  for (const Subscription& sub : subscriptions) {
    if (sub.node == node) {
      found = true;
    }
  }
  return found;
}

/*
 * Whether this address is allowed to have this router publish that topic on its behalf.
 *
 * Two questions, both cheap, and neither of which the broker can ask:
 *
 * 1. Is the topic in THIS node's own organization and project? Without this, anything in range on
 *    the link could have its topics republished anywhere this node's own broker account can reach -
 *    which is the whole organization.
 * 2. For a topic in a node's OWN subtree: is it this node's own id coming back? That is a relay loop.
 *    Otherwise it is permitted, and the address is recorded as speaking for that node id.
 *
 * Why here and not in an ACL: a gateway republishes what it hears onto MQTT under its OWN broker
 * account, so the broker cannot tell a relayed reading from an invented one - it has to trust the
 * gateway. That makes the gateway the only place a relayed topic can be checked at all. See
 * SECURITY-REVIEW.md S7.
 *
 * Last claimant wins: a node id claimed by a second address moves to it. Until Phase 3 the first
 * address kept it until forgotten (30 min on ESP-NOW, 2 h on LoRa), to stop one transmitter forging
 * another node's readings - but every node that changed relay was then refused here for that long,
 * its readings lost, and moving on cost is what the routing is for. The check stopped only a forger
 * that was not first, so it bought little (docs/NETWORK_ROUTING_PHASE3_PLAN.md, section 1, decided
 * by Mitra 2026-12-09). The binding is now for /status and routing, not a security control; forging
 * wants signing (SEC-5). The old address keeps its subscriptions until it times out, so a moved node
 * may get downstream messages twice meanwhile - accepted, as a repeat is harmless.
 *
 * A "set/" topic records no binding: one node commanding another is what a control driving an
 * actuator elsewhere needs, so a node whose first packet is a "set/" for somebody else must not
 * thereby be recorded as them.
 *
 * Deliberately NOT checked: that the sender is a node we have heard of. A node's first packet is how
 * we learn it exists, and refusing unknown nodes would mean no node could ever join.
 */
bool System_Router::relayPermitted(const uint64_t from, const String& topicPath, const String& payload) { // Any task
  const String projectTopic = frugal_iot.org + "/" + frugal_iot.project;
  const String prefix = projectTopic + "/";
  bool permitted = false;
  bool checkBinding = false;
  String nodeid;
  // The discovery announcement (System_Discovery) is the one topic that is not in a node's subtree:
  // it is org/project itself, with the node id as the payload. It is the same claim as a topic in
  // the subtree, so it goes through the same binding below - with the node id taken from the payload.
  if (topicPath == projectTopic) {
    nodeid = payload;
    checkBinding = true;
  } else if (topicPath.startsWith(prefix)) {
    // org/project/nodeid/... - the segment after the prefix
    const String rest = topicPath.substring(prefix.length());
    const int slash = rest.indexOf('/');
    nodeid = (slash < 0) ? rest : rest.substring(0, slash);
    const String afterNode = (slash < 0) ? String() : rest.substring(slash + 1);
    if (afterNode.startsWith("set/")) {
      permitted = true; // Commanding another node stays open, as over MQTT - and binds nothing
    } else {
      checkBinding = true;
    }
  } else {
    Serial.print(routerName); Serial.print(F(" refusing to relay outside ")); Serial.print(prefix);
    Serial.print(F(" : ")); Serial.println(topicPath);
  }
  if (checkBinding) {
    if (!nodeid.length()) {
      Serial.print(routerName); Serial.print(F(" refusing a topic with no node in it: ")); Serial.println(topicPath);
    } else if (nodeid == frugal_iot.nodeid) {
      // No node below speaks for this one. Seeing it means our own message has come back round a loop
      // of relays - possible between nodes with no route, which can pick each other - so it stops here.
      Serial.print(routerName); Serial.print(F(" refusing our own node id from address ")); Serial.print(from, HEX);
      Serial.print(F(" - a relay loop? ")); Serial.println(topicPath);
    } else {
      // One address may speak for several node ids - a relay sends up for the nodes below it as well
      // as itself - but each node id for only one address, the last to claim it. Until hardware
      // check 3 (a C3 on ESP-NOW below a LoRa node) this was one id per address, as a LoRa node was
      // assumed to be a leaf: the relay's own first message bound its address, and everything it
      // relayed was refused.
      std::lock_guard<std::mutex> guard(routerLock);
      Node* self = nodeAt(from);
      self->lastHeard = millis(); // Here as well as upstreamFrom, so a node id is never bound with an old lastHeard for expireNodes to find
      Node* claimant = nullptr; // Another address that already speaks for this node id
      for (Node& node : nodes) {
        if ((&node != self) && node.speaksFor(nodeid)) {
          claimant = &node;
        }
      }
      permitted = true;
      if (!self->speaksFor(nodeid)) {
        if (claimant) { // The node has moved: it now comes up through this address
          if (claimant->nodeid == nodeid) {
            claimant->nodeid = String();
          } else {
            claimant->relayed.erase(std::remove(claimant->relayed.begin(), claimant->relayed.end(), nodeid), claimant->relayed.end());
          }
          #ifdef SYSTEM_ROUTER_DEBUG
            Serial.print(routerName); Serial.print(F(": ")); Serial.print(nodeid);
            Serial.print(F(" moved from address ")); Serial.print(claimant->address, HEX);
            Serial.print(F(" to ")); Serial.println(from, HEX);
          #endif
        }
        if (self->nodeid.length()) {
          self->relayed.push_back(nodeid);
          Serial.print(routerName); Serial.print(F(": address ")); Serial.print(from, HEX);
          Serial.print(F(" also relays for ")); Serial.println(nodeid);
        } else {
          self->nodeid = nodeid;
          Serial.print(routerName); Serial.print(F(": address ")); Serial.print(from, HEX);
          Serial.print(F(" is ")); Serial.println(nodeid);
        }
      }
    }
  }
  return permitted;
}

/* May a node below subscribe to this topic? Only within this node's organization and project. Without
 * that, a subscribe off the link makes this node read anything its own broker account can reach and
 * relay it back down - the read side of the hole relayPermitted() closes.
 *
 * NOT relayPermitted() itself, which is what this used to call. That takes the node id from the
 * topic, which for a subscription is the node being LISTENED TO, not the one asking: a wired input on
 * node A subscribing to node B's reading was refused if A had already claimed its address, or - if A
 * had not published yet - bound A's address to B, after which A's own readings were refused.
 */
bool System_Router::subscribePermitted(const String& topicPath) {
  const String projectTopic = frugal_iot.org + "/" + frugal_iot.project;
  const bool permitted = (topicPath == projectTopic) || topicPath.startsWith(projectTopic + "/");
  if (!permitted) {
    Serial.print(routerName); Serial.print(F(" refusing a subscription outside ")); Serial.print(projectTopic);
    Serial.print(F(" : ")); Serial.println(topicPath);
  }
  return permitted;
}

void System_Router::subscribeFrom(const uint64_t from, const String& topicPath) { // Any task
  if (subscribePermitted(topicPath)) { // Reports if not
    Serial.print(routerName); Serial.print(F(" forwarding subscription upstream ")); Serial.println(topicPath);
    // Remember the subscription before subscribing, because retained data may come back at once.
    // Nodes resend subscriptions (see resubscribePending), so a repeat is normal, and a second entry
    // would send every matching message to the node twice.
    {
      std::lock_guard<std::mutex> guard(routerLock); // Released before messages->subscribe - see router.h
      Node* node = nodeAt(from);
      node->lastHeard = millis();
      node->resubscribeAsked = false;
      bool known = false;
      for (const Subscription& sub : subscriptions) {
        if ((sub.node == node) && (sub.topicPath == topicPath)) {
          known = true;
        }
      }
      if (!known) {
        subscriptions.push_front({topicPath, node});
      }
    }
    frugal_iot.messages->subscribe(topicPath, subscribeFlags);
  }
}

void System_Router::upstreamFrom(const uint64_t from, const String& topicPath, const String& payload, const bool retain, const int qos) { // Any task
  // This is the one that mattered: without it, anything in range could have any topic in the
  // organization republished under this node's account - forged readings for any node, commands to
  // any actuator, retained values overwritten.
  if (relayPermitted(from, topicPath, payload)) { // Reports if not
    Serial.printf("%s forwarding upstream: %s=%s\n", routerName, topicPath.c_str(), payload.c_str());
    Node* node;
    {
      std::lock_guard<std::mutex> guard(routerLock); // Released before messages->send - see router.h
      node = nodeAt(from);
      node->lastHeard = millis();
      // A message from a node we hold no subscriptions for - so we have lost them, by restarting too
      // briefly for the node to notice, or by forgetting a node that slept (expireNodes). Ask it for
      // them, from loop(): once until it sends one, or again on each discovery packet.
      const bool discovery = (topicPath == frugal_iot.org + "/" + frugal_iot.project);
      if (!hasSubscriptionFrom(node) && (discovery || !node->resubscribeAsked)) {
        node->resubscribeAsked = true;
        if (std::find(resubscribePending.begin(), resubscribePending.end(), node) == resubscribePending.end()) {
          resubscribePending.push_front(node);
        }
      }
    }
    // Up through whatever uplink we have. The loopback carries the node, so dispatch() does not send
    // it straight back down to it.
    frugal_iot.messages->send(topicPath, payload, retain, qos, node);
  }
}

// Messages from anywhere - the broker, a loopback of this node's own, a node below - that match a
// subscription held for a node below go down to it. A loopback is what makes this work with no
// broker: a node's own publish, or one relayed up from another node below, reaches subscribers here.
// Split horizon: never back down to the node it came up from. That covers the loopback; the broker's
// echo of the same message carries no fromNode and still goes down - see "Duplicates" in
// docs/NETWORK_ROUTING_PLAN.md for why that is left to the application.
void System_Router::dispatch(System_Message& msg) { // Main task, inside System_Messages' lock
  std::lock_guard<std::mutex> guard(routerLock);
  for (const Subscription& sub : subscriptions) {
    if ((sub.node != msg.fromNode) && match_topic(msg.topicPath, sub.topicPath) && passesOn(msg, sub.node)) { // + and # wildcards
      queueDownstream(sub.node, msg.topicPath, msg.payload); // Sent from loop()
    }
  }
}

void System_Router::forgetNode(const uint64_t address) { // Main task
  Node* node;
  {
    std::lock_guard<std::mutex> guard(routerLock);
    node = nodeAt(address);
    subscriptions.remove_if([node](const Subscription& sub) { return sub.node == node; });
    resubscribePending.remove(node);
  }
  downstream.remove_if([node](const Downstream& m) { return m.node == node; });
  node->routeTold = String(); // If it comes back, tell it again
  // Release its node ids, so /status stops listing them. A node that has moved has already been
  // taken by its new address (relayPermitted); one that comes back claims its own again with its
  // first message. Main task, as relayPermitted reads them on any task -
  // so under the lock.
  {
    std::lock_guard<std::mutex> guard(routerLock);
    node->nodeid = String();
    node->relayed.clear();
    node->resubscribeAsked = false;
  }
  Serial.print(routerName); Serial.print(F(" forgot node ")); Serial.println(address, HEX);
}

// Act on what the receive path asked for, and send what is waiting
/* Tell nodes below our own cost to the broker, in a "route" frame, whenever it changes - and when a
 * node first subscribes. Their uplink's cost is their link's plus this. The payload is
 * "<cost> <hops> <nodeid>": hops and our nodeid are for display (frugal_iot/hops, frugal_iot/uplink),
 * and also sent on a change. A node on older firmware reads it with toInt(), which stops at the first
 * space, so it still gets the cost. Sent at once on a change,
 * which is what lets a node below drop a route that has gone before we could pick it as ours - see
 * decision 2 in docs/NETWORK_ROUTING_PHASE1_PLAN.md. On mDNS a peer that does not go up through us
 * is told too, and ignores it (rule 37).
 * Only to nodes with a subscription - every live node has at least its set/# - so a node that has
 * gone (forgetNode) is not sent to forever.
 */
void System_Router::loop() { // Main task
  std::forward_list<Node*> toAsk;
  std::forward_list<Node*> toTell;
  const String route = routeAdvert(); // Before the lock - see router.h
  {
    std::lock_guard<std::mutex> guard(routerLock);
    toAsk.swap(resubscribePending);
    for (Node& node : nodes) {
      if ((node.routeTold != route) && hasSubscriptionFrom(&node)) {
        node.routeTold = route;
        toTell.push_front(&node);
      }
    }
  }
  for (Node* const node : toAsk) {
    Serial.print(routerName); Serial.print(F(" asking node for subscriptions ")); Serial.println(node->address, HEX);
    queueDownstream(node, "resubscribe", String());
  }
  for (Node* const node : toTell) {
    Serial.print(routerName); Serial.print(F(" telling node ")); Serial.print(node->address, HEX); Serial.print(F(" route ")); Serial.println(route);
    queueDownstream(node, "route", route);
  }
  sendDownstreamQueued();
}

String System_Router::routeAdvert() { // Main task
  return String(frugal_iot.messages->ownCost()) + ' ' + String(frugal_iot.messages->ownHops()) + ' ' + frugal_iot.nodeid;
}

void System_Router::expireNodes(const unsigned long timeoutMs) { // Main task
  std::forward_list<uint64_t> silent;
  {
    std::lock_guard<std::mutex> guard(routerLock);
    // Read under the lock, as lastHeard is set under it on the receive task: so no lastHeard can be
    // later than now, and now - lastHeard cannot wrap round (it did once, in ESP-NOW's expiry)
    const unsigned long now = millis();
    for (Node& node : nodes) {
      const bool live = hasSubscriptionFrom(&node) || node.nodeid.length() || !node.relayed.empty();
      if (live && ((now - node.lastHeard) >= timeoutMs)) {
        silent.push_front(node.address);
      }
    }
  }
  for (const uint64_t address : silent) {
    forgetNode(address); // Takes the lock itself
  }
}

void System_Router::statusLines(Print* const out, const char* const moduleId) { // Main task
  std::lock_guard<std::mutex> guard(routerLock);
  for (Node& node : nodes) {
    if (below(node)) {
      out->print(moduleId); out->print(F("/below "));
      out->print(node.nodeid.length() ? node.nodeid : String(F("?")));
      out->print(' ');
      out->print(node.address, HEX);
      out->print('\n'); // As System_Base::statusLine, not println's \r\n
      for (const String& id : node.relayed) { // The nodes below it, if it is a relay
        out->print(moduleId); out->print(F("/below ")); out->print(id); out->print(' ');
        out->print(node.address, HEX); out->print('\n');
      }
    }
  }
}

size_t System_Router::nodesBelow() { // Main task
  std::lock_guard<std::mutex> guard(routerLock);
  size_t n = 0;
  for (Node& node : nodes) {
    if (below(node)) {
      n += 1 + node.relayed.size();
    }
  }
  return n;
}

// Downstream: matched => queued. A newer value for a topic still waiting replaces it, as
// System_Messages::sendRemote does upstream, so a slow node gets the latest rather than a backlog.
void System_Router::queueDownstream(Node* const node, const String& topicPath, const String& payload) { // Main task
  bool updated = false;
  for (Downstream& m : downstream) {
    if ((m.node == node) && (m.topicPath == topicPath)) {
      m.payload = payload;
      updated = true;
    }
  }
  if (!updated) {
    if (downstream.size() >= SYSTEM_ROUTER_DOWNSTREAM_MAX) {
      Serial.print(routerName); Serial.print(F(" downstream queue full, dropping ")); Serial.print(downstream.front().node->address, HEX);
      Serial.print(F(" ")); Serial.println(downstream.front().topicPath);
      downstream.pop_front();
    }
    downstream.push_back({node, topicPath, payload});
  }
}

/* Downstream: queued => link. Each node gets a turn, so one unreachable node does not hold up the rest.
 * A node whose send fails is left for SYSTEM_ROUTER_DOWN_RETRY_MS, or until it is heard from - a
 * sleeping leaf is listening just after it sends - and the rest of its queue waits with it. Trying it
 * every loop() costs a failed send each time: each failed mDNS send waits the whole ack, and a
 * restarting peer was sent 32 in 6 s. */
void System_Router::sendDownstreamQueued() { // Main task
  const unsigned long now = millis();
  for (auto it = downstream.begin(); it != downstream.end(); ) {
    Node* const node = it->node;
    const bool resting = node->downFailedAt && ((now - node->downFailedAt) < SYSTEM_ROUTER_DOWN_RETRY_MS)
      && ((long)(node->lastHeard - node->downFailedAt) <= 0);
    bool sent = false;
    if (!resting) {
      sent = sendDown(node, it->topicPath, it->payload);
      node->downFailedAt = sent ? 0 : (now ? now : 1); // 0 means "not failing"
    }
    if (sent) {
      it = downstream.erase(it);
    } else {
      ++it;
    }
  }
}

#endif // ESP32
