/* Frugal-IoT test helpers - shared by every suite in test/
 *
 * A suite is one node: it builds a System_Frugal with whatever modules it is testing, and then
 * talks to it only through messages - feeding them in with inject() as MQTT would, and reading
 * what came out of System_Messages::outgoing. No broker is connected, so nothing ever leaves that
 * queue, and sendRemote() keeps only the latest payload for each topic.
 *
 * Readings come from Sensor_Fake, whose value the test sets. Nothing here touches real hardware.
 */
#ifndef FRUGAL_TEST_H
#define FRUGAL_TEST_H

#include <Arduino.h>
#include <LittleFS.h>
#include <unity.h>
#include "Frugal-IoT.h"

// A float sensor whose next reading is whatever the test says, NAN for "no reading"
class Sensor_Fake : public Sensor_Float {
  public:
    float next = NAN;
    Sensor_Fake(const char* const id, const char* const name)
    : Sensor_Float(id, name, 1, -100, 100, "black", true) { }
    // What periodically() does each cycle, on demand
    void read() { readValidateConvertSet(); }
    // What fullAdvertise() reaches through the group, on demand
    void describe() { discover(); }
  protected:
    float readFloat() override { return next; }
};

// Every suite starts from an empty filesystem, so nothing persisted by an earlier run leaks in
inline void frugalTestFormat() {
  #ifdef ESP32
    LittleFS.begin(true);
  #else
    LittleFS.begin();
  #endif
  LittleFS.format();
  LittleFS.end();
}

// Everything that comes before a suite adds its modules. Power_Loop with an hour's cycle, so
// periodically() runs once on the first loop() and the tests then drive reads themselves.
// MQTT is configured because messages need an mqtt to ask whether it is connected; it never is.
inline void frugalTestPreSetup() {
  frugalTestFormat();
  frugal_iot.configure_power(Power_Loop, 3600000, 3600000);
  frugal_iot.pre_setup();
  frugal_iot.configure_mqtt("mqtt.invalid", "test", "test");
}

// Run the node for a few passes, so queued messages are dispatched and whatever they cause is
// dispatched in turn - a wired chain takes one pass per hop
inline void pump(uint8_t passes = 10) {
  for (uint8_t i = 0; i < passes; i++) {
    frugal_iot.loop();
  }
}

// Forget everything published so far, so a test can ask whether something was published at all
inline void clearOutgoing() {
  frugal_iot.messages->outgoing.clear();
  frugal_iot.messages->inFlight.clear();
}

// The latest message published on this node's twig, e.g. "sht/temperature", or nullptr
inline const System_Message* published(const String& twig) {
  const String topicPath = frugal_iot.messages->path(twig);
  const System_Message* found = nullptr;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (!m.isSubscription() && (m.topicPath == topicPath)) {
      found = &m;
    }
  }
  return found;
}

// Its payload, or "<none>" - readable in a failed TEST_ASSERT_EQUAL_STRING
inline String latest(const String& twig) {
  const System_Message* m = published(twig);
  return m ? m->payload : String("<none>");
}

// Was a subscription to this full topic path sent upstream?
inline bool subscribed(const String& topicPath) {
  bool found = false;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (m.isSubscription() && (m.topicPath == topicPath)) {
      found = true;
    }
  }
  return found;
}

// A message arriving from the broker for this node, e.g. inject("set/sht/temperature/max", "40")
inline void inject(const String& twig, const String& payload) {
  frugal_iot.messages->queueIncoming(frugal_iot.messages->path(twig), payload, MsgFromMQTT);
}
// A message arriving from the broker on any topic, e.g. another node's reading
inline void injectPath(const String& topicPath, const String& payload) {
  frugal_iot.messages->queueIncoming(topicPath, payload, MsgFromMQTT);
}

// Is this module's setting on the filesystem, so it survives a restart?
inline bool persisted(const String& module, const String& leaf) {
  return frugal_iot.fs_LittleFS->exists(frugal_iot.fs_LittleFS->configPath(module, leaf));
}

// The /status page as text
class StringPrint : public Print {
  public:
    String text;
    size_t write(uint8_t c) override { text += (char)c; return 1; }
};
inline String statusText(bool full = false) {
  StringPrint out;
  frugal_iot.statusLines(&out, full);
  return out.text;
}

// The current value of an IO, e.g. statusValue("sht/temperature") - from the status page, so it
// is the value held now, whether or not anything has been published since clearOutgoing()
inline String statusValue(const String& twig) {
  const String text = statusText();
  const String key = String("\n") + twig + " ";
  String value = "<none>";
  const int start = text.indexOf(key);
  if (start >= 0) {
    const int from = start + key.length();
    int to = from;
    while ((to < (int)text.length()) && (text.charAt(to) != ' ') && (text.charAt(to) != '\n') && (text.charAt(to) != '\r')) {
      to++;
    }
    value = text.substring(from, to);
  }
  return value;
}

// A full topic path on another node, e.g. topicOf("esp32-aaaaaa", "sht/temperature")
inline String topicOf(const String& nodeid, const String& twig) {
  return frugal_iot.org + "/" + frugal_iot.project + "/" + nodeid + "/" + twig;
}

// Is a message (not a subscription) on this full topic path waiting to go upstream?
inline bool outgoingHas(const String& topicPath) {
  bool found = false;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (!m.isSubscription() && (m.topicPath == topicPath)) {
      found = true;
    }
  }
  return found;
}

#ifdef ESP32 // System_Router is ESP32 only
#include <vector>
#include "system/router.h"
#include "system/uplink.h"

/* A way to the broker whose connected(), cost(), hops() and parent() the test sets. Add it with
 * frugal_iot.messages->addUplink(); it records what goes through it, and accepts everything.
 * With async set it answers SEND_IN_FLIGHT, as MQTT on ESP32 will, and the test confirms each by
 * the id in System_Messages::inFlight.
 */
class Uplink_Fake : public System_Uplink {
  public:
    bool up = false;
    std::vector<String> sent;          // "topic=payload"
    std::vector<String> subscriptions;
    uint8_t costValue;
    uint8_t hopsValue = 1;
    String parentValue;
    bool async = false;
    uint8_t roomValue = 8; // In flight at once, when async - as SYSTEM_MQTT_INFLIGHT is for MQTT
    unsigned long timeoutMs = SYSTEM_UPLINK_CONFIRM_MS;
    uint32_t lastId = 0;
    Uplink_Fake(const char* name, uint8_t cost) : costValue(cost), name(name) { }
    System_Send send(System_Message& m, uint32_t& id) override {
      System_Send result = System_Uplink::send(m, id); // Records it
      if (async && (result == SEND_DONE)) {
        id = ++lastId;
        result = SEND_IN_FLIGHT;
      }
      return result;
    }
    uint8_t room() override { // What is left of roomValue, less what is in flight on this uplink
      uint8_t n = 0;
      for (System_Messages::InFlight& f : frugal_iot.messages->inFlight) {
        if (f.uplink == this) { n++; }
      }
      return (n < roomValue) ? (roomValue - n) : 0;
    }
    unsigned long confirmTimeoutMs() override { return timeoutMs; }
    // Back to how setup() made it - for the end of a test
    void reset() { async = false; roomValue = 8; timeoutMs = SYSTEM_UPLINK_CONFIRM_MS; }
    bool connected() override { return up; }
    bool publish(const String& topicPath, const String& payload, bool, int) override {
      sent.push_back(topicPath + "=" + payload);
      return true;
    }
    bool subscribe(const String& topicPath) override { subscriptions.push_back(topicPath); return true; }
    uint8_t cost() override { return costValue; }
    const char* uplinkName() override { return name; }
    uint8_t hops() override { return hopsValue; }
    String parent() override { return parentValue; }
    size_t countSent(const String& topicPath, const String& payload) {
      size_t n = 0;
      for (const String& s : sent) {
        if (s == topicPath + "=" + payload) {
          n++;
        }
      }
      return n;
    }
    int indexSent(const String& topicPath, const String& payload) { // First, or -1
      int found = -1;
      for (size_t i = 0; i < sent.size(); i++) {
        if ((found < 0) && (sent[i] == topicPath + "=" + payload)) {
          found = (int)i;
        }
      }
      return found;
    }
    bool hasSent(const String& topicPath, const String& payload) {
      bool found = false;
      for (const String& s : sent) {
        if (s == topicPath + "=" + payload) {
          found = true;
        }
      }
      return found;
    }
  protected:
    const char* name;
};

/* A router whose link is a list: sendDown() records what would have gone down, and fails while
 * accept is false. Frames "from below" are injected by calling subscribeFrom()/upstreamFrom()
 * directly, which is the path a link's receive code takes.
 */
class Router_Fake : public System_Router {
  public:
    struct Sent { uint64_t address; String topicPath; String payload; };
    std::vector<Sent> sent;
    bool accept = true;
    Router_Fake() : System_Router("RouterFake") { }
    // Forget what was sent and what is queued - but not the nodes or their subscriptions
    void reset() { sent.clear(); downstream.clear(); accept = true; }
    size_t queued() { return downstream.size(); }
    size_t count(uint64_t address, const String& topicPath) {
      size_t n = 0;
      for (const Sent& s : sent) {
        if ((s.address == address) && (s.topicPath == topicPath)) {
          n++;
        }
      }
      return n;
    }
    String lastPayload(uint64_t address, const String& topicPath) {
      String payload = "<none>";
      for (const Sent& s : sent) {
        if ((s.address == address) && (s.topicPath == topicPath)) {
          payload = s.payload;
        }
      }
      return payload;
    }
  protected:
    bool sendDown(Node* node, const String& topicPath, const String& payload) override {
      if (accept) {
        sent.push_back({node->address, topicPath, payload});
      }
      return accept;
    }
};

// The link module a router lives in, as System_LoraMesher is for LoRa: in the system group, passing
// dispatch() and loop() on to its router
class Link_Fake : public System_Base {
  public:
    Router_Fake* router;
    Link_Fake() : System_Base("linkfake", "Link Fake"), router(new Router_Fake()) { }
    void dispatch(System_Message& msg) override { System_Base::dispatch(msg); router->dispatch(msg); }
    void loop() override { router->loop(); }
};
#endif // ESP32

// TEST_ASSERT on a String containing another, printing both if it does not
#define TEST_ASSERT_CONTAINS(needle, haystack) \
  TEST_ASSERT_MESSAGE(String(haystack).indexOf(needle) >= 0, (String("expected \"") + (needle) + "\" in:\n" + (haystack)).c_str())

#endif // FRUGAL_TEST_H
