/* Frugal-IoT - ESP-NOW uplink and router - see espnow.h */

#include "_settings.h"
#ifdef SYSTEM_ESPNOW_WANT

#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_idf_version.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "system/espnow.h"
#include "system/frame.h"
#include "system/frugal.h"
#include "misc.h" // millisReached

static const uint64_t broadcastAddress = 0xFFFFFFFFFFFFULL;

/* The relay, kept across deep sleep, so a Power_Deep leaf goes straight back to it on waking rather
 * than waiting out SYSTEM_ESPNOW_STARTUP_MS and searching every channel - which would be most of a
 * short wake. Cleared whenever the relay is dropped; if it has gone, SYSTEM_ESPNOW_FAILS sends find
 * that out as they would for any relay. */
RTC_DATA_ATTR static bool rtcRelayValid = false;
RTC_DATA_ATTR static uint64_t rtcRelay = 0;
RTC_DATA_ATTR static uint8_t rtcRelayCost = SYSTEM_ROUTE_NONE;
RTC_DATA_ATTR static uint8_t rtcRelayHops = 0;
RTC_DATA_ATTR static uint8_t rtcRelayChannel = 0;
// ESP-NOW was the uplink last in use - kept when the relay is lost, cleared only when another uplink
// is used. A deep-sleep wake with it set skips SYSTEM_ESPNOW_STARTUP_MS - see wantSearch()
RTC_DATA_ATTR static bool rtcUsedESPNow = false;

// A MAC as a link address, most significant byte first - so it prints in hex as the MAC does
static uint64_t addressOf(const uint8_t* mac) {
  uint64_t a = 0;
  for (uint8_t i = 0; i < 6; i++) {
    a = (a << 8) | mac[i];
  }
  return a;
}
static void macOf(const uint64_t address, uint8_t* mac) {
  for (uint8_t i = 0; i < 6; i++) {
    mac[i] = (address >> (8 * (5 - i))) & 0xFF;
  }
}

static uint8_t currentChannel() {
  uint8_t primary = 0;
  wifi_second_chan_t second;
  esp_wifi_get_channel(&primary, &second);
  return primary;
}

// ====== Callbacks - WiFi task ======

static SemaphoreHandle_t sendDone = nullptr; // Given by the send callback; sendTo() waits on it
static volatile bool sendOk = false;
static System_ESPNow* theLink = nullptr;     // For the receive callback, which has no context argument

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
static void onSent(const esp_now_send_info_t* /*info*/, esp_now_send_status_t status) {
#else
static void onSent(const uint8_t* /*mac*/, esp_now_send_status_t status) {
#endif
  sendOk = (status == ESP_NOW_SEND_SUCCESS);
  if (sendDone) {
    xSemaphoreGive(sendDone);
  }
}

static void onReceived(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (theLink) {
    theLink->received(info, data, len);
  }
}

// Copy it and go - see "Threads" in espnow.h
void System_ESPNow::received(const esp_now_recv_info_t* info, const uint8_t* data, const int len) { // WiFi task
  if (info && data && (len > 0)) {
    Rx r;
    r.from = addressOf(info->src_addr);
    r.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : -127;
    r.channel = info->rx_ctrl ? info->rx_ctrl->channel : 0;
#ifdef SYSTEM_WIFI_LR_WANT
    r.rate = info->rx_ctrl ? info->rx_ctrl->rate : 0; // See SYSTEM_ESPNOW_RX_RATE_LR_*
#else
    r.rate = 0;
#endif
    r.at = millis();                    // When the radio had it - loop() may be some time getting to it
    r.data.assign(data, data + len);
    std::lock_guard<std::mutex> guard(rxLock);
    if (rx.size() >= SYSTEM_ESPNOW_RX_MAX) {
      rx.pop_front(); // Oldest first: a newer value is worth more
    }
    rx.push_back(std::move(r));
  }
}

// ====== Router ======

System_Router_ESPNow::System_Router_ESPNow(System_ESPNow* link)
: System_Router("ESP-NOW"), link(link) {}

/* Downstream: relay => node. "route" goes as an advertisement (advert.h), the rest as frames.
 * A node below that did not ack the last send is probably asleep (a Power_Deep leaf). Trying it on
 * every loop() would cost a failed send per queued message per pass, so it is left until it is heard
 * from - when it is awake, and listening for exactly these - or SYSTEM_ESPNOW_CHILD_RETRY_MS passes.
 */
bool System_Router_ESPNow::sendDown(Node* const node, const String& topicPath, const String& payload) { // Main task
  bool sent = false;
  System_ESPNow::Child* const child = link->childAt(node->address);
  const bool resting = child && child->unreachable && ((millis() - child->failedAt) < SYSTEM_ESPNOW_CHILD_RETRY_MS);
  if (!link->radioBusy() && !resting) {
    if (topicPath == "route") {
      System_Advert a = link->ownAdvert(ADVERT_ROUTE);
      const long c = payload.toInt();
      a.cost = ((c >= 0) && (c < SYSTEM_ROUTE_NONE)) ? (uint8_t)c : SYSTEM_ROUTE_NONE;
      const std::vector<uint8_t> bytes = advertEncode(a);
      sent = link->sendTo(node->address, bytes.data(), bytes.size());
    } else {
      sent = link->sendFrame(node->address, topicPath, payload, false, QOS_DOWNSTREAM);
    }
    if (child) {
      child->unreachable = !sent;
      if (!sent) {
        child->failedAt = millis();
      }
    }
  }
  return sent;
}

// ====== Uplink ======

bool System_Uplink_ESPNow::connected() {
  return link->relayValid;
}
// The relay's own cost plus this hop - SYSTEM_ROUTE_NONE if it has no route
uint8_t System_Uplink_ESPNow::cost() {
  return link->relayValid ? routeCost(SYSTEM_COST_ESPNOW, link->relayCost) : SYSTEM_ROUTE_NONE;
}
uint8_t System_Uplink_ESPNow::hops() {
  return (link->relayHops < 254) ? (link->relayHops + 1) : 255;
}
String System_Uplink_ESPNow::parent() {
  return link->relayValid ? System_ESPNow::nodeidOf(link->relay) : String();
}
bool System_Uplink_ESPNow::publish(const String& topicPath, const String& payload, const bool retain, const int qos) { // Main task
  bool ok = false;
  // While WiFi scans, sends fail through no fault of the relay: wait, and do not count it against it
  if (link->relayValid && !link->radioBusy()) {
    ok = link->sendFrame(link->relay, topicPath, payload, retain, qos);
    if (ok) {
      link->fails = 0;
    } else {
      link->relayFailed();
    }
  }
  return ok;
}
// A subscription goes to the relay as a "subscribe" frame - see System_Router::subscribeFrom
bool System_Uplink_ESPNow::subscribe(const String& topicPath) {
  return publish("subscribe", topicPath, false, 1);
}

// ====== Link module ======

System_ESPNow::System_ESPNow()
: System_Base("espnow", "ESP-NOW"),
  router(new System_Router_ESPNow(this)),
  uplink(new System_Uplink_ESPNow(this))
{
  theLink = this;
}

// WiFi has to be running first, which it is by the time setup() is reached - but loop() retries anyway
bool System_ESPNow::start() {
  wifi_mode_t mode;
  if ((esp_wifi_get_mode(&mode) == ESP_OK) && (mode != WIFI_MODE_NULL)) {
    if (!sendDone) {
      sendDone = xSemaphoreCreateBinary();
    }
    setStationProtocol();
    const esp_err_t err = esp_now_init();
    if (err != ESP_OK) {
      Serial.print(F("ESP-NOW: init failed ")); Serial.println(esp_err_to_name(err));
    } else {
      esp_now_register_send_cb(onSent);
      esp_now_register_recv_cb(onReceived);
      uint32_t version = 1;
      esp_now_get_version(&version);
      maxLen = (version >= 2) ? ESP_NOW_MAX_DATA_LEN_V2 : ESP_NOW_MAX_DATA_LEN;
      started = ensurePeer(broadcastAddress);
      if (started && rtcRelayValid && System_Power::wokeFromDeepSleep() && !frugal_iot.wifi->connected()) {
        relay = rtcRelay;
        relayCost = rtcRelayCost;
        relayHops = rtcRelayHops;
        relayChannel = rtcRelayChannel;
        esp_wifi_set_channel(relayChannel, WIFI_SECOND_CHAN_NONE);
        relayValid = ensurePeer(relay);
        Serial.print(F("ESP-NOW: back to relay ")); Serial.print(relay, HEX);
        Serial.print(F(" channel ")); Serial.println(relayChannel);
      }
      Serial.print(F("ESP-NOW: started, version ")); Serial.print(version);
      Serial.print(F(" max ")); Serial.print(maxLen);
      uint8_t mac[6];
      esp_wifi_get_mac(WIFI_IF_STA, mac);
      Serial.print(F(" address ")); Serial.print(addressOf(mac), HEX);
      Serial.print(F(" channel ")); Serial.println(currentChannel());
    }
  }
  return started;
}

/* LR in the station's protocol bitmap with SYSTEM_WIFI_LR_WANT, out of it without - explicitly in both
 * directions, because the IDF keeps the bitmap in NVS (Arduino's WiFi storage is flash): a board that
 * once ran an LR build would otherwise still have LR under one that is not (found 2026-12-08, Phase 2
 * spike). Only written when it differs, so not on every boot. The other bits are kept as they are. */
void System_ESPNow::setStationProtocol() {
  uint8_t has = 0;
  protocolTriedAt = millis();
  if (esp_wifi_get_protocol(WIFI_IF_STA, &has) == ESP_OK) {
#ifdef SYSTEM_WIFI_LR_WANT
    const uint8_t want = has | WIFI_PROTOCOL_LR;
#else
    const uint8_t want = has & ~WIFI_PROTOCOL_LR;
#endif
    if (want == has) {
      protocolSet = true;
    } else {
      const esp_err_t err = esp_wifi_set_protocol(WIFI_IF_STA, want);
      protocolSet = (err == ESP_OK);
      Serial.print(F("ESP-NOW: 802.11 LR ")); Serial.print((want & WIFI_PROTOCOL_LR) ? F("on") : F("off"));
      Serial.print(F(" in the station bitmap 0x")); Serial.print(has, HEX); Serial.print(F(" -> 0x")); Serial.print(want, HEX);
      Serial.print(F(" ")); Serial.println(esp_err_to_name(err));
    }
  }
}

void System_ESPNow::setup() {
  readConfigFromFS(); // espnow/relay
  start();
}

void System_ESPNow::dispatch(System_Message& msg) {
  System_Base::dispatch(msg);
  if (msg.isSet() && (msg.module() == id) && (msg.leaf() == "relay")) {
    relaySetting = msg.payload.toInt() ? 1 : 0;
    if (!msg.isFromFS()) {
      writeConfigToFS(msg.leaf(), msg.payload);
    }
    Serial.print(F("ESP-NOW: relaying ")); Serial.println(relaying() ? F("on") : F("off"));
  }
  router->dispatch(msg);
}

bool System_ESPNow::relaying() {
  return (relaySetting >= 0) ? (relaySetting == 1) : (frugal_iot.powercontroller->mode == Power_Loop);
}

/* A relay with nodes below stays able to hear them - as a LoRa gateway does (decision 3). And a
 * search, once begun, is finished: it is under 3 s, and one cut off by sleep every cycle finds nothing. */
bool System_ESPNow::okToSleep(const unsigned long /*ms*/, const uint16_t how) {
  return !searching && (children.empty() || !(how & (PauseWiFiBit | LightSleepBit | DeepSleepBit)));
}

void System_ESPNow::statusLines(Print* out, const bool full) {
  System_Base::statusLines(out, full);
  if (relaySetting >= 0) {
    statusLine(out, "relay", String(relaySetting));
  }
  if (full) {
    statusLine(out, "relaying", String(relaying() ? 1 : 0));
    statusLine(out, "uplink", relayValid
      ? (nodeidOf(relay) + " " + String(relay, HEX) + " cost " + String(uplink->cost()) + " hops " + String(uplink->hops()) + " channel " + String(relayChannel))
      : String("none"));
    statusLine(out, "children", String(children.size()));
#ifdef SYSTEM_WIFI_LR_WANT
    statusLine(out, "lr", String(lrPeers.size()) + " peers at LR");
#endif
  }
  router->statusLines(out, id); // The nodes below, whenever there are any
}

String System_ESPNow::nodeidOf(const uint64_t address) {
  return String(F("esp32-")) + Sprintf("%02x%02x%02x",
    (unsigned)(address & 0xFF), (unsigned)((address >> 8) & 0xFF), (unsigned)((address >> 16) & 0xFF));
}

System_ESPNow::Child* System_ESPNow::childAt(const uint64_t address) {
  Child* found = nullptr;
  for (Child& c : children) {
    if (c.address == address) {
      found = &c;
    }
  }
  return found;
}

bool System_ESPNow::heardFromChild(const uint64_t address) {
  Child* c = childAt(address);
  bool ok = true;
  if (c) {
    c->lastHeard = millis();
    c->unreachable = false; // Awake: whatever is queued for it goes on this pass - see sendDown
  } else if (!relaying() || (children.size() >= SYSTEM_ESPNOW_CHILDREN_MAX)) {
    Serial.print(F("ESP-NOW: not taking node ")); Serial.print(address, HEX);
    Serial.println(relaying() ? F(" - full") : F(" - not relaying"));
    refuse(address); // Or it would go on sending to us: its frames are acked by the radio all the same
    dropPeerUnlessKnown(address);
    ok = false;
  } else {
    Child n;
    n.address = address;
    n.lastHeard = millis();
    children.push_back(n);
  }
  return ok;
}

// Rule 28: liveness rather than notification. A node that has moved to another relay, or gone, is
// forgotten after SYSTEM_ESPNOW_CHILD_TIMEOUT_MS - its subscriptions, its queue and its peer slot
void System_ESPNow::expireChildren(const unsigned long now) {
  for (auto it = children.begin(); it != children.end(); ) {
    if ((now - it->lastHeard) >= SYSTEM_ESPNOW_CHILD_TIMEOUT_MS) {
      const uint64_t address = it->address;
      it = children.erase(it);
      router->forgetNode(address);
      dropPeerUnlessKnown(address);
    } else {
      ++it;
    }
  }
}

/* Tell a node we are not its relay: a route advert with the relaying flag clear, which makes it drop
 * us and search again (handleAdvert, ADVERT_ROUTE). Sent to a node whose frame we refused - it is
 * awake then, even a sleeping leaf - and to every node below when relaying is switched off. Without
 * it a refused node would never know: ESP-NOW acks a frame in the radio, whatever we then do with it,
 * so the node counts no failures and keeps its relay (found 2026-12-07, testing espnow/relay). */
void System_ESPNow::refuse(const uint64_t address) {
  System_Advert a = ownAdvert(ADVERT_ROUTE);
  a.flags = 0; // Not relaying - for this node, whatever the reason
  a.cost = SYSTEM_ROUTE_NONE;
  a.capacity = 0;
  const std::vector<uint8_t> bytes = advertEncode(a);
  const bool ok = sendTo(address, bytes.data(), bytes.size());
  Serial.print(F("ESP-NOW: told ")); Serial.print(address, HEX);
  Serial.println(ok ? F(" we are not its relay") : F(" we are not its relay - no ack, it will be told when next heard"));
}

// Relaying has been switched off: let every node below know, and forget them (rule 28)
void System_ESPNow::dropChildren() {
  std::vector<Child> was;
  was.swap(children); // Empty first, so dropPeerUnlessKnown removes their peer slots
  for (const Child& c : was) {
    refuse(c.address);
    router->forgetNode(c.address);
    dropPeerUnlessKnown(c.address);
  }
}

void System_ESPNow::loop() {
  static unsigned long lastStartTry = 0;
  const unsigned long now = millis();
  if (!started) {
    if ((now - lastStartTry) > 1000) {
      lastStartTry = now;
      start();
    }
  } else {
    /* Retried once a second until it takes: until WiFi's first scan has finished, the IDF refuses it
     * with ESP_ERR_INVALID_ARG (Heltec V3, 2026-12-08: refused at start(), taken 3 s later) */
    if (!protocolSet && !radioBusy() && ((now - protocolTriedAt) >= 1000)) {
      protocolTriedAt = now;
      setStationProtocol();
    }
    std::list<Rx> todo;
    {
      std::lock_guard<std::mutex> guard(rxLock);
      todo.swap(rx);
    }
    for (const Rx& r : todo) {
      handle(r);
    }
    /* Back on the relay's channel after anything moved us off it. A WiFi scan hops every channel and
     * leaves the radio where it ended, and a node with no WiFi of its own - the usual leaf - rescans
     * every so often, so after one every send to the relay failed until enough had failed to drop it
     * and search again (found 2026-12-07: 84 failures in the 3 s after a scan). Not while the station
     * is connected (its AP sets the channel, and the relay was found on it), nor while scanning or
     * searching, which move the channel themselves. */
    if (relayValid && relayChannel && !searching && !radioBusy() && !frugal_iot.wifi->connected()
        && (currentChannel() != relayChannel)) {
      esp_wifi_set_channel(relayChannel, WIFI_SECOND_CHAN_NONE);
    }
    /* millis() afresh, not now: handle() above has just set lastHeard to a millis() later than now,
     * and now - lastHeard would wrap to ~49 days, so a node was forgotten each time it was heard from
     * - with its subscriptions, so nothing could reach it (found on hardware, 2026-12-07). */
    expireChildren(millis());
    const bool nowRelaying = relaying();
    if (wasRelaying && !nowRelaying) {
      dropChildren(); // espnow/relay set to 0, or a power mode that does not relay
    }
    wasRelaying = nowRelaying;
    dropRelayIfNotNeeded();
    searchLoop(now);
    answersLoop(now);
#ifdef SYSTEM_WIFI_LR_WANT
    lrDoubtsLoop(millis()); // Afresh, as for expireChildren: handle() may have set since after now
#endif
    // Wherever the relay changed, the copy that survives deep sleep follows
    rtcRelayValid = relayValid;
    rtcRelay = relay;
    rtcRelayCost = relayCost;
    rtcRelayHops = relayHops;
    rtcRelayChannel = relayChannel;
    System_Uplink* const active = frugal_iot.messages->activeUplink();
    if (active) {
      rtcUsedESPNow = (active == uplink);
    }
  }
  router->loop(); // Sends nothing until started: sendTo refuses
}

bool System_ESPNow::radioBusy() {
  const WiFiStatusType s = frugal_iot.wifi->status;
  return (s == WIFI_STARTING) || (s == WIFI_SCANNING) || (s == WIFI_CONNECTING) || (s == WIFI_STABILIZING) || (s == WIFI_PAUSED);
}

bool System_ESPNow::ensurePeer(const uint64_t address) {
  uint8_t mac[6];
  macOf(address, mac);
  bool ok = esp_now_is_peer_exist(mac);
  if (!ok) {
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = 0;          // Whatever channel the radio is on
    peer.ifidx = WIFI_IF_STA;  // Sent from the STA MAC, which is what others know us by
    peer.encrypt = false;      // Decision 4
    const esp_err_t err = esp_now_add_peer(&peer);
    ok = (err == ESP_OK);
    if (!ok) {
      Serial.print(F("ESP-NOW: cannot add peer ")); Serial.print(address, HEX);
      Serial.print(F(" ")); Serial.println(esp_err_to_name(err));
#ifdef SYSTEM_WIFI_LR_WANT
    } else if (isLR(address)) {
      setPeerRate(address, true); // A new peer starts at the ordinary rate
#endif
    }
  }
  return ok;
}

void System_ESPNow::dropPeerUnlessKnown(const uint64_t address) {
  if (!(relayValid && (address == relay)) && !childAt(address)) {
    uint8_t mac[6];
    macOf(address, mac);
    esp_now_del_peer(mac);
  }
}

bool System_ESPNow::sendTo(const uint64_t address, const uint8_t* const data, const size_t len) { // Main task
  bool ok = false;
  if (started && (len <= maxLen) && ensurePeer(address)) {
    uint8_t mac[6];
    macOf(address, mac);
    xSemaphoreTake(sendDone, 0); // Clear one left by a send that timed out
    if (esp_now_send(mac, data, len) == ESP_OK) {
      // At LR the frame, and every retry, takes longer - see SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS
      const unsigned long wait = isLR(address) ? SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS : SYSTEM_ESPNOW_SEND_TIMEOUT_MS;
      ok = (xSemaphoreTake(sendDone, pdMS_TO_TICKS(wait)) == pdTRUE) && sendOk;
    }
  }
  if (relayValid && (address == relay) && !radioBusy()) { // Busy: it would have failed anyway, so says nothing of the link
    relayStatsCheck();
    relayAcks = (uint16_t)((relayAcks << 1) | (ok ? 1 : 0));
    if (relaySends < SYSTEM_ESPNOW_LINK_SENDS) {
      relaySends++;
    }
  }
  return ok;
}

// The relay's link figures are for the relay they were counted against; start again on a new one
void System_ESPNow::relayStatsCheck() {
  if (relayStatsOf != relay) {
    relayStatsOf = relay;
    relayAcks = 0;
    relaySends = 0;
    relayHeardAt = 0;
  }
}

bool System_ESPNow::sendFrame(const uint64_t address, const String& topicPath, const String& payload, const bool retain, const int qos) {
  const std::vector<uint8_t> frame = frameEncode(topicPath, payload, retain, qos, maxLen);
  return sendTo(address, frame.data(), frame.size());
}

bool System_ESPNow::isLR(const uint64_t address) {
  bool lr = false;
#ifdef SYSTEM_WIFI_LR_WANT
  if (address == broadcastAddress) {
    lr = broadcastLR;
  } else {
    for (const uint64_t a : lrPeers) {
      lr = lr || (a == address);
    }
  }
#else
  (void)address;
#endif
  return lr;
}

#ifdef SYSTEM_WIFI_LR_WANT
bool System_ESPNow::rateIsLR(const uint8_t rxRate) {
  return (rxRate == SYSTEM_ESPNOW_RX_RATE_LR_250K) || (rxRate == SYSTEM_ESPNOW_RX_RATE_LR_500K);
}

// The rate frames go to this peer at: LR, or ESP-NOW's default of 1 Mbps 802.11b
bool System_ESPNow::setPeerRate(const uint64_t address, const bool lr) {
  uint8_t mac[6];
  macOf(address, mac);
  esp_now_rate_config_t rate = {};
  rate.phymode = lr ? WIFI_PHY_MODE_LR : WIFI_PHY_MODE_11B;
  rate.rate = lr ? SYSTEM_ESPNOW_LR_RATE : WIFI_PHY_RATE_1M_L;
  const esp_err_t err = esp_now_set_peer_rate_config(mac, &rate);
  if (err != ESP_OK) {
    Serial.print(F("ESP-NOW: cannot set rate for ")); Serial.print(address, HEX);
    Serial.print(F(" ")); Serial.println(esp_err_to_name(err));
  }
  return err == ESP_OK;
}

void System_ESPNow::lrDoubtsLoop(const unsigned long now) {
  for (auto it = lrDoubts.begin(); it != lrDoubts.end(); ) {
    if ((now - it->since) >= SYSTEM_ESPNOW_LR_DOUBT_MS) {
      markLR(it->address, false);
      it = lrDoubts.erase(it);
    } else {
      ++it;
    }
  }
}

void System_ESPNow::markLR(const uint64_t address, const bool lr) {
  if (isLR(address) != lr) {
    if (lr) {
      if (lrPeers.size() >= SYSTEM_ESPNOW_LR_PEERS_MAX) {
        lrPeers.erase(lrPeers.begin());
      }
      lrPeers.push_back(address);
    } else {
      for (auto it = lrPeers.begin(); it != lrPeers.end(); ) {
        it = (*it == address) ? lrPeers.erase(it) : (it + 1);
      }
    }
    uint8_t mac[6];
    macOf(address, mac);
    if (esp_now_is_peer_exist(mac)) {
      setPeerRate(address, lr);
    }
    Serial.print(F("ESP-NOW: ")); Serial.print(address, HEX); Serial.println(lr ? F(" has LR") : F(" not at LR"));
  }
}
#endif // SYSTEM_WIFI_LR_WANT

/* Found on hardware, 2026-12-06: a Power_Deep leaf back on its relay after waking had several messages
 * queued, sent them all in its first loop() before the radio was ready, got five failures in a few
 * milliseconds and dropped a relay that was fine. So a run of failures also has to last. */
void System_ESPNow::relayFailed() {
  if (fails == 0) {
    firstFailAt = millis();
  }
  fails++;
  if ((fails >= SYSTEM_ESPNOW_FAILS) && ((millis() - firstFailAt) >= SYSTEM_ESPNOW_FAIL_MS)) {
    Serial.print(F("ESP-NOW: relay ")); Serial.print(relay, HEX); Serial.print(F(" not answering - dropped after "));
    Serial.print(fails); Serial.println(F(" failures"));
    relayValid = false;
    relayCost = SYSTEM_ROUTE_NONE;
    fails = 0;
    nextSearchAt = millis(); // Look for another at once
    searchBackoff = SYSTEM_ESPNOW_SEARCH_MS;
  }
}

/* `to` is who the advert goes to, when it goes to one node. A node already below us holds a slot, so
 * that slot is free for it: without this a full relay would not answer a child that had rebooted -
 * its entry stays for SYSTEM_ESPNOW_CHILD_TIMEOUT_MS - and the child would find no relay for half an
 * hour (found 2026-12-11, chain test with SYSTEM_ESPNOW_CHILDREN_MAX=1). */
System_Advert System_ESPNow::ownAdvert(const System_Advert_Kind kind, const uint64_t to) {
  System_Advert a;
  a.kind = kind;
  a.projectHash = advertOwnProjectHash();
  a.cost = frugal_iot.messages->ownCost();
  a.hops = frugal_iot.messages->ownHops();
  const size_t n = children.size() - ((to && childAt(to)) ? 1 : 0);
  a.capacity = (n >= SYSTEM_ESPNOW_CHILDREN_MAX) ? 0 : (SYSTEM_ESPNOW_CHILDREN_MAX - n);
  a.flags = relaying() ? SYSTEM_ADVERT_FLAG_RELAYING : 0;
#ifdef SYSTEM_WIFI_LR_WANT
  a.flags |= SYSTEM_ADVERT_FLAG_LR;
#endif
  a.channel = currentChannel();
  return a;
}

// ====== Receive - main task ======

void System_ESPNow::handle(const Rx& r) {
  if (relayValid && (r.from == relay)) { // For display - see relayAcks
    relayStatsCheck();
    relayRssi = r.rssi;
    relayHeardAt = r.at;
    #ifdef SYSTEM_WIFI_LR_WANT
      relayHeardLR = rateIsLR(r.rate);
    #endif
  }
  Child* heard = childAt(r.from);
  if (heard) {
    heard->rssi = r.rssi;
  }
#ifdef SYSTEM_WIFI_LR_WANT
  // Whatever it is, a frame that came at LR is from a node with LR. What says it does not is below:
  // a probe at the ordinary rate, or an answer or route without SYSTEM_ADVERT_FLAG_LR
  if (rateIsLR(r.rate)) {
    markLR(r.from, true);
    for (auto it = lrDoubts.begin(); it != lrDoubts.end(); ) {
      it = (it->address == r.from) ? lrDoubts.erase(it) : (it + 1);
    }
  }
#endif
  if (advertIs(r.data.data(), r.data.size())) {
    System_Advert a;
    if (advertDecode(r.data.data(), r.data.size(), a)) {
      handleAdvert(r, a);
    }
  } else {
    String topicPath;
    String payload;
    bool retain;
    int qos;
    bool downstream;
    if (frameDecode(r.data, maxLen, topicPath, payload, retain, qos, downstream)) { // Reports if not
      const bool fromRelay = relayValid && (r.from == relay);
      if (downstream) {
        // Control frames only from our relay (MESSAGE_ROUTING.md rule 37); data from anyone - it only
        // goes down, so cannot loop. (A "route" comes as an advert on ESP-NOW - see handleAdvert.)
        if ((topicPath == "resubscribe") && !fromRelay) {
          // Not answered
          #ifdef SYSTEM_ROUTER_DEBUG
            Serial.print(F("ESP-NOW: ignoring resubscribe from ")); Serial.print(r.from, HEX);
            Serial.println(F(", not our relay"));
          #endif
        } else if (topicPath == "resubscribe") {
          Serial.println(F("ESP-NOW: relay asked for subscriptions, resending"));
          frugal_iot.messages->reQueueSubscriptions();
        } else {
          frugal_iot.messages->queueIncoming(topicPath, payload, MsgFromESPNow);
        }
      } else if (fromRelay) {
        // Our relay is sending up through us, while we go up through it: a loop of two. Drop it, so
        // we search again - and our own cost, now gone, reaches it in a "route" frame.
        #ifdef SYSTEM_ROUTER_DEBUG
          Serial.print(F("ESP-NOW: relay ")); Serial.print(relay, HEX);
          Serial.println(F(" is sending up through us - a loop, dropping it"));
        #endif
        relayValid = false;
        relayCost = SYSTEM_ROUTE_NONE;
        nextSearchAt = millis() + searchBackoff;
      } else if (!heardFromChild(r.from)) {
        // Full, or not relaying - reported there
      } else if (topicPath == "subscribe") {
        router->subscribeFrom(r.from, payload);
      } else {
        router->upstreamFrom(r.from, topicPath, payload, retain, qos);
      }
    }
  }
}

void System_ESPNow::handleAdvert(const Rx& r, const System_Advert& a) {
  if (a.projectHash == advertOwnProjectHash()) {
    switch (a.kind) {
      case ADVERT_PROBE: {
#ifdef SYSTEM_WIFI_LR_WANT
        /* A node with LR probes at the ordinary rate and then at LR (probeOn). So the ordinary one only
         * casts doubt: if the LR one does not follow within SYSTEM_ESPNOW_LR_DOUBT_MS, it has no LR, has
         * lost it, or is close enough not to need it, and is unmarked (lrDoubtsLoop) - and if it has,
         * its frames at LR will mark it again. Unmarking at once logged an off-and-on pair for every
         * probe, and could answer at 1M in between. */
        if (!rateIsLR(r.rate) && isLR(r.from)) {
          bool doubted = false;
          for (const LRDoubt& d : lrDoubts) {
            doubted = doubted || (d.address == r.from);
          }
          if (!doubted) {
            lrDoubts.push_back({r.from, millis()});
          }
        }
#endif
        const System_Advert own = ownAdvert(ADVERT_ANSWER, r.from);
        /* Not while hopping channels ourselves, and not to the relay we are actually going up through.
         * With routes, cost alone stops a loop: a node below always costs more than the one above, so
         * the one above never takes it. Without - the LCD case, where a node with no route may take a
         * relay with none - it does not, and answering the relay we use would let it pick us. A relay
         * of an uplink we are not using is answered: it is as much a candidate as anyone else.
         */
        const bool ourActiveRelay = relayValid && (r.from == relay) && (frugal_iot.messages->activeUplink() == uplink);
        if (relaying() && !searching && own.capacity && !ourActiveRelay) {
          bool pending = false;
          for (const PendingAnswer& p : answers) {
            pending = pending || (p.to == r.from);
          }
          if (!pending) {
            answers.push_back({r.from, millis() + (unsigned long)random(SYSTEM_ESPNOW_ANSWER_JITTER_MS + 1), r.at});
          }
        }
        break;
      }
      case ADVERT_ANSWER:
#ifdef SYSTEM_WIFI_LR_WANT
        markLR(r.from, a.flags & SYSTEM_ADVERT_FLAG_LR);
#endif
        if (searching) {
          bool seen = false;
          for (System_AdvertHeard& h : heard) {
            if (h.address == r.from) {
              h = {r.from, a, r.rssi, r.channel};
              seen = true;
            }
          }
          if (!seen) {
            heard.push_back({r.from, a, r.rssi, r.channel});
          }
        } else {
          Serial.print(F("ESP-NOW: answer from ")); Serial.print(r.from, HEX); Serial.print(F(" came ")); 
          Serial.print(r.at - searchEndedAt); Serial.println(F("ms after the search ended"));
        }
        break;
      case ADVERT_ROUTE:
#ifdef SYSTEM_WIFI_LR_WANT
        markLR(r.from, a.flags & SYSTEM_ADVERT_FLAG_LR);
#endif
        if (relayValid && (r.from == relay) && !(a.flags & SYSTEM_ADVERT_FLAG_RELAYING)) {
          // Our relay is not taking us - switched off, or refused a frame of ours. See refuse().
          Serial.print(F("ESP-NOW: relay ")); Serial.print(relay, HEX); Serial.println(F(" is not relaying for us, dropping it"));
          relayValid = false;
          relayCost = SYSTEM_ROUTE_NONE;
          nextSearchAt = millis(); // Search now - it will not answer, so another relay, or none
        } else if (relayValid && (r.from == relay)) {
          if (a.cost != relayCost) {
            Serial.print(F("ESP-NOW: relay cost ")); Serial.print(relayCost); Serial.print(F(" -> ")); Serial.println(a.cost);
          }
          relayCost = a.cost;
          relayHops = a.hops;
        }
        break;
    }
  }
}

void System_ESPNow::answersLoop(const unsigned long now) {
  for (auto it = answers.begin(); it != answers.end(); ) {
    if ((long)(now - it->due) >= 0) {
      const System_Advert a = ownAdvert(ADVERT_ANSWER, it->to);
      const std::vector<uint8_t> bytes = advertEncode(a);
      const bool ok = sendTo(it->to, bytes.data(), bytes.size());
      Serial.print(F("ESP-NOW: answered probe from ")); Serial.print(it->to, HEX);
      Serial.print(F(" cost ")); Serial.print(a.cost);
      // The prober listens for SYSTEM_ESPNOW_PROBE_WINDOW_MS: an answer later than that is wasted
      Serial.print(F(" after ")); Serial.print(millis() - it->heardAt); Serial.print(F("ms"));
      Serial.println(ok ? F("") : F(" - no ack"));
      dropPeerUnlessKnown(it->to);
      it = answers.erase(it);
    } else {
      ++it;
    }
  }
}

// ====== Searching for a relay - main task ======

uint8_t System_ESPNow::ownCostWithoutUs() {
  return (frugal_iot.messages->activeUplink() == uplink) ? SYSTEM_ROUTE_NONE : frugal_iot.messages->ownCost();
}

/* Search only when there is no relay, and one could do better than what we have: anything with no
 * route, but not MQTT. A node with nodes below it and a route searches only every
 * SYSTEM_ESPNOW_RESEARCH_MS, as a search hops the channel under them (unless its station is connected,
 * when it probes only its own channel). It used never to, so a relay that had fallen back to LoRa
 * stayed there after an ESP-NOW route costing 3 came back (hardware check 4, 2026-12-07).
 */
/* The startup wait gives MQTT the chance to come up first, so a node with WiFi does not take a relay
 * it is about to drop. Not after a deep-sleep wake on a node whose last uplink was ESP-NOW: MQTT was
 * not its way up, and a Power_Deep leaf is only awake for wake_ms - 20 s on the test leaf, the same
 * as the wait - so a leaf that lost its relay could never search again (found on hardware 2026-12-07,
 * after the relay rebooted). */
bool System_ESPNow::wantSearch() {
  const uint8_t c = ownCostWithoutUs();
  const bool settled = (millis() >= SYSTEM_ESPNOW_STARTUP_MS) || (System_Power::wokeFromDeepSleep() && rtcUsedESPNow);
  return !relayValid && settled
    && (c > routeCost(SYSTEM_COST_ESPNOW, SYSTEM_COST_MQTT))
    && ((c >= SYSTEM_ROUTE_NONE) || children.empty() || ((millis() - lastSearchAt) >= SYSTEM_ESPNOW_RESEARCH_MS));
}

/* Found on hardware, 2026-12-06: a gateway booted before its MQTT was up, had no route, and took a
 * node with no route as its relay (allowed - the LCD case). MQTT came up and it moved to that, but
 * kept the relay - and so stayed a node below it, whose probes it would never answer. So once
 * System_Messages has moved to something cheaper than the relay, the relay goes. Not before: until
 * then hysteresis (SYSTEM_UPLINK_SWITCH_MS) may still be holding on to it.
 */
void System_ESPNow::dropRelayIfNotNeeded() {
  if (relayValid && (frugal_iot.messages->activeUplink() != uplink)
      && (frugal_iot.messages->ownCost() < uplink->cost())) {
    Serial.print(F("ESP-NOW: relay ")); Serial.print(relay, HEX);
    Serial.print(F(" no longer needed - up through ")); Serial.print(frugal_iot.messages->activeUplink()->uplinkName());
    Serial.print(F(" cost ")); Serial.println(frugal_iot.messages->ownCost());
    relayValid = false;
    relayCost = SYSTEM_ROUTE_NONE;
    dropPeerUnlessKnown(relay);
  }
}

void System_ESPNow::searchLoop(const unsigned long now) {
  if (!searching) {
    if (wantSearch() && millisReached(nextSearchAt) && !radioBusy()) {
      heard.clear();
      searchStaConnected = frugal_iot.wifi->connected();
      homeChannel = currentChannel();
      // With the station connected the radio has to stay on its router's channel
      searchChannel = searchStaConnected ? homeChannel : 1;
      searchLast = searchStaConnected ? homeChannel : 13;
      searching = true;
      lastSearchAt = now;
      Serial.print(F("ESP-NOW: searching for a relay, channels ")); Serial.print(searchChannel);
      Serial.print(F("-")); Serial.println(searchLast);
      probeOn(searchChannel, now);
    }
  } else if ((now - windowStart) >= (searchStaConnected ? SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS : SYSTEM_ESPNOW_PROBE_WINDOW_MS)) {
    if (searchChannel < searchLast) {
      probeOn(++searchChannel, now);
    } else {
      finishSearch(now);
    }
  }
}

void System_ESPNow::probeOn(const uint8_t channel, const unsigned long now) {
  if (!searchStaConnected) {
    esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  }
  System_Advert probe;
  probe.kind = ADVERT_PROBE;
  probe.projectHash = advertOwnProjectHash();
  const std::vector<uint8_t> bytes = advertEncode(probe);
  sendTo(broadcastAddress, bytes.data(), bytes.size()); // Not acked; a lost one just finds nothing
#ifdef SYSTEM_WIFI_LR_WANT
  // Again at LR, for a relay only reachable that way - after the ordinary one, see ADVERT_PROBE
  broadcastLR = setPeerRate(broadcastAddress, true);
  if (broadcastLR) {
    sendTo(broadcastAddress, bytes.data(), bytes.size());
    setPeerRate(broadcastAddress, false);
    broadcastLR = false;
  }
#endif
  windowStart = now;
}

void System_ESPNow::finishSearch(const unsigned long now) {
  searching = false;
  searchEndedAt = millis();
  // A node below us that goes up through us does not answer (handleAdvert); one that has another way
  // up does, at a cost that only beats ours if it really is the better way
  const int best = advertChooseRelay(heard, advertOwnProjectHash(), ownCostWithoutUs());
  if (best >= 0) {
    const System_AdvertHeard& h = heard[best];
    relay = h.address;
    relayCost = h.advert.cost;
    relayHops = h.advert.hops;
    relayChannel = h.advert.channel ? h.advert.channel : h.channel; // Its own word, over where it was heard
    if (!searchStaConnected && relayChannel) {
      esp_wifi_set_channel(relayChannel, WIFI_SECOND_CHAN_NONE);
    }
    ensurePeer(relay);
    relayValid = true;
    fails = 0;
    searchBackoff = SYSTEM_ESPNOW_SEARCH_MS;
    Serial.print(F("ESP-NOW: relay ")); Serial.print(relay, HEX); Serial.print(F(" cost ")); Serial.print(relayCost);
    Serial.print(F(" rssi ")); Serial.print(h.rssi); Serial.print(F(" channel ")); Serial.print(relayChannel);
    Serial.print(F(" (of ")); Serial.print(heard.size()); Serial.println(F(" answers)"));
    frugal_iot.messages->reQueueSubscriptions(); // Rule 26: a new relay holds none of them
  } else {
    if (!searchStaConnected) {
      esp_wifi_set_channel(homeChannel, WIFI_SECOND_CHAN_NONE);
    }
    Serial.print(F("ESP-NOW: no relay found (")); Serial.print(heard.size());
    Serial.print(F(" answers), next search in ")); Serial.print(searchBackoff / 1000); Serial.println(F("s"));
    nextSearchAt = now + searchBackoff;
    searchBackoff = min(searchBackoff * 2, (unsigned long)SYSTEM_ESPNOW_SEARCH_MAX_MS);
  }
  heard.clear();
}

#endif // SYSTEM_ESPNOW_WANT
