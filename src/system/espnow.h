/* Frugal-IoT - ESP-NOW: an uplink through a nearby relay, and a router for the nodes below this one
 *
 * See docs/NETWORK_ROUTING_PHASE1_PLAN.md ("How it works") and docs/MESSAGE_ROUTING.md.
 *
 * Structure, as System_LoraMesher: System_ESPNow is the link module, the one object in the system
 * group. It owns the radio side - init, receive, send - and HAS an uplink (its way to the broker
 * through a relay) and a router (serving the nodes for which it is the relay).
 *
 * Finding a relay: with none, the node broadcasts a probe on each channel in turn and listens for
 * SYSTEM_ESPNOW_PROBE_WINDOW_MS. Relays that will take it answer after a random wait; it picks the
 * best of every answer (advertChooseRelay), moves to that relay's channel if its station is not
 * connected, and sends its subscriptions again. It drops the relay after SYSTEM_ESPNOW_FAILS sends
 * in a row get no ack, and searches again - and also once it has a cheaper way up without it, so it
 * stops being a node below that relay, which could then never pick it (see dropRelayIfNotNeeded).
 *
 * Threads: ESP-NOW's receive callback runs in the WiFi task. It only copies the frame into rx; all
 * the work - decoding, the router, answering probes - is done from loop(), on the main task. That
 * keeps the WiFi task free to deliver the send callback that sendTo() waits for, which it could not
 * do if it were waiting for a lock the main task holds while sending.
 *
 * 802.11 LR (SYSTEM_WIFI_LR_WANT, off by default - docs/NETWORK_ROUTING_PHASE2_PLAN.md): the station
 * gets LR in its protocol bitmap, which costs nothing - an LR station still hears and sends ordinary
 * rates, and still joins a router - but an LR frame reaches only a receiver with LR on. So frames go
 * at SYSTEM_ESPNOW_LR_RATE only to a peer known to have it: heard at an LR rate, or advertising
 * SYSTEM_ADVERT_FLAG_LR. Probes go out twice, ordinary rate first and then LR, so a near node without
 * LR hears one and a far node with LR the other. Measured on two Heltec V3s it reached roughly a
 * quarter to a half further than 1 Mbps, and lossily over that extra distance - hence off by default.
 *
 * ESP32 only, and only with SYSTEM_ESPNOW_WANT, as it costs about 10k of flash.
 */
#ifndef SYSTEM_ESPNOW_H
#define SYSTEM_ESPNOW_H

#include "_settings.h"
#ifdef SYSTEM_ESPNOW_WANT
#ifndef ESP32
  #error "SYSTEM_ESPNOW_WANT is ESP32 only"
#endif

#include <list>
#include <mutex>
#include <vector>
#include <esp_now.h>
#include "system/base.h"
#include "system/router.h"
#include "system/uplink.h"
#include "system/advert.h"

#ifndef SYSTEM_ESPNOW_PROBE_WINDOW_MS
  #define SYSTEM_ESPNOW_PROBE_WINDOW_MS 200   // Listening for answers on each channel
#endif
#ifndef SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS
  #define SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS 2000 // ... when only one is searched (station connected): cheap, and a gateway busy publishing can be slow to answer
#endif
#ifndef SYSTEM_ESPNOW_ANSWER_JITTER_MS
  #define SYSTEM_ESPNOW_ANSWER_JITTER_MS 50   // A relay waits up to this long before answering a probe
#endif
#ifndef SYSTEM_ESPNOW_FAILS
  #define SYSTEM_ESPNOW_FAILS 5               // Sends in a row with no ack before the relay is dropped
#endif
#ifndef SYSTEM_ESPNOW_FAIL_MS
  #define SYSTEM_ESPNOW_FAIL_MS 3000          // ... and over at least this long, so a burst of queued sends is not enough
#endif
#ifndef SYSTEM_ESPNOW_CHILDREN_MAX
  #define SYSTEM_ESPNOW_CHILDREN_MAX 10       // Nodes below - under ESP-NOW's 20 peers, leaving room
#endif
#ifndef SYSTEM_ESPNOW_SEARCH_MS
  #define SYSTEM_ESPNOW_SEARCH_MS 30000       // After a search finds nothing, wait this long - doubling each time
#endif
#ifndef SYSTEM_ESPNOW_SEARCH_MAX_MS
  #define SYSTEM_ESPNOW_SEARCH_MAX_MS 900000  // ... up to this
#endif
#ifndef SYSTEM_ESPNOW_RESEARCH_MS
  #define SYSTEM_ESPNOW_RESEARCH_MS 600000    // A relay with nodes below and a dearer route looks for a cheaper relay this often
#endif
#ifndef SYSTEM_ESPNOW_STARTUP_MS
  #define SYSTEM_ESPNOW_STARTUP_MS 20000      // No search this soon after boot - MQTT may be about to come up
#endif
#ifndef SYSTEM_ESPNOW_CHILD_TIMEOUT_MS
  #define SYSTEM_ESPNOW_CHILD_TIMEOUT_MS 1800000 // A node below heard nothing from this long is forgotten (rule 28)
#endif
#ifndef SYSTEM_ESPNOW_CHILD_RETRY_MS
  #define SYSTEM_ESPNOW_CHILD_RETRY_MS 10000  // After a failed send to a node below, wait this long - or until it is heard from
#endif
#ifndef SYSTEM_ESPNOW_SEND_TIMEOUT_MS
  #define SYSTEM_ESPNOW_SEND_TIMEOUT_MS 50    // Waiting for the send callback (ack, or retries used up)
#endif
#ifndef SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS
  #define SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS 150 // The same, to a peer at LR: a full frame at 500K took 30ms, a failure (retries at LR) up to 88ms
#endif
#ifndef SYSTEM_ESPNOW_LR_RATE
  #define SYSTEM_ESPNOW_LR_RATE WIFI_PHY_RATE_LORA_500K // 250K went no further in the range walk, at twice the airtime
#endif
#ifndef SYSTEM_ESPNOW_LR_DOUBT_MS
  #define SYSTEM_ESPNOW_LR_DOUBT_MS 100       // After an ordinary-rate probe from an LR peer, how long its LR copy has to arrive
#endif
#ifndef SYSTEM_ESPNOW_LR_PEERS_MAX
  #define SYSTEM_ESPNOW_LR_PEERS_MAX 20       // Peers remembered as having LR; the oldest is forgotten
#endif
/* rx_ctrl->rate of a frame received at an LR rate. Measured on an ESP32-S3 and an ESP32-C3
 * (2026-12-08); not checked on an ESP32 or S2. Not the WIFI_PHY_RATE_LORA_* values, which are 0x29/0x2A */
#define SYSTEM_ESPNOW_RX_RATE_LR_250K 0x19
#define SYSTEM_ESPNOW_RX_RATE_LR_500K 0x1A
#ifndef SYSTEM_ESPNOW_LINK_SENDS
  #define SYSTEM_ESPNOW_LINK_SENDS 10         // Sends to the relay that relayAcks counts over (at most 16)
#endif
#ifndef SYSTEM_ESPNOW_RX_MAX
  #define SYSTEM_ESPNOW_RX_MAX 16             // Frames received but not yet handled; the oldest go first
#endif

class System_ESPNow;

// The router half: what a relay does for the nodes below it. Sends down over ESP-NOW.
class System_Router_ESPNow : public System_Router {
  public:
    System_Router_ESPNow(System_ESPNow* link);
  protected:
    System_ESPNow* link;
    bool sendDown(Node* node, const String& topicPath, const String& payload) override;
};

// The uplink half: this node's way to the broker through a relay - see system/uplink.h
class System_Uplink_ESPNow : public System_Uplink {
  public:
    System_Uplink_ESPNow(System_ESPNow* link) : link(link) { }
    bool connected() override;
    bool publish(const String& topicPath, const String& payload, bool retain, int qos) override;
    bool subscribe(const String& topicPath) override;
    uint8_t cost() override; // SYSTEM_COST_ESPNOW + the relay's own cost, from its answer or "route"
    const char* uplinkName() override { return "ESP-NOW"; }
    uint8_t hops() override;  // The relay's own hops + 1
    String parent() override; // The relay's nodeid, worked out from its MAC - see nodeidOf()
  protected:
    System_ESPNow* link;
};

class System_ESPNow : public System_Base {
  public:
    System_ESPNow();
    System_Router_ESPNow* router;
    System_Uplink_ESPNow* uplink; // Registered with System_Messages by System_Frugal
    void setup() override;
    void loop() override;
    void dispatch(System_Message& msg) override;
    bool okToSleep(unsigned long ms, uint16_t how) override;
    void statusLines(Print* out, bool full) override;

    // == The relay this node goes up through. Main task.
    bool relayValid = false;
    uint64_t relay = 0;                   // Its STA MAC
    uint8_t relayCost = SYSTEM_ROUTE_NONE; // Its own cost to the broker
    uint8_t relayHops = 0;                // Its own hops to the broker - for display
    uint8_t relayChannel = 0;
    uint8_t fails = 0;                    // Sends to it in a row with no ack
    unsigned long firstFailAt = 0;        // When that run began
    // How the link to it is doing, for a display (Control_Oled_Network). Reset when the relay changes.
    uint16_t relayAcks = 0;               // The last relaySends sends to it, newest in bit 0, 1 = acked
    uint8_t relaySends = 0;               // How many of those bits count, up to SYSTEM_ESPNOW_LINK_SENDS
    uint64_t relayStatsOf = 0;            // The relay these are for
    int8_t relayRssi = 0;                 // The last frame heard from it
    bool relayHeardLR = false;            // ... came at an LR rate
    unsigned long relayHeardAt = 0;       // ... at millis(); 0 = never
    /* Answer probes and take nodes below? espnow/relay sets it, persisted; unset, it is on under
     * Power_Loop only - the other modes pause or stop WiFi, and a relay would miss its nodes' frames
     * (decision 3). Read each time, as configure_power() comes after this is constructed. */
    int8_t relaySetting = -1;             // -1 not set, 0 off, 1 on
    bool relaying();
    bool wasRelaying = false;             // relaying() at the last loop() - to notice it going off

    /* == The nodes below, as heard from. Main task. Separate from the router's own records, which are
     * kept for life (router.h): this is who is live, for capacity, sleep, and peer slots. */
    struct Child {
      uint64_t address;
      unsigned long lastHeard;
      bool unreachable = false;           // The last send to it got no ack - asleep, or gone
      unsigned long failedAt = 0;
      int8_t rssi = 0;                    // Of the last frame heard from it - for display
    };
    std::vector<Child> children;
    Child* childAt(uint64_t address);     // nullptr if not one

    // == Sending - main task only. False if no ack (or not started), so the caller retries later.
    bool sendTo(uint64_t address, const uint8_t* data, size_t len);
    bool sendFrame(uint64_t address, const String& topicPath, const String& payload, bool retain, int qos);
    bool radioBusy(); // WiFi is scanning, connecting or paused: sends would fail, so do not count them
    bool isLR(uint64_t address);          // Send to it at LR? Always false without SYSTEM_WIFI_LR_WANT
    void relayFailed(); // A send to the relay got no ack
    System_Advert ownAdvert(System_Advert_Kind kind, uint64_t to = 0); // What this node tells others about itself - `to` already below us counts its own slot as free
    /* The nodeid of the ESP32 with this STA MAC: "esp32-" and its last three bytes, last first - as
     * System_Frugal makes its own from the efuse MAC, which is the STA MAC. */
    static String nodeidOf(uint64_t address);

    // From the receive callback (WiFi task) - public only so the callback can reach it
    void received(const esp_now_recv_info_t* info, const uint8_t* data, int len);

  protected:
    bool started = false;
    void relayStatsCheck();               // Reset relayAcks and the rest if the relay has changed
    bool protocolSet = false;             // The station bitmap is as built - see setStationProtocol()
    unsigned long protocolTriedAt = 0;
    void setStationProtocol();            // LR in or out of the station bitmap, as built
    size_t maxLen = ESP_NOW_MAX_DATA_LEN; // 250, or 1470 once v2 is confirmed
    bool start();                         // esp_now_init and friends; false if WiFi is not up yet
    bool ensurePeer(uint64_t address);
    void dropPeerUnlessKnown(uint64_t address); // After answering a stranger's probe
    bool heardFromChild(uint64_t address);  // Note it's live; false if new and there is no room for it
    void expireChildren(unsigned long now);
    void refuse(uint64_t address);        // Tell a node we are not its relay
    void dropChildren();                  // Relaying switched off: tell and forget every node below

    // == Received, waiting for loop()
    struct Rx { uint64_t from; int8_t rssi; uint8_t channel; uint8_t rate; unsigned long at; std::vector<uint8_t> data; };
    std::mutex rxLock;
    std::list<Rx> rx;
    void handle(const Rx& r);             // Main task
    void handleAdvert(const Rx& r, const System_Advert& a);
#ifdef SYSTEM_WIFI_LR_WANT
    // == Peers with LR. Main task.
    std::vector<uint64_t> lrPeers;        // Known to have LR, oldest first
    bool broadcastLR = false;             // The broadcast peer is set to LR, for the second probe
    struct LRDoubt { uint64_t address; unsigned long since; };
    std::vector<LRDoubt> lrDoubts;        // LR peers heard probing at the ordinary rate, not yet at LR
    void lrDoubtsLoop(unsigned long now); // Unmark those whose LR probe did not follow
    void markLR(uint64_t address, bool lr); // Add or remove it, and set its rate if it is a peer
    bool setPeerRate(uint64_t address, bool lr);
    static bool rateIsLR(uint8_t rxRate);
#endif

    // == Searching for a relay
    bool searching = false;
    bool searchStaConnected = false;      // Station was connected when the search began: one channel only
    uint8_t searchChannel = 0;
    uint8_t searchLast = 0;
    uint8_t homeChannel = 0;              // To go back to if nothing is found
    unsigned long windowStart = 0;
    unsigned long searchEndedAt = 0;      // For reporting an answer that came too late
    unsigned long nextSearchAt = 0;       // 0 = now
    unsigned long lastSearchAt = 0;       // millis() the last search began - see wantSearch
    unsigned long searchBackoff = SYSTEM_ESPNOW_SEARCH_MS;
    std::vector<System_AdvertHeard> heard;
    uint8_t ownCostWithoutUs();           // This node's cost if not through ESP-NOW
    bool wantSearch();
    void searchLoop(unsigned long now);
    void probeOn(uint8_t channel, unsigned long now);
    void finishSearch(unsigned long now);
    void dropRelayIfNotNeeded();

    // == Answering others' probes, after a random wait
    struct PendingAnswer { uint64_t to; unsigned long due; unsigned long heardAt; };
    std::list<PendingAnswer> answers;
    void answersLoop(unsigned long now);
};

#endif // SYSTEM_ESPNOW_WANT
#endif // SYSTEM_ESPNOW_H
