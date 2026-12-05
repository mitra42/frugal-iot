/* Frugal-IoT - mDNS peer-to-peer messaging */

#include "_settings.h"

#ifdef SYSTEM_MDNS_WANT

#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include "ESPAsyncWebServer.h"
#include "system/mdns.h"
#include "system/frugal.h" // for frugal_iot

System_Router_MDNS::System_Router_MDNS(System_MDNS* const mdns)
: System_Router("mDNS", false), // false: a peer has its own way to the broker - see mdns.h
  mdns(mdns)
{ }

// FNV-1a over the nodeid. Only has to tell this LAN's peers apart, and a nodeid is unique already.
uint64_t System_Router_MDNS::addressOf(const String& nodeId) {
  uint64_t hash = 0xcbf29ce484222325ULL;
  for (size_t i = 0; i < nodeId.length(); i++) {
    hash ^= (uint8_t)nodeId[i];
    hash *= 0x100000001b3ULL;
  }
  return hash;
}

void System_Router_MDNS::subscribeFromPeer(const String& nodeId, const String& topicPath) {
  const uint64_t address = addressOf(nodeId);
  {
    std::lock_guard<std::mutex> guard(routerLock); // Released before subscribeFrom, which takes it
    nodeAt(address)->nodeid = nodeId;
  }
  subscribeFrom(address, topicPath);
}

// POST it to the peer at wherever it is now. False - so it stays queued and is retried - while the
// peer has not been found yet (a subscribe can arrive before our own query finds it) or the POST fails.
bool System_Router_MDNS::sendDown(Node* const node, const String& topicPath, const String& payload) {
  bool sent = false;
  if (mdns->connected()) {
    for (const auto& peer : mdns->_peers) {
      if (peer.nodeId == node->nodeid) {
        #ifdef SYSTEM_MDNS_DEBUG
          Serial.print(F("mDNS: pushing ")); Serial.print(topicPath);
          Serial.print(F(" to subscriber ")); Serial.println(peer.nodeId);
        #endif
        sent = mdns->httpPost(peer.ip, peer.port, topicPath, payload);
      }
    }
  }
  return sent;
}

System_MDNS::System_MDNS()
: System_Base("mdns", "mDNS"),
  router(new System_Router_MDNS(this))
{ }

// Only what this node sends goes to peers - see System_Router_MDNS in mdns.h
void System_MDNS::dispatch(System_Message& msg) {
  System_Base::dispatch(msg);
  if (msg.isLoopback()) {
    router->dispatch(msg);
  }
}

void System_MDNS::resubscribeRequested(const String& peerNodeId) { // AsyncTCP task
  #ifdef SYSTEM_MDNS_DEBUG
    Serial.print(F("mDNS: resubscribe requested by ")); Serial.println(peerNodeId);
  #endif
  std::lock_guard<std::mutex> guard(resubscribeLock);
  resubscribePending.remove(peerNodeId); // Once each, however often asked
  resubscribePending.push_front(peerNodeId);
}

void System_MDNS::loop() {
  router->loop();
  // Resend our subscriptions to any peer that asked. A peer not found (yet) is dropped: our own
  // query finding it calls onNewPeer(), which sends them anyway.
  std::forward_list<String> toSend;
  {
    std::lock_guard<std::mutex> guard(resubscribeLock);
    toSend.swap(resubscribePending);
  }
  for (const String& nodeId : toSend) {
    for (const auto& peer : _peers) {
      if (peer.nodeId == nodeId) {
        frugal_iot.messages->subscribeViaMdns(peer.nodeId, peer.ip, peer.port);
      }
    }
  }
}

void System_MDNS::setup() {
  if (!MDNS.begin(frugal_iot.nodeid.c_str())) {
    Serial.println(F("mDNS: failed to start responder"));
  } else {
    MDNS.addService("frugaliot", "tcp", SYSTEM_MDNS_PORT);
    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: started as ")); Serial.print(frugal_iot.nodeid);
      Serial.print(F(".local port ")); Serial.println(SYSTEM_MDNS_PORT);
    #endif

    // Register a POST handler on the station WiFi interface (shared captive server).
    // Incoming posts carry name=<topicPath>&value=<payload> (form-encoded).
    // A special name "subscribe" registers the caller as a subscriber for value.
    frugal_iot.captive->addSTARoute(SYSTEM_MDNS_ENDPOINT, [](AsyncWebServerRequest *request) {
      const AsyncWebParameter* nameParam  = request->getParam("name",  true);
      const AsyncWebParameter* valueParam = request->getParam("value", true);
      if (nameParam && valueParam) {
        const String& name  = nameParam->value();
        const String& value = valueParam->value();
        if (name == "subscribe") {
          const AsyncWebHeader* deviceHeader = request->getHeader("X-Frugal-Device");
          if (deviceHeader) {
            #ifdef SYSTEM_MDNS_DEBUG
              Serial.print(F("mDNS: incoming subscribe for ")); Serial.print(value);
              Serial.print(F(" from ")); Serial.println(deviceHeader->value());
            #endif
            frugal_iot.mdns->addPeerSubscription(value, deviceHeader->value());
          } else {
            #ifdef SYSTEM_MDNS_DEBUG
              Serial.println(F("mDNS: incoming subscribe missing X-Frugal-Device header, ignoring"));
            #endif
          }
        } else if (name == "resubscribe") { // A peer has (re)started and lost what we subscribed to on it
          const AsyncWebHeader* deviceHeader = request->getHeader("X-Frugal-Device");
          if (deviceHeader) {
            frugal_iot.mdns->resubscribeRequested(deviceHeader->value());
          }
        } else {
          #ifdef SYSTEM_MDNS_DEBUG
            Serial.print(F("mDNS: incoming message "));
            Serial.print(name); Serial.print(F("=")); Serial.println(value);
          #endif
          frugal_iot.messages->queueIncoming(name, value, MsgFromMDNS);
        }
      }
      request->send(200, "text/plain", "OK");
    });
  }
}

void System_MDNS::periodically() {
  if (connected()) {
    // queryService blocks briefly while collecting mDNS responses.
    // On a quiet LAN this typically completes well under 1 s.
    int n = MDNS.queryService("frugaliot", "tcp");

    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: query found ")); Serial.print(n); Serial.println(F(" peer(s)"));
    #endif

    // Build a fresh peer list from this query's results
    std::forward_list<MdnsPeer> foundPeers;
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
      foundPeers.push_front({nodeId, ip, port});

      bool alreadyKnown = false;
      for (const auto& p : _peers) {
        if (p.nodeId == nodeId) {
          alreadyKnown = true;
        }
      }
      if (!alreadyKnown) {
        onNewPeer(nodeId, ip, port);
      }
    }

    // Detect peers that have disappeared
    for (const auto& existing : _peers) {
      bool stillPresent = false;
      for (const auto& found : foundPeers) {
        if (found.nodeId == existing.nodeId) {
          stillPresent = true;
        }
      }
      if (!stillPresent) {
        onPeerLost(existing.nodeId);
      }
    }

    _peers = foundPeers;
  }
}

void System_MDNS::onNewPeer(const String& nodeId, IPAddress ip, uint16_t port) {
  #ifdef SYSTEM_MDNS_DEBUG
    Serial.print(F("mDNS: new peer ")); Serial.print(nodeId);
    Serial.print(F(" at ")); Serial.println(ip.toString());
  #endif
  // Send any subscriptions we hold that match this peer's topic prefix
  frugal_iot.messages->subscribeViaMdns(nodeId, ip, port);
  // And ask it for any it holds on us. A peer is "new" when this node has just started, or the peer
  // has - and in either case whatever it subscribed to here may have gone with a restart, while the
  // peer, seeing nothing lost, would never send it again. The LoRa router's "resubscribe" does the
  // same job. An older peer that does not know the name just dispatches a message nothing matches.
  httpPost(ip, port, "resubscribe", frugal_iot.nodeid);
}

void System_MDNS::onPeerLost(const String& nodeId) {
  #ifdef SYSTEM_MDNS_DEBUG
    Serial.print(F("mDNS: lost peer ")); Serial.println(nodeId);
  #endif
  // Its subscriptions, and anything queued for it, go
  router->forgetNode(System_Router_MDNS::addressOf(nodeId));
}

bool System_MDNS::connected() {
  return WiFi.status() == WL_CONNECTED;
}

bool System_MDNS::publishToPeer(const String& topicPath, const String& payload,
                                bool /*retain*/, uint8_t /*qos*/) {
  bool sent = false;
  if (connected()) {
    // Only route set/ commands (org/project/nodeId/set/...) — not sensor readings.
    String prefix = frugal_iot.org + "/" + frugal_iot.project + "/";
    if (topicPath.startsWith(prefix)) {
      String rest     = topicPath.substring(prefix.length());
      int    slashPos = rest.indexOf('/');
      if (slashPos >= 0) {
        String nodeId      = rest.substring(0, slashPos);
        String afterNodeId = rest.substring(slashPos + 1);
        if (nodeId != frugal_iot.nodeid && afterNodeId.startsWith("set/")) {
          for (const auto& peer : _peers) {
            if (peer.nodeId == nodeId) {
              #ifdef SYSTEM_MDNS_DEBUG
                Serial.print(F("mDNS: routing ")); Serial.print(topicPath);
                Serial.print(F(" to peer ")); Serial.println(nodeId);
              #endif
              sent = httpPost(peer.ip, peer.port, topicPath, payload);
            }
          }
        }
      }
    }
  }
  return sent;
}

void System_MDNS::addPeerSubscription(const String& topicPath, const String& subscriberNodeId) {
  router->subscribeFromPeer(subscriberNodeId, topicPath); // Remembered once, however often it is sent
}

bool System_MDNS::httpPost(IPAddress ip, uint16_t port,
                           const String& name, const String& value) {
  bool success = false;
  HTTPClient http;
  String url = String("http://") + ip.toString() + ":" + String(port)
               + SYSTEM_MDNS_ENDPOINT;
  if (http.begin(url)) {
    http.setTimeout(500); // Short timeout — LAN peers should respond quickly
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    http.addHeader("X-Frugal-Device", frugal_iot.nodeid);
    String body = "name=" + urlEncode(name) + "&value=" + urlEncode(value);
    int code = http.POST(body);
    http.end();
    success = (code == 200);
    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: POST ")); Serial.print(ip.toString());
      Serial.print(F(" ")); Serial.print(name);
      Serial.print(F("=")); Serial.print(value);
      // 200 is success, -11 is timeout
      Serial.print(F(" -> ")); Serial.println(code);
    #endif
  } else {
    #ifdef SYSTEM_MDNS_DEBUG
      Serial.print(F("mDNS: httpPost begin failed ")); Serial.println(url);
    #endif
  }
  return success;
}

// Checks existing peers and sends an HTTP subscribe POST to any peer whose nodeId
// matches the topic's nodeId segment.
bool System_MDNS::notifyPeersOfSubscription(const String& topicPath) {
  bool sent = false;
  if (connected()) {
    String prefix = frugal_iot.org + "/" + frugal_iot.project + "/";
    if (topicPath.startsWith(prefix)) {
      String rest     = topicPath.substring(prefix.length());
      int    slashPos = rest.indexOf('/');
      if (slashPos >= 0) {
        String nodeId = rest.substring(0, slashPos);
        for (const auto& peer : _peers) {
          if (peer.nodeId == nodeId) {
            #ifdef SYSTEM_MDNS_DEBUG
              Serial.print(F("mDNS: new local subscription ")); Serial.print(topicPath);
              Serial.print(F(" -> notifying peer ")); Serial.println(nodeId);
            #endif
            if (httpPost(peer.ip, peer.port, "subscribe", topicPath)) {
              sent = true;
            }
          }
        }
      }
    }
  }
  return sent;
}

// Percent-encode a string for use in an application/x-www-form-urlencoded body.
// Topic paths contain '/' which must be encoded as %2F.
String System_MDNS::urlEncode(const String& s) {
  String encoded;
  encoded.reserve(s.length() + 16);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      encoded += c;
    } else {
      char buf[4];
      snprintf(buf, sizeof(buf), "%%%02X", (uint8_t)c);
      encoded += buf;
    }
  }
  return encoded;
}

#endif // SYSTEM_MDNS_WANT
