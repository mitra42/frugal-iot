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
    };
    std::vector<Child> children;
    Child* childAt(uint64_t address);     // nullptr if not one

    // == Sending - main task only. False if no ack (or not started), so the caller retries later.
    bool sendTo(uint64_t address, const uint8_t* data, size_t len);
    bool sendFrame(uint64_t address, const String& topicPath, const String& payload, bool retain, int qos);
    bool radioBusy(); // WiFi is scanning, connecting or paused: sends would fail, so do not count them
    void relayFailed(); // A send to the relay got no ack
    System_Advert ownAdvert(System_Advert_Kind kind); // What this node tells others about itself
    /* The nodeid of the ESP32 with this STA MAC: "esp32-" and its last three bytes, last first - as
     * System_Frugal makes its own from the efuse MAC, which is the STA MAC. */
    static String nodeidOf(uint64_t address);

    // From the receive callback (WiFi task) - public only so the callback can reach it
    void received(const esp_now_recv_info_t* info, const uint8_t* data, int len);

  protected:
    bool started = false;
    size_t maxLen = ESP_NOW_MAX_DATA_LEN; // 250, or 1470 once v2 is confirmed
    bool start();                         // esp_now_init and friends; false if WiFi is not up yet
    bool ensurePeer(uint64_t address);
    void dropPeerUnlessKnown(uint64_t address); // After answering a stranger's probe
    bool heardFromChild(uint64_t address);  // Note it's live; false if new and there is no room for it
    void expireChildren(unsigned long now);
    void refuse(uint64_t address);        // Tell a node we are not its relay
    void dropChildren();                  // Relaying switched off: tell and forget every node below

    // == Received, waiting for loop()
    struct Rx { uint64_t from; int8_t rssi; uint8_t channel; std::vector<uint8_t> data; };
    std::mutex rxLock;
    std::list<Rx> rx;
    void handle(const Rx& r);             // Main task
    void handleAdvert(const Rx& r, const System_Advert& a);

    // == Searching for a relay
    bool searching = false;
    bool searchStaConnected = false;      // Station was connected when the search began: one channel only
    uint8_t searchChannel = 0;
    uint8_t searchLast = 0;
    uint8_t homeChannel = 0;              // To go back to if nothing is found
    unsigned long windowStart = 0;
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
    struct PendingAnswer { uint64_t to; unsigned long due; };
    std::list<PendingAnswer> answers;
    void answersLoop(unsigned long now);
};

#endif // SYSTEM_ESPNOW_WANT
#endif // SYSTEM_ESPNOW_H
