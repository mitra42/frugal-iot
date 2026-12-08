// Deep Sleep issues: subscriptions are lost and re-made in setup(). Anything published while asleep is missed unless the broker retains it.
/* Frugal IoT - message class
 *
 * This is a common class used by MQTT and LoraMesher 
 */
#ifndef SYSTEM_MESSAGE_H
#define SYSTEM_MESSAGE_H

#include <Arduino.h>
#include "_settings.h"
//#ifdef ESP8266
  #include <forward_list> // Doesnt seem to be required (and may be problmatic) for ESP32
//#endif
#include <vector>
/* How soon a queued message goes upstream - rule 10 of docs/MESSAGE_ROUTING.md. outgoing is kept in
 * this order, first in first out within each, so a reading is never stuck behind a node's
 * description of itself. Passed to send() by the code sending, which knows - a message itself
 * says nothing of how urgent it is. Defaults to urgent.
 * Before the includes, as system/io.h includes this file and uses it. */
enum System_Priority : uint8_t {
  PRIORITY_URGENT = 0,     // Readings, wired set/s, subscriptions, route/uplink/cost/hops - the default.
                           // Also everything relayed up from a node below, which cannot be told apart
  PRIORITY_NORMAL = 1,     // Echoes of a set/ received while running (maybeEcho)
  PRIORITY_BACKGROUND = 2, // Descriptions (discovery), the project broadcast, and echoes at startup (MsgFromFS)
};

#include "system/base.h"
#include "system/io.h"
#include "system/uplink.h" // SYSTEM_ROUTE_NONE
#ifdef ESP32
  #include <mutex>
#endif

#ifndef SYSTEM_UPLINK_SWITCH_MS
  #define SYSTEM_UPLINK_SWITCH_MS 30000 // chooseUplink(): how long a cheaper uplink must stay cheaper before switching to it
#endif
#ifndef SYSTEM_UPLINK_HOLDDOWN_MS
  #define SYSTEM_UPLINK_HOLDDOWN_MS 5000 // chooseUplink(): after losing a route, how long before accepting a costlier one
#endif

#define MsgIsSubscription 0x01
#define MsgFromFS 0x02
#define MsgIsSet 0x04
#define MsgIsThisNode 0x08
#define MsgFromCaptive 0x10
#define MsgFromMQTT 0x20
#define MsgFromSerial 0x1000      // A line from System_SerialConfig - see serialconfig.h
#ifdef SYSTEM_LORAMESHER_WANT
  #define MsgFromLoRaMesher 0x40
#endif
#ifdef SYSTEM_ESPNOW_WANT
  #define MsgFromESPNow 0x400
#endif
#define MsgIsLoopback 0x80        // Outgoing message, but looped back in case any wired topics listening
#ifdef SYSTEM_MDNS_WANT
  #define MsgFromMDNS 0x100
  #define MsgMdnsDelivered 0x200 // Outgoing: mDNS peer delivery (publishToPeer, or notifyPeersOfSubscription)
                                 // has already succeeded for the current payload - set in attemptMdns(),
                                 // cleared in sendRemote() when the payload changes. Until it's set,
                                 // attemptMdns() keeps retrying every loop() (independent of whether
                                 // MQTT/LoRaMesher have accepted the message yet).
#endif

class System_Messages; // to allow forward reference
class System_Uplink;   // system/uplink.h
struct System_RouterNode; // system/router.h

// Types of messages ... fromFS; fromLoRa; fromMQTT;


class System_Message { // Only used for outgoing queued messages
  public:
    const String topicPath;
    String payload;    // Retained payload
    System_Message(const String& topicPath, const String& payload, const bool retain, const int qos, const uint16_t flags);
    System_Message(const String& topicPath); // For subscriptions
    //~System_Message();
    // Only currently relevant/accurate on incoming
    bool isThisNode(); // True if message topic matches the 'org/project/node/'
    String topicTwig();  // Return e.g. temperature or temperature/max
    void parse(); // Preload local variables
    String module();
    String leaf();
    bool isSet();
    bool isSubscription();
    bool isFromCaptive();
    bool isFromSerial();
    bool isFromFS();
    bool isLoopback(); // Sent by this node (its own, or relayed up from a node below), looped back
    void maybeWriteToFS(bool appendValue = false);
    void maybeEcho(bool isValue = false); // isValue: an IO's own value - echo <module>/<io>, not .../value
    String valueLeaf(); // leaf() without a trailing /value - see message.cpp
    void maybeWriteToFSandEcho(bool appendValue = false);
    // Only relevant/accurate on outgoing. Public so the tests in test/ can check them.
    const bool retain;
    const int qos;
    System_Priority priority = PRIORITY_URGENT; // Where it sits in outgoing - set by sendRemote()
    // Incoming only: the node below this one that the message was relayed up from, or nullptr if it
    // did not come from one (the broker, this node's own modules, the portal...). A router uses it
    // not to send a message back down to where it came from - see System_Router::dispatch.
    System_RouterNode* fromNode = nullptr;
  protected:
    friend class System_Messages;
    bool send();
    void dispatch();
    #ifdef SYSTEM_MDNS_WANT
      // Attempt mDNS peer delivery for this message: notifyPeersOfSubscription for a
      // subscription message, or publishToPeer for a data
      // message's current payload. Retries every loop() until it succeeds
      // (MsgMdnsDelivered), independently of MQTT/LoRaMesher - called from
      // sendOutgoingQueued() for every queued message, each tick, regardless of
      // queue position. Purely a side channel: its result does not affect whether
      // the active uplink considers this message sent.
      void attemptMdns();
    #endif
  private:
      // Access through functions
      uint16_t flags_;
      String twig_;
      String module_;
      String leaf_;
};

class System_Messages : public System_Base {
  public:
    String topicPrefix;  // Also used by OTA
    System_Messages();
    void subscribe(const String topicPath);
    // This will be re-overloaded as send, but keeping separate as deal with some mem leaks
    void send(const String topicPath, const String payload, bool retain, uint8_t qos, System_Priority priority = PRIORITY_URGENT); // send and loopback
    // The same, for a router relaying up a message from a node below: the loopback remembers the node
    void send(const String topicPath, const String payload, bool retain, uint8_t qos, System_RouterNode* fromNode);
    String path(const char* id, const char* const leaf, const char* const leafparm);
    String setPath(char const * const topicTwig);
    String path(const char* id, const char* const leaf);
    String path(const char* id, const String& leaf);
    String path(char const * const topicTwig);
    String path(const String topicTwig); 
    //String twig(const String &topicPath); // unused
    bool reSubscribeAll(); // Called by MQTT after reconnection
    void reQueueSubscriptions(); // Called by LoRaMesher when its gateway may have lost our subscriptions
    // How many messages are waiting to go upstream, queued or in flight. Discovery uses this as
    // backpressure (System_Group::discover()), MQTT to stay awake until they have gone. std::list::size()
    // is O(1), so this is cheap enough to call in a loop.
    size_t outgoingCount() const { return outgoing.size() + inFlight.size(); }
    void queueIncoming(const String &topicPath, const String &payload, uint16_t flags); // Called by MQTT and LoRaMesher
    void queueFromCaptive(const String &twig, const String &payload);
    void queueFromSerial(const String &twig, const String &payload);
    void queueLoopback(const String &topicPath, const String &payload, System_RouterNode* fromNode = nullptr);
    void sendRemote(const String topicPath, const String payload, bool retain, uint8_t qos, uint16_t flags, System_Priority priority = PRIORITY_URGENT); // Only remote send, no loopback
    #ifdef SYSTEM_MDNS_WANT
      // Send HTTP subscribe POSTs to a newly-discovered mDNS peer for every
      // locally-registered subscription whose topic path starts with that peer's prefix.
      void subscribeViaMdns(const String& peerNodeId, IPAddress ip, uint16_t port);
    #endif
    // Public so the tests in test/ can see what a module published: with no broker connected
    // nothing leaves this queue, and sendRemote() keeps only the latest payload per topic.
    std::list<System_Message> outgoing;
    /* What an uplink has taken (SEND_IN_FLIGHT) but not yet confirmed - docs/UPLINK_ASYNC_PLAN.md.
     * Confirmed: gone. Failed, timed out, or its uplink no longer active or connected: back to the
     * front of its priority in outgoing, unless a newer value of the topic is queued, which wins.
     * Not coalesced: it is already on the wire. Public so the tests can see it. */
    struct InFlight {
      System_Message message;
      System_Uplink* uplink;
      uint32_t id;           // The uplink's, from send()
      unsigned long sentAt;  // millis()
    };
    std::list<InFlight> inFlight;
    // An uplink reports on a message it returned SEND_IN_FLIGHT for. Any task: it is only noted here,
    // and loop() applies it. One for a message no longer in flight (put back meanwhile) is ignored.
    void confirmed(System_Uplink* uplink, uint32_t id, bool ok);
    // Put back what has timed out, or whose uplink is no longer active or connected. From loop() with
    // millis(); public, with "now" as a parameter, so the tests can step time.
    void checkInFlight(unsigned long now);
    // Ways towards the broker, in the order added - see system/uplink.h. Public so the tests can add a fake.
    std::vector<System_Uplink*> uplinks;
    void addUplink(System_Uplink* uplink);
    /* Choose the active uplink - rule 1 of docs/MESSAGE_ROUTING.md, and "Uplink choice" in
     * docs/NETWORK_ROUTING_PHASE1_PLAN.md. Called from loop() with millis(); public, with "now" as a
     * parameter, so the tests can step time instead of waiting.
     */
    void chooseUplink(unsigned long now);
    System_Uplink* activeUplink() { return active; } // As chosen at the last chooseUplink(), or nullptr
    uint8_t ownCost(); // This node's cost to the broker - what it tells nodes below it. SYSTEM_ROUTE_NONE if none
    uint8_t ownHops(); // Links from this node to the broker through the active uplink - 0 if none
    // The active uplink and what is at its other end, e.g. "ESP-NOW esp32-e04075" - or "none"
    String ownUplink();
    /* Publish frugal_iot/uplink, frugal_iot/cost and frugal_iot/hops, retained, when any of them
     * changes - from loop(), after chooseUplink(). Only once there is an uplink to send them on: before
     * that there is no-one to tell, and the first real value replaces a queued one anyway.
     * Public, with no lock of its own, so the tests can call it. */
    void publishRoute();
  protected:
    String routePublished; // uplink, cost and hops as last published by publishRoute(), joined
    friend class System_Message;
    // == Uplink choice - see chooseUplink()
    System_Uplink* active = nullptr;
    System_Uplink* candidate = nullptr;  // Cheaper than active, waiting out SYSTEM_UPLINK_SWITCH_MS
    unsigned long candidateSince = 0;
    uint8_t lastCost = SYSTEM_ROUTE_NONE; // active's cost at the last choice, to notice a route lost
    uint8_t lostCost = SYSTEM_ROUTE_NONE; // the cost of the route lost, during a hold-down
    unsigned long routeLostAt = 0;
    bool holdingDown = false;
    std::list<System_Message> incoming;
    std::forward_list<System_Message> subscriptions;
    #ifdef ESP32
      // Guards outgoing, inFlight, confirmations, incoming and subscriptions: LoRaMesher's App_LoRa_Recv task calls in here too.
      // Recursive because loop() dispatches to modules that send() again. ESP8266 has only one task.
      std::recursive_mutex listsLock;
    #endif
    void sendOutgoingQueued();
    /* Non-urgent messages take turns with urgent ones, so a node whose readings change faster than
     * its uplink can carry them (LoRa: one message every ~13 s) still gets its descriptions out.
     * Armed when a non-urgent message is first waiting, with the number of urgent ones queued then;
     * each urgent one sent counts it down, and at 0 the next is non-urgent, which re-arms it with
     * the urgent ones queued at that moment. Disarmed when none is left. So a non-urgent message waits
     * behind at most the urgent ones queued before it, which coalescing bounds to one per topic.
     * One noisy reading alternates with the descriptions. No clock, so the same on every link. */
    bool countdownArmed = false;
    uint16_t urgentBeforeNext = 0;
    std::list<System_Message>::iterator insertAt(System_Priority priority); // After the last of its priority or more urgent
    std::list<System_Message>::iterator insertFrontAt(System_Priority priority); // Before the first of its priority or less urgent
    // A queued message a new one on this topic would replace, or outgoing.end() - see sendRemote()
    std::list<System_Message>::iterator findQueued(const String& topicPath, const String& payload);
    void delivered(System_Message& m); // Sent: a subscription is kept, to send again on a new uplink
    void putBack(System_Message& m);   // Not delivered after all: back in outgoing, unless superseded
    struct Confirmation { System_Uplink* uplink; uint32_t id; bool ok; };
    std::vector<Confirmation> confirmations; // From confirmed(), applied by applyConfirmations()
    void applyConfirmations();
    void dispatchIncomingQueued();
    void setup();
    void loop();
  private:
    void buildTopicPrefix();
};


#endif