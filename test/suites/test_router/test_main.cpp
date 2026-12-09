/* System_Router, through a fake link - no radio needed.
 *
 *   node A (0xA1) ---+
 *   node B (0xB2) ---+--- Link_Fake / Router_Fake --- this node --- (no broker)
 *   others ...    ---+
 *
 * Frames "from below" are what a link's receive path would hand the router: subscribeFrom() and
 * upstreamFrom(). What the router sends down is recorded by Router_Fake::sendDown(). Nothing is
 * connected upstream, so everything sent up stays in System_Messages::outgoing to be looked at.
 *
 * The router keeps its nodes and subscriptions for its whole life, as on a real gateway, so the
 * tests share them. Each test uses topics of its own, and the addresses that matter for identity
 * are used by one test only - see the list below.
 */
#include <algorithm>
#include "FrugalTest.h"

System_Frugal frugal_iot("test", "test", "Test", "Frugal-IoT test node");
Link_Fake* linkFake; // not "link", which is unistd.h's
Router_Fake* router;
Sensor_Fake* fake;
Uplink_Fake* nearUplink; // as MQTT: cost 1
Uplink_Fake* farUplink;  // as LoRaMesher to a gateway on MQTT: cost 10 + 1

// Addresses on the link, and the node ids they claim
const uint64_t addrA = 0xA1;  // node A, a sensor node - bound in test_no_broker_lcd
const uint64_t addrB = 0xB2;  // node B, an LCD node that shows A's readings
const uint64_t addrC = 0xC3;  // test_wildcard_subscription only
const uint64_t addrD = 0xD4;  // test_identity_binding only
const uint64_t addrE = 0xE5;  // test_cross_node_subscribe only
const uint64_t addrF = 0xF6;  // test_resubscribe_on_discovery only
const uint64_t addrG = 0x67;  // test_forget_node only
const uint64_t addrH = 0x78;  // test_own_nodeid_refused only
const uint64_t addrI = 0x89;  // test_route_told_to_nodes only
const uint64_t addrJ = 0x9A;  // test_node_moves and test_relay_released_on_forget - a relay
const uint64_t addrK = 0xAB;  // test_node_moves only - the relay a node below moves to
const uint64_t addrL = 0xBC;  // test_resubscribe_on_any_message only
const uint64_t addrM = 0xCD;  // test_expire_nodes only - runs last, as it forgets every node
const String nodeA = "esp32-aaaaaa";
const String nodeB = "esp32-bbbbbb";

void setUp() {
  clearOutgoing();
  router->reset();
}
void tearDown() { }

static String discoveryTopic() { return frugal_iot.org + "/" + frugal_iot.project; }

void test_subscribe_goes_upstream_and_broker_message_comes_down() {
  const String sub = topicOf(nodeA, "set/#");
  router->subscribeFrom(addrA, sub);
  TEST_ASSERT_TRUE(subscribed(sub));
  const String t = topicOf(nodeA, "set/led/on");
  injectPath(t, "1");
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrA, t));
  TEST_ASSERT_EQUAL_STRING("1", router->lastPayload(addrA, t).c_str());
  TEST_ASSERT_EQUAL(0, router->count(addrB, t)); // B did not ask
}

void test_wildcard_subscription() {
  router->subscribeFrom(addrC, topicOf("+", "sht/temperature"));
  const String match = topicOf("esp32-cccccc", "sht/temperature");
  const String other = topicOf("esp32-cccccc", "sht/humidity");
  injectPath(match, "21.5");
  injectPath(other, "60");
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrC, match));
  TEST_ASSERT_EQUAL(0, router->count(addrC, other));
}

// The motivating case: an LCD node (B) shows a sensor node's (A's) reading with no broker at all.
// A's reading comes up, is queued for the broker, and the loopback carries it down to B.
void test_no_broker_lcd() {
  const String t = topicOf(nodeA, "sht/humidity");
  router->subscribeFrom(addrB, t);
  router->upstreamFrom(addrA, t, "55", true, 1);
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrB, t));
  TEST_ASSERT_EQUAL_STRING("55", router->lastPayload(addrB, t).c_str());
  TEST_ASSERT_TRUE(outgoingHas(t)); // And waiting for the broker, whenever there is one
  TEST_ASSERT_EQUAL(0, router->count(addrA, t)); // A did not subscribe to its own reading
}

// The same, for a reading of this node's own
void test_local_reading_goes_down() {
  const String t = frugal_iot.messages->path("fake/fake");
  router->subscribeFrom(addrB, t);
  fake->next = 3;
  fake->read();
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrB, t));
  TEST_ASSERT_EQUAL_STRING("3.0", router->lastPayload(addrB, t).c_str()); // Sensor_Fake has 1 decimal place
}

// Never back down to the node it came up from - the loopback, that is. The broker's echo carries no
// node, so it does go down: duplicates are the application's business (docs/NETWORK_ROUTING_PLAN.md)
void test_split_horizon() {
  const String t = topicOf(nodeA, "split/x");
  router->subscribeFrom(addrA, t);
  router->subscribeFrom(addrB, t);
  router->upstreamFrom(addrA, t, "7", false, 0);
  pump();
  TEST_ASSERT_EQUAL(0, router->count(addrA, t));
  TEST_ASSERT_EQUAL(1, router->count(addrB, t));
  injectPath(t, "7"); // as the broker would echo it
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrA, t));
}

void test_identity_binding() {
  // Commanding another node is open, and records nothing - D can still become itself afterwards
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, topicOf(nodeB, "set/led/on")));
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, discoveryTopic(), "esp32-dddddd"));
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, topicOf("esp32-dddddd", "sht/temperature")));
  // D may also speak for another node - one below it, if D is a relay
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, topicOf("esp32-d0d0d0", "sht/temperature")));
  router->subscribeFrom(addrD, topicOf("esp32-dddddd", "set/#"));
  StringPrint out;
  router->statusLines(&out, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-dddddd D4\n", out.text);
  TEST_ASSERT_CONTAINS("linkfake/below esp32-d0d0d0 D4\n", out.text);
  // No node in the topic at all
  TEST_ASSERT_FALSE(router->relayPermitted(addrD, discoveryTopic(), ""));
}

// Last claimant wins (docs/NETWORK_ROUTING_PHASE3_PLAN.md, section 1): a node that changes relay is
// relayed at once through the new one. Until Phase 3 it was refused until the old relay was forgotten.
void test_node_moves() {
  const String relay = "esp32-jjjjjj";
  const String below = "esp32-j0j0j0";
  const String relayK = "esp32-kkkkkk";
  router->upstreamFrom(addrJ, topicOf(relay, "sht/temperature"), "20", false, 0);
  router->upstreamFrom(addrJ, topicOf(below, "sht/temperature"), "21", false, 0);
  router->upstreamFrom(addrK, topicOf(relayK, "sht/temperature"), "22", false, 0);
  pump();
  TEST_ASSERT_TRUE(outgoingHas(topicOf(below, "sht/temperature")));
  router->subscribeFrom(addrJ, topicOf(relay, "set/#"));
  router->subscribeFrom(addrK, topicOf(relayK, "set/#"));
  // The node below moves from J to K: relayed, and listed under K, not J
  clearOutgoing();
  router->upstreamFrom(addrK, topicOf(below, "sht/humidity"), "50", false, 0);
  pump();
  TEST_ASSERT_TRUE(outgoingHas(topicOf(below, "sht/humidity")));
  StringPrint out;
  router->statusLines(&out, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-j0j0j0 AB\n", out.text);
  TEST_ASSERT_FALSE(out.text.indexOf("linkfake/below esp32-j0j0j0 9A\n") >= 0);
  TEST_ASSERT_CONTAINS("linkfake/below esp32-jjjjjj 9A\n", out.text); // J is still itself
  // And back again
  TEST_ASSERT_TRUE(router->relayPermitted(addrJ, topicOf(below, "sht/temperature")));
  // A relay itself moving - its own id, not one it relays - to K, with J's address left with none
  TEST_ASSERT_TRUE(router->relayPermitted(addrK, topicOf(relay, "sht/temperature")));
  StringPrint out2;
  router->statusLines(&out2, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-jjjjjj AB\n", out2.text);
  router->forgetNode(addrJ); // Leave nothing for the tests after
  router->forgetNode(addrK);
}

// Forgetting a relay releases the node ids it spoke for; it claims its own again when it returns.
void test_relay_released_on_forget() {
  const String relay = "esp32-jjjjjj";
  const String below = "esp32-j0j0j0";
  router->upstreamFrom(addrJ, topicOf(relay, "sht/temperature"), "20", false, 0);
  router->upstreamFrom(addrJ, topicOf(below, "sht/temperature"), "21", false, 0);
  router->upstreamFrom(addrJ, discoveryTopic(), below, false, 0);
  pump();
  TEST_ASSERT_TRUE(outgoingHas(topicOf(relay, "sht/temperature")));
  TEST_ASSERT_TRUE(outgoingHas(topicOf(below, "sht/temperature")));
  router->subscribeFrom(addrJ, topicOf(relay, "set/#"));
  router->subscribeFrom(addrJ, topicOf(below, "set/#"));
  StringPrint out;
  router->statusLines(&out, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-jjjjjj 9A\n", out.text);
  TEST_ASSERT_CONTAINS("linkfake/below esp32-j0j0j0 9A\n", out.text);
  router->forgetNode(addrJ);
  StringPrint out2;
  router->statusLines(&out2, "linkfake");
  TEST_ASSERT_FALSE(out2.text.indexOf("9A") >= 0);
  TEST_ASSERT_TRUE(router->relayPermitted(addrJ, topicOf(relay, "sht/temperature")));  // J is back
}

// Every node's discovery is on the one topic, org/project, with its nodeid as the payload. A relay
// sending its own and a node's below it must send both - the queue used to replace one with the other.
void test_discovery_not_coalesced() {
  frugal_iot.messages->sendRemote(discoveryTopic(), "esp32-111111", false, 0, 0x00);
  frugal_iot.messages->sendRemote(discoveryTopic(), "esp32-222222", false, 0, 0x00);
  frugal_iot.messages->sendRemote(discoveryTopic(), "esp32-111111", false, 0, 0x00); // a repeat
  int n111 = 0;
  int n222 = 0;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (!m.isSubscription() && (m.topicPath == discoveryTopic())) {
      if (m.payload == "esp32-111111") { n111++; }
      if (m.payload == "esp32-222222") { n222++; }
    }
  }
  TEST_ASSERT_EQUAL(1, n111);
  TEST_ASSERT_EQUAL(1, n222);
  // Other topics still keep only the newest value
  const String t = topicOf("esp32-111111", "sht/temperature");
  frugal_iot.messages->sendRemote(t, "1", false, 0, 0x00);
  frugal_iot.messages->sendRemote(t, "2", false, 0, 0x00);
  int nt = 0;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (!m.isSubscription() && (m.topicPath == t)) { nt++; TEST_ASSERT_EQUAL_STRING("2", m.payload.c_str()); }
  }
  TEST_ASSERT_EQUAL(1, nt);
}

// Rule 10: outgoing is kept in priority order, first in first out within each. Nothing is connected,
// so it all stays queued to be looked at.
static int outgoingIndex(const String& topicPath) {
  int i = 0;
  int found = -1;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if ((found < 0) && !m.isSubscription() && (m.topicPath == topicPath)) { found = i; }
    i++;
  }
  return found;
}
void test_priority_order() {
  const String desc1 = topicOf("esp32-111111", "prio/desc1");
  const String desc2 = topicOf("esp32-111111", "prio/desc2");
  const String echo = topicOf("esp32-111111", "prio/echo");
  const String reading = topicOf("esp32-111111", "prio/reading");
  frugal_iot.messages->sendRemote(desc1, "d1", false, 0, 0x00, PRIORITY_BACKGROUND);
  frugal_iot.messages->sendRemote(desc2, "d2", false, 0, 0x00, PRIORITY_BACKGROUND);
  frugal_iot.messages->sendRemote(echo, "e", false, 0, 0x00, PRIORITY_NORMAL);
  frugal_iot.messages->sendRemote(reading, "r", false, 0, 0x00); // The default
  TEST_ASSERT_TRUE(outgoingIndex(reading) >= 0);
  TEST_ASSERT_TRUE(outgoingIndex(reading) < outgoingIndex(echo));
  TEST_ASSERT_TRUE(outgoingIndex(echo) < outgoingIndex(desc1));
  TEST_ASSERT_TRUE(outgoingIndex(desc1) < outgoingIndex(desc2)); // FIFO within a class
}

// A newer value of a queued topic replaces it, and an urgent one moves it forward; a less urgent one
// does not move it back
void test_priority_coalesce() {
  const String desc = topicOf("esp32-111111", "prio/cdesc");
  const String t = topicOf("esp32-111111", "prio/coalesce");
  const String u = topicOf("esp32-111111", "prio/stays");
  frugal_iot.messages->sendRemote(desc, "d", false, 0, 0x00, PRIORITY_BACKGROUND);
  frugal_iot.messages->sendRemote(t, "1", false, 0, 0x00, PRIORITY_BACKGROUND);
  frugal_iot.messages->sendRemote(u, "1", false, 0, 0x00);
  frugal_iot.messages->sendRemote(t, "2", false, 0, 0x00); // Urgent: moves ahead of desc
  frugal_iot.messages->sendRemote(u, "2", false, 0, 0x00, PRIORITY_BACKGROUND); // Stays urgent
  int nt = 0;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (!m.isSubscription() && (m.topicPath == t)) {
      nt++;
      TEST_ASSERT_EQUAL_STRING("2", m.payload.c_str());
      TEST_ASSERT_EQUAL(PRIORITY_URGENT, m.priority);
    }
    if (!m.isSubscription() && (m.topicPath == u)) {
      TEST_ASSERT_EQUAL_STRING("2", m.payload.c_str());
      TEST_ASSERT_EQUAL(PRIORITY_URGENT, m.priority);
    }
  }
  TEST_ASSERT_EQUAL(1, nt);
  TEST_ASSERT_TRUE(outgoingIndex(t) < outgoingIndex(desc));
  TEST_ASSERT_TRUE(outgoingIndex(u) < outgoingIndex(t)); // u was queued first, and both are urgent
}

// An echo of a set/ is NORMAL; one replayed from the filesystem at startup is BACKGROUND
void test_priority_echo() {
  System_Message running(frugal_iot.messages->setPath("prio/running"), "1", false, 0, MsgIsSet);
  running.parse(); // as dispatch() does
  running.maybeEcho();
  System_Message fromFS(frugal_iot.messages->setPath("prio/fromfs"), "1", false, 0, MsgIsSet | MsgFromFS);
  fromFS.parse();
  fromFS.maybeEcho();
  const System_Message* e1 = published("prio/running");
  const System_Message* e2 = published("prio/fromfs");
  TEST_ASSERT_NOT_NULL(e1);
  TEST_ASSERT_NOT_NULL(e2);
  TEST_ASSERT_EQUAL(PRIORITY_NORMAL, e1->priority);
  TEST_ASSERT_EQUAL(PRIORITY_BACKGROUND, e2->priority);
}

// A module's description is BACKGROUND, from Sensor::discover() down to IO::send(); its next reading is
// the same topic, so replaces it and moves it up to URGENT
void test_priority_discover() {
  fake->describe();
  const System_Message* d = published("fake/fake");
  TEST_ASSERT_NOT_NULL(d);
  TEST_ASSERT_EQUAL(PRIORITY_BACKGROUND, d->priority);
  fake->next = 42;
  fake->read();
  const System_Message* m = published("fake/fake");
  TEST_ASSERT_NOT_NULL(m);
  TEST_ASSERT_EQUAL_STRING("42.0", m->payload.c_str());
  TEST_ASSERT_EQUAL(PRIORITY_URGENT, m->priority);
}

// A node the router holds no subscriptions for - forgotten while it slept, say - is asked for them by
// its first message, not only by a discovery packet. Once, as more may come before its answer; a
// discovery packet asks again, in case the first ask was lost.
void test_resubscribe_on_any_message() {
  const String nodeL = "esp32-llllll";
  router->upstreamFrom(addrL, topicOf(nodeL, "sht/temperature"), "20", false, 0);
  router->upstreamFrom(addrL, topicOf(nodeL, "sht/humidity"), "50", false, 0);
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrL, "resubscribe"));
  router->upstreamFrom(addrL, topicOf(nodeL, "sht/temperature"), "21", false, 0);
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrL, "resubscribe")); // Not asked again
  router->upstreamFrom(addrL, discoveryTopic(), nodeL, false, 0);
  pump();
  TEST_ASSERT_EQUAL(2, router->count(addrL, "resubscribe")); // A discovery packet asks again
  router->subscribeFrom(addrL, topicOf(nodeL, "set/#"));
  router->upstreamFrom(addrL, discoveryTopic(), nodeL, false, 0);
  pump();
  TEST_ASSERT_EQUAL(2, router->count(addrL, "resubscribe")); // Has them now
}

// An actuator's input wired to another node's output - another module there, and the same module -
// takes the value. Actuator::dispatch only showed its inputs messages for its own module, so neither
// worked (the second only by accident, before parse() checked the prefix). Hardware check 1.
void test_actuator_wired_from_other_node() {
  if (!frugal_iot.led) {
    TEST_IGNORE_MESSAGE("No built-in LED on this board");
  }
  IN* const in = frugal_iot.led->defaultInput(); // "on"
  const String other = topicOf("esp32-wwwwww", "button/click");
  in->wireFrom(other);
  injectPath(other, "1");
  pump();
  TEST_ASSERT_TRUE(in->boolValue());
  injectPath(other, "0");
  pump();
  TEST_ASSERT_FALSE(in->boolValue());
  const String same = topicOf("esp32-wwwwww", "ledbuiltin/on");
  in->wireFrom(same);
  injectPath(same, "1");
  pump();
  TEST_ASSERT_TRUE(in->boolValue());
  injectPath(same, "0");
  pump();
  TEST_ASSERT_FALSE(in->boolValue());
}

// Subscribing to another node's topic says nothing about who the subscriber is. It used to bind
// the subscriber's address to the node it was LISTENING to (see subscribePermitted in router.cpp).
void test_cross_node_subscribe() {
  const String bt = topicOf(nodeB, "sht/temperature");
  router->subscribeFrom(addrA, bt);    // A, already bound to nodeA, listens to B
  TEST_ASSERT_TRUE(subscribed(bt));
  TEST_ASSERT_TRUE(router->relayPermitted(addrA, topicOf(nodeA, "sht/temperature"))); // still A
  router->subscribeFrom(addrE, topicOf("esp32-ffffff", "sht/temperature")); // unbound E listens
  TEST_ASSERT_TRUE(router->relayPermitted(addrE, topicOf("esp32-eeeeee", "sht/temperature")));
}

void test_outside_project() {
  const String foreign = "other/proj/" + nodeA + "/sht/temperature";
  router->upstreamFrom(addrA, foreign, "1", false, 0);
  pump();
  TEST_ASSERT_FALSE(outgoingHas(foreign));
  router->subscribeFrom(addrA, "other/#");
  TEST_ASSERT_FALSE(subscribed("other/#"));
}

// A node that cannot be reached gets the newest value, not a backlog
void test_downstream_coalesces() {
  const String t = topicOf(nodeA, "set/coalesce/v");
  router->subscribeFrom(addrA, topicOf(nodeA, "set/#"));
  router->accept = false;
  injectPath(t, "1");
  injectPath(t, "2");
  injectPath(t, "3");
  pump();
  TEST_ASSERT_EQUAL(1, router->queued());
  router->accept = true;
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrA, t));
  TEST_ASSERT_EQUAL_STRING("3", router->lastPayload(addrA, t).c_str());
}

// ... and the queue is bounded, dropping the oldest
void test_downstream_queue_limit() {
  router->subscribeFrom(addrA, topicOf(nodeA, "set/#"));
  router->accept = false;
  for (int i = 0; i < SYSTEM_ROUTER_DOWNSTREAM_MAX + 4; i++) {
    injectPath(topicOf(nodeA, "set/limit/" + String(i)), String(i));
  }
  pump();
  TEST_ASSERT_EQUAL(SYSTEM_ROUTER_DOWNSTREAM_MAX, router->queued());
  router->accept = true;
  pump();
  TEST_ASSERT_EQUAL(0, router->count(addrA, topicOf(nodeA, "set/limit/0")));
  TEST_ASSERT_EQUAL(0, router->count(addrA, topicOf(nodeA, "set/limit/3")));
  TEST_ASSERT_EQUAL(1, router->count(addrA, topicOf(nodeA, "set/limit/4")));
  TEST_ASSERT_EQUAL(1, router->count(addrA, topicOf(nodeA, "set/limit/" + String(SYSTEM_ROUTER_DOWNSTREAM_MAX + 3))));
}

// A discovery from a node we hold no subscriptions for means we lost them - ask for them again
void test_resubscribe_on_discovery() {
  router->upstreamFrom(addrF, discoveryTopic(), "esp32-ffff66", false, 0);
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrF, "resubscribe"));
  router->subscribeFrom(addrF, topicOf("esp32-ffff66", "set/#"));
  router->reset();
  router->upstreamFrom(addrF, discoveryTopic(), "esp32-ffff66", false, 0);
  pump();
  TEST_ASSERT_EQUAL(0, router->count(addrF, "resubscribe"));
}

// A node that has gone (an mDNS peer that stopped answering) gets nothing more, and what it sent up
// before it went, still in flight with fromNode pointing at its record, is still dispatched safely
void test_forget_node() {
  const String own = topicOf("esp32-666777", "sht/temperature");
  const String sub = topicOf(nodeA, "forget/x");
  router->subscribeFrom(addrG, sub);
  router->accept = false;
  injectPath(sub, "1");
  pump();
  TEST_ASSERT_EQUAL(2, router->queued());   // Waiting for G: the value, and the route frame a new node is sent
  router->upstreamFrom(addrG, own, "5", false, 0); // In flight: the loopback carries G's record
  router->forgetNode(addrG);
  TEST_ASSERT_EQUAL(0, router->queued());   // What was waiting for G has gone
  router->accept = true;
  router->subscribeFrom(addrB, own);
  pump();                                   // G's loopback is dispatched after G was forgotten
  TEST_ASSERT_EQUAL(1, router->count(addrB, own));
  injectPath(sub, "2");
  pump();
  TEST_ASSERT_EQUAL(0, router->count(addrG, sub)); // Its subscription went with it
}

// No node below may speak for this one: seeing our own node id come up means a loop of relays
void test_own_nodeid_refused() {
  const String own = frugal_iot.messages->path("loop/x"); // org/project/<this node>/loop/x
  router->upstreamFrom(addrH, own, "1", false, 0);
  TEST_ASSERT_FALSE(outgoingHas(own));
  TEST_ASSERT_FALSE(router->relayPermitted(addrH, own));
  TEST_ASSERT_FALSE(router->relayPermitted(addrH, discoveryTopic(), frugal_iot.nodeid));
  // A set/ to this node from below is still a command, not a claim
  TEST_ASSERT_TRUE(router->relayPermitted(addrH, frugal_iot.messages->setPath("loop/x")));
}

// Both fake uplinks down, at their usual costs, and the choice settled on none - with any hold-down
// that causes run out, so the next test starts clean. Used at the end of every uplink test: an uplink
// left up would drain the next test's messages out of outgoing before they are looked at.
static void uplinksDown(unsigned long t) {
  nearUplink->up = false;
  farUplink->up = false;
  nearUplink->costValue = 1;
  farUplink->costValue = 11;
  nearUplink->hopsValue = 1;
  farUplink->hopsValue = 1;
  nearUplink->parentValue = String();
  farUplink->parentValue = String();
  frugal_iot.messages->chooseUplink(t);
  frugal_iot.messages->chooseUplink(t + SYSTEM_UPLINK_HOLDDOWN_MS);
  TEST_ASSERT_NULL(frugal_iot.messages->activeUplink());
}

// The choice tests call chooseUplink() with times of their own and do not pump(), whose loop() would
// make the choice again at millis()

// From nothing, the cheapest connected uplink is taken at once; a tie goes to the one added first
/* A set/ for a node below passes through this one on its way down, and must not be taken as a set/
 * for this node. Every nodeid in a project is the same length, and parse() used to cut off this
 * node's prefix without checking it matched - so a relay saved and echoed its nodes' settings as its
 * own (found on hardware 2026-12-07, a dashboard LED command to an ESP-NOW leaf). */
void test_set_for_other_node_not_applied() {
  const String other = "esp32-" + String("zzzzzz"); // Same length as any nodeid here
  TEST_ASSERT_EQUAL(frugal_iot.nodeid.length(), other.length());
  injectPath(topicOf(other, "set/fake/fake/max"), "42");
  pump();
  TEST_ASSERT_FALSE(outgoingHas(frugal_iot.messages->path("fake/fake/max"))); // No echo as ours
  TEST_ASSERT_FALSE(persisted("fake", "fake/max"));                         // Not saved as ours
  // And the same set/ to this node still works
  inject("set/fake/fake/max", "42");
  pump();
  TEST_ASSERT_TRUE(outgoingHas(frugal_iot.messages->path("fake/fake/max")));
  TEST_ASSERT_TRUE(persisted("fake", "fake/max"));
}

void test_choice_lowest_cost() {
  const unsigned long t0 = millis();
  TEST_ASSERT_NULL(frugal_iot.messages->activeUplink());
  farUplink->up = true;
  nearUplink->up = true;
  frugal_iot.messages->chooseUplink(t0);
  TEST_ASSERT_EQUAL_PTR(nearUplink, frugal_iot.messages->activeUplink());
  TEST_ASSERT_EQUAL(1, frugal_iot.messages->ownCost());
  uplinksDown(t0 + 1);
  farUplink->costValue = 1; // A tie: far was added first
  farUplink->up = true;
  nearUplink->up = true;
  frugal_iot.messages->chooseUplink(t0 + 10000);
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  uplinksDown(t0 + 10001);
}

// An uplink with no route is used when it is all there is (an LCD node with no broker), and left at
// once - no hysteresis - when one with a route comes up
void test_choice_route_beats_none() {
  const unsigned long t0 = millis();
  nearUplink->costValue = SYSTEM_ROUTE_NONE;
  nearUplink->up = true;
  frugal_iot.messages->chooseUplink(t0);
  TEST_ASSERT_EQUAL_PTR(nearUplink, frugal_iot.messages->activeUplink());
  TEST_ASSERT_EQUAL(SYSTEM_ROUTE_NONE, frugal_iot.messages->ownCost());
  farUplink->up = true;
  frugal_iot.messages->chooseUplink(t0 + 1);
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  uplinksDown(t0 + 2);
}

// A cheaper uplink is switched to only after it has been cheaper for SYSTEM_UPLINK_SWITCH_MS, and the
// wait starts again if it goes away in between
void test_choice_hysteresis() {
  const unsigned long t0 = millis();
  farUplink->up = true;
  frugal_iot.messages->chooseUplink(t0);
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  nearUplink->up = true;
  frugal_iot.messages->chooseUplink(t0 + 1);
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  nearUplink->up = false; // A flap: the wait starts again
  frugal_iot.messages->chooseUplink(t0 + 1000);
  nearUplink->up = true;
  frugal_iot.messages->chooseUplink(t0 + 2000);
  frugal_iot.messages->chooseUplink(t0 + 1 + SYSTEM_UPLINK_SWITCH_MS); // Would have switched without the flap
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  frugal_iot.messages->chooseUplink(t0 + 1999 + SYSTEM_UPLINK_SWITCH_MS);
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  frugal_iot.messages->chooseUplink(t0 + 2000 + SYSTEM_UPLINK_SWITCH_MS);
  TEST_ASSERT_EQUAL_PTR(nearUplink, frugal_iot.messages->activeUplink());
  uplinksDown(t0 + 2001 + SYSTEM_UPLINK_SWITCH_MS);
}

// When the active uplink loses its route, nothing costlier than the route lost is taken until
// SYSTEM_UPLINK_HOLDDOWN_MS has passed - the costlier one may be a node below advertising a route
// through us. Messages wait in outgoing meanwhile.
void test_choice_holddown() {
  const unsigned long t0 = millis();
  nearUplink->up = true;
  frugal_iot.messages->chooseUplink(t0);
  TEST_ASSERT_EQUAL_PTR(nearUplink, frugal_iot.messages->activeUplink());
  farUplink->up = true;
  frugal_iot.messages->chooseUplink(t0 + 1);
  nearUplink->costValue = SYSTEM_ROUTE_NONE; // Still connected, but its route has gone
  frugal_iot.messages->chooseUplink(t0 + 2);
  TEST_ASSERT_NULL(frugal_iot.messages->activeUplink());
  frugal_iot.messages->chooseUplink(t0 + 1 + SYSTEM_UPLINK_HOLDDOWN_MS);
  TEST_ASSERT_NULL(frugal_iot.messages->activeUplink());
  frugal_iot.messages->chooseUplink(t0 + 2 + SYSTEM_UPLINK_HOLDDOWN_MS);
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  TEST_ASSERT_EQUAL(11, frugal_iot.messages->ownCost());
  uplinksDown(t0 + 3 + SYSTEM_UPLINK_HOLDDOWN_MS);
}

// A switch sends every subscription again, on the new uplink (rule 26)
void test_switch_requeues() {
  const String sub = topicOf("esp32-ffffff", "uplink/requeue");
  frugal_iot.messages->subscribe(sub);
  farUplink->up = true;
  pump();
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  TEST_ASSERT_TRUE(std::find(farUplink->subscriptions.begin(), farUplink->subscriptions.end(), sub) != farUplink->subscriptions.end());
  nearUplink->up = true;
  const unsigned long t1 = millis();
  frugal_iot.messages->chooseUplink(t1);
  frugal_iot.messages->chooseUplink(t1 + SYSTEM_UPLINK_SWITCH_MS);
  TEST_ASSERT_EQUAL_PTR(nearUplink, frugal_iot.messages->activeUplink());
  pump();
  TEST_ASSERT_TRUE(std::find(nearUplink->subscriptions.begin(), nearUplink->subscriptions.end(), sub) != nearUplink->subscriptions.end());
  uplinksDown(t1 + 2 * SYSTEM_UPLINK_SWITCH_MS);
}

// End to end through loop(): messages wait while nothing is connected, go by the first uplink to come
// up, and stay on it after a cheaper one comes up until the switch
void test_uplink_order() {
  const String t1 = frugal_iot.messages->path("uplink/first");
  const String t2 = frugal_iot.messages->path("uplink/second");
  const String t3 = frugal_iot.messages->path("uplink/third");
  frugal_iot.messages->send(t1, "1", false, 0);
  pump();
  TEST_ASSERT_TRUE(outgoingHas(t1));
  farUplink->up = true;
  pump();
  TEST_ASSERT_TRUE(farUplink->hasSent(t1, "1"));
  nearUplink->up = true;
  frugal_iot.messages->send(t2, "2", false, 0);
  pump();
  TEST_ASSERT_TRUE(farUplink->hasSent(t2, "2")); // Hysteresis: not yet
  TEST_ASSERT_FALSE(nearUplink->hasSent(t2, "2"));
  const unsigned long t = millis(); // pump() has already started near's wait, at or before this
  frugal_iot.messages->chooseUplink(t + SYSTEM_UPLINK_SWITCH_MS);
  frugal_iot.messages->send(t3, "3", false, 0);
  pump();
  TEST_ASSERT_TRUE(nearUplink->hasSent(t3, "3"));
  TEST_ASSERT_FALSE(farUplink->hasSent(t3, "3"));
  uplinksDown(t + 2 * SYSTEM_UPLINK_SWITCH_MS);
}

// Urgent and non-urgent take turns (urgentBeforeNext in message.h): a reading that changes every pass
// must not hold the descriptions back for ever, as a noisy battery reading did on a LoRa node
// (hardware check 3, 2026-12-09). The reading queued before them still goes first.
void test_priority_takes_turns() {
  farUplink->up = true;
  pump(); // Takes far, and sends what that queues (route, subscriptions)
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
  clearOutgoing();
  farUplink->sent.clear();
  const String noisy = frugal_iot.messages->path("prio/noisy");
  const String d1 = frugal_iot.messages->path("prio/turn_d1");
  const String d2 = frugal_iot.messages->path("prio/turn_d2");
  const String d3 = frugal_iot.messages->path("prio/turn_d3");
  frugal_iot.messages->sendRemote(noisy, "0", false, 0, 0x00);
  frugal_iot.messages->sendRemote(d1, "d", false, 0, 0x00, PRIORITY_BACKGROUND);
  frugal_iot.messages->sendRemote(d2, "d", false, 0, 0x00, PRIORITY_BACKGROUND);
  frugal_iot.messages->sendRemote(d3, "d", false, 0, 0x00, PRIORITY_BACKGROUND);
  for (int i = 1; i <= 8; i++) { // One message a pass upstream; a new reading every pass
    pump(1);
    frugal_iot.messages->sendRemote(noisy, String(i), false, 0, 0x00);
  }
  TEST_ASSERT_TRUE(farUplink->indexSent(noisy, "0") >= 0);
  TEST_ASSERT_TRUE(farUplink->indexSent(noisy, "0") < farUplink->indexSent(d1, "d")); // Queued first, went first
  TEST_ASSERT_TRUE(farUplink->indexSent(d1, "d") < farUplink->indexSent(d2, "d"));
  TEST_ASSERT_TRUE(farUplink->indexSent(d2, "d") < farUplink->indexSent(d3, "d")); // All out, in order
  TEST_ASSERT_TRUE(farUplink->indexSent(d3, "d") <= 6); // Alternating with the reading
  uplinksDown(millis());
  clearOutgoing();
}

// == In flight (docs/UPLINK_ASYNC_PLAN.md, step 2): an uplink that confirms later

// The id the uplink gave a message in flight on this topic, or 0 if none is
static uint32_t inFlightId(const String& topicPath) {
  uint32_t id = 0;
  for (System_Messages::InFlight& f : frugal_iot.messages->inFlight) {
    if (!f.message.isSubscription() && (f.message.topicPath == topicPath)) {
      id = f.id;
    }
  }
  return id;
}
// When it went - what a timeout counts from
static unsigned long inFlightSentAt(const String& topicPath) {
  unsigned long at = 0;
  for (System_Messages::InFlight& f : frugal_iot.messages->inFlight) {
    if (!f.message.isSubscription() && (f.message.topicPath == topicPath)) {
      at = f.sentAt;
    }
  }
  return at;
}
static void inFlightDone() {
  farUplink->reset();
  nearUplink->reset();
  uplinksDown(millis());
  clearOutgoing();
}
// Far alone up and active, answering SEND_IN_FLIGHT
static void farAsync() {
  farUplink->async = true;
  farUplink->up = true;
  pump();
  TEST_ASSERT_EQUAL_PTR(farUplink, frugal_iot.messages->activeUplink());
}

// Confirmed: gone, from both lists
void test_inflight_confirmed() {
  farAsync();
  const String t = frugal_iot.messages->path("inflight/confirmed");
  frugal_iot.messages->send(t, "1", false, 0);
  pump();
  TEST_ASSERT_TRUE(farUplink->hasSent(t, "1"));
  const uint32_t id = inFlightId(t);
  TEST_ASSERT_TRUE(id != 0);
  TEST_ASSERT_FALSE(outgoingHas(t));
  frugal_iot.messages->confirmed(farUplink, id, true);
  pump(1);
  TEST_ASSERT_EQUAL(0, inFlightId(t));
  TEST_ASSERT_FALSE(outgoingHas(t));
  TEST_ASSERT_EQUAL(1, farUplink->countSent(t, "1"));
  inFlightDone();
}

// Failed: back at the front of its class, ahead of one queued while it was out
void test_inflight_failed() {
  farAsync();
  const String t = frugal_iot.messages->path("inflight/failed");
  const String u = frugal_iot.messages->path("inflight/after");
  frugal_iot.messages->send(t, "1", false, 0);
  pump();
  const uint32_t id = inFlightId(t);
  TEST_ASSERT_TRUE(id != 0);
  farUplink->roomValue = 0; // Hold everything in outgoing to look at
  frugal_iot.messages->send(u, "1", false, 0);
  frugal_iot.messages->confirmed(farUplink, id, false);
  pump(1);
  TEST_ASSERT_EQUAL(0, inFlightId(t));
  TEST_ASSERT_TRUE(outgoingIndex(t) >= 0);
  TEST_ASSERT_TRUE(outgoingIndex(t) < outgoingIndex(u));
  farUplink->roomValue = 8;
  pump();
  TEST_ASSERT_EQUAL(2, farUplink->countSent(t, "1")); // Sent again
  inFlightDone();
}

// Timed out: back
void test_inflight_timeout() {
  farAsync();
  const String t = frugal_iot.messages->path("inflight/timeout");
  frugal_iot.messages->send(t, "1", false, 0);
  pump();
  TEST_ASSERT_TRUE(inFlightId(t) != 0);
  farUplink->roomValue = 0;
  const unsigned long sentAt = inFlightSentAt(t);
  frugal_iot.messages->checkInFlight(sentAt + farUplink->timeoutMs - 1); // Not yet
  TEST_ASSERT_TRUE(inFlightId(t) != 0);
  frugal_iot.messages->checkInFlight(sentAt + farUplink->timeoutMs);
  TEST_ASSERT_EQUAL(0, inFlightId(t));
  TEST_ASSERT_TRUE(outgoingHas(t));
  inFlightDone();
}

// An uplink that confirms later takes as many in one pass as it has room for - one that sends before
// returning, only one (step 0)
void test_inflight_room() {
  farAsync();
  clearOutgoing(); // Whatever came up with it, in flight or queued
  farUplink->roomValue = 2;
  const String a = frugal_iot.messages->path("inflight/room_a");
  const String b = frugal_iot.messages->path("inflight/room_b");
  const String c = frugal_iot.messages->path("inflight/room_c");
  frugal_iot.messages->send(a, "1", false, 0);
  frugal_iot.messages->send(b, "1", false, 0);
  frugal_iot.messages->send(c, "1", false, 0);
  pump(1);
  TEST_ASSERT_TRUE(inFlightId(a) != 0);
  TEST_ASSERT_TRUE(inFlightId(b) != 0);
  TEST_ASSERT_EQUAL(0, inFlightId(c));
  TEST_ASSERT_TRUE(outgoingHas(c));
  frugal_iot.messages->confirmed(farUplink, inFlightId(a), true);
  pump(1);
  TEST_ASSERT_TRUE(inFlightId(c) != 0); // a's room went to c
  inFlightDone();
}

// Switched away from with messages in flight: they go out on the new uplink, in the order they went
void test_inflight_switch() {
  farAsync();
  const String a = frugal_iot.messages->path("inflight/switch_a");
  const String b = frugal_iot.messages->path("inflight/switch_b");
  frugal_iot.messages->send(a, "1", false, 0);
  frugal_iot.messages->send(b, "1", false, 0);
  pump();
  TEST_ASSERT_TRUE(inFlightId(a) != 0);
  TEST_ASSERT_TRUE(inFlightId(b) != 0);
  nearUplink->up = true;
  const unsigned long t1 = millis();
  frugal_iot.messages->chooseUplink(t1);
  frugal_iot.messages->chooseUplink(t1 + SYSTEM_UPLINK_SWITCH_MS);
  TEST_ASSERT_EQUAL_PTR(nearUplink, frugal_iot.messages->activeUplink());
  pump();
  TEST_ASSERT_EQUAL(0, inFlightId(a));
  TEST_ASSERT_EQUAL(0, inFlightId(b));
  TEST_ASSERT_TRUE(nearUplink->indexSent(a, "1") >= 0);
  TEST_ASSERT_TRUE(nearUplink->indexSent(a, "1") < nearUplink->indexSent(b, "1"));
  farUplink->reset();
  nearUplink->reset();
  uplinksDown(t1 + 2 * SYSTEM_UPLINK_SWITCH_MS);
  clearOutgoing();
}

// A newer value queued while the old one is in flight: the old one is not put back
void test_inflight_newer_wins() {
  farAsync();
  const String t = frugal_iot.messages->path("inflight/newer");
  frugal_iot.messages->send(t, "1", false, 0);
  pump();
  const uint32_t id = inFlightId(t);
  TEST_ASSERT_TRUE(id != 0);
  farUplink->roomValue = 0;
  frugal_iot.messages->send(t, "2", false, 0);
  frugal_iot.messages->confirmed(farUplink, id, false);
  pump(1);
  int n = 0;
  for (System_Message& m : frugal_iot.messages->outgoing) {
    if (!m.isSubscription() && (m.topicPath == t)) {
      n++;
      TEST_ASSERT_EQUAL_STRING("2", m.payload.c_str());
    }
  }
  TEST_ASSERT_EQUAL(1, n);
  inFlightDone();
}

// A confirmation arriving after the message was put back: ignored, and the message goes again
void test_inflight_late_confirmation() {
  farAsync();
  const String t = frugal_iot.messages->path("inflight/late");
  frugal_iot.messages->send(t, "1", false, 0);
  pump();
  const uint32_t id = inFlightId(t);
  TEST_ASSERT_TRUE(id != 0);
  farUplink->roomValue = 0;
  frugal_iot.messages->checkInFlight(millis() + farUplink->timeoutMs);
  frugal_iot.messages->confirmed(farUplink, id, true);
  pump(1);
  TEST_ASSERT_TRUE(outgoingHas(t));
  farUplink->roomValue = 8;
  pump();
  TEST_ASSERT_EQUAL(2, farUplink->countSent(t, "1")); // One duplicate
  inFlightDone();
}

// frugal_iot/uplink, cost and hops are published, retained, once there is an uplink - and again
// whenever one of them changes, but not otherwise. /status says the same in its header.
void test_route_published() {
  const String uplinkTopic = frugal_iot.messages->path("frugal_iot/uplink");
  const String costTopic = frugal_iot.messages->path("frugal_iot/cost");
  const String hopsTopic = frugal_iot.messages->path("frugal_iot/hops");
  pump();
  TEST_ASSERT_FALSE(outgoingHas(uplinkTopic)); // No uplink: nothing to say, and no-one to say it to
  farUplink->hopsValue = 3;
  farUplink->parentValue = "esp32-abcdef";
  farUplink->up = true;
  pump();
  TEST_ASSERT_TRUE(farUplink->hasSent(uplinkTopic, "far esp32-abcdef"));
  TEST_ASSERT_TRUE(farUplink->hasSent(costTopic, "11"));
  TEST_ASSERT_TRUE(farUplink->hasSent(hopsTopic, "3"));
  TEST_ASSERT_EQUAL_STRING("far esp32-abcdef", frugal_iot.messages->ownUplink().c_str());
  TEST_ASSERT_CONTAINS("\nuplink far esp32-abcdef cost 11 hops 3\r\n", statusText()); // Header lines are println
  farUplink->sent.clear();
  pump();
  TEST_ASSERT_FALSE(farUplink->hasSent(hopsTopic, "3")); // Unchanged: not sent again
  farUplink->hopsValue = 4;
  pump();
  TEST_ASSERT_TRUE(farUplink->hasSent(hopsTopic, "4"));
  uplinksDown(millis());
  TEST_ASSERT_EQUAL_STRING("none", frugal_iot.messages->ownUplink().c_str());
  TEST_ASSERT_EQUAL(0, frugal_iot.messages->ownHops());
}

// A node below is told "<cost> <hops> <our nodeid>", and told again when the hops change though the
// cost does not. The router lists it for /status, by the nodeid it claimed.
void test_route_told_to_nodes() {
  const String nodeI = "esp32-iiiiii";
  router->upstreamFrom(addrI, discoveryTopic(), nodeI, false, 0); // Claims its node id
  router->subscribeFrom(addrI, topicOf(nodeI, "set/#"));
  farUplink->hopsValue = 2;
  farUplink->up = true;
  pump();
  TEST_ASSERT_EQUAL_STRING((String("11 2 ") + frugal_iot.nodeid).c_str(), router->lastPayload(addrI, "route").c_str());
  TEST_ASSERT_EQUAL(1, router->count(addrI, "route"));
  pump();
  TEST_ASSERT_EQUAL(1, router->count(addrI, "route")); // Nothing changed
  farUplink->hopsValue = 3;
  pump();
  TEST_ASSERT_EQUAL(2, router->count(addrI, "route"));
  TEST_ASSERT_EQUAL_STRING((String("11 3 ") + frugal_iot.nodeid).c_str(), router->lastPayload(addrI, "route").c_str());
  StringPrint out;
  router->statusLines(&out, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-iiiiii 89\n", out.text);
  TEST_ASSERT_EQUAL(router->nodesBelow(), (size_t)std::count(out.text.begin(), out.text.end(), '\n'));
  uplinksDown(millis());
}

// A node not heard from for the timeout is forgotten: its subscriptions, and its node ids. One heard
// from since is kept. LoRaMesher calls this, as it has no other way to tell a node has gone. Last: it
// forgets every node the other tests made.
void test_expire_nodes() {
  const String nodeM = "esp32-mmmmmm";
  const String sub = topicOf(nodeM, "set/#");
  router->subscribeFrom(addrM, sub);
  router->upstreamFrom(addrM, topicOf(nodeM, "sht/temperature"), "20", false, 0);
  router->expireNodes(60000);
  StringPrint out;
  router->statusLines(&out, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-mmmmmm CD\n", out.text); // Still there
  TEST_ASSERT_TRUE(router->nodesBelow() > 1);
  delay(50);
  router->upstreamFrom(addrM, topicOf(nodeM, "sht/temperature"), "21", false, 0); // M heard again
  delay(50);
  router->expireNodes(80); // Every other node is older than this; M is not
  StringPrint out2;
  router->statusLines(&out2, "linkfake");
  TEST_ASSERT_CONTAINS("linkfake/below esp32-mmmmmm CD\n", out2.text);
  TEST_ASSERT_EQUAL(1, router->nodesBelow()); // Only M left
  delay(100);
  router->expireNodes(80);
  TEST_ASSERT_EQUAL(0, router->nodesBelow()); // M forgotten
  router->accept = true;
  injectPath(topicOf(nodeM, "set/led/on"), "1");
  pump();
  TEST_ASSERT_EQUAL(0, router->count(addrM, topicOf(nodeM, "set/led/on"))); // Its subscription went too
}

void setup() {
  delay(2000); // Let the test runner open the serial port
  UNITY_BEGIN();
  frugalTestPreSetup();
  fake = new Sensor_Fake("fake", "Fake");
  frugal_iot.sensors->add(fake);
  linkFake = new Link_Fake();
  router = linkFake->router;
  frugal_iot.system->add(linkFake);
  // Far is added first, so a tie in cost goes to it (test_choice_lowest_cost)
  farUplink = new Uplink_Fake("far", 11);
  nearUplink = new Uplink_Fake("near", 1);
  frugal_iot.messages->addUplink(farUplink);
  frugal_iot.messages->addUplink(nearUplink);
  frugal_iot.setup();
  pump();

  RUN_TEST(test_subscribe_goes_upstream_and_broker_message_comes_down);
  RUN_TEST(test_wildcard_subscription);
  RUN_TEST(test_no_broker_lcd);
  RUN_TEST(test_local_reading_goes_down);
  RUN_TEST(test_split_horizon);
  RUN_TEST(test_identity_binding);
  RUN_TEST(test_node_moves);
  RUN_TEST(test_relay_released_on_forget);
  RUN_TEST(test_discovery_not_coalesced);
  RUN_TEST(test_priority_order);
  RUN_TEST(test_priority_coalesce);
  RUN_TEST(test_priority_echo);
  RUN_TEST(test_priority_discover);
  RUN_TEST(test_resubscribe_on_any_message);
  RUN_TEST(test_actuator_wired_from_other_node);
  RUN_TEST(test_cross_node_subscribe);
  RUN_TEST(test_outside_project);
  RUN_TEST(test_downstream_coalesces);
  RUN_TEST(test_downstream_queue_limit);
  RUN_TEST(test_resubscribe_on_discovery);
  RUN_TEST(test_forget_node);
  RUN_TEST(test_own_nodeid_refused);
  RUN_TEST(test_set_for_other_node_not_applied);
  RUN_TEST(test_choice_lowest_cost);
  RUN_TEST(test_choice_route_beats_none);
  RUN_TEST(test_choice_hysteresis);
  RUN_TEST(test_choice_holddown);
  RUN_TEST(test_switch_requeues);
  RUN_TEST(test_uplink_order);
  RUN_TEST(test_priority_takes_turns);
  RUN_TEST(test_inflight_confirmed);
  RUN_TEST(test_inflight_failed);
  RUN_TEST(test_inflight_timeout);
  RUN_TEST(test_inflight_room);
  RUN_TEST(test_inflight_switch);
  RUN_TEST(test_inflight_newer_wins);
  RUN_TEST(test_inflight_late_confirmation);
  RUN_TEST(test_route_published);
  RUN_TEST(test_route_told_to_nodes);
  RUN_TEST(test_expire_nodes); // Last - forgets every node
  UNITY_END();
}

void loop() {
  frugal_iot.loop();
}
