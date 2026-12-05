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
#include "FrugalTest.h"

System_Frugal frugal_iot("test", "test", "Test", "Frugal-IoT test node");
Link_Fake* linkFake; // not "link", which is unistd.h's
Router_Fake* router;
Sensor_Fake* fake;
Uplink_Fake* nearUplink; // as MQTT: no hops
Uplink_Fake* farUplink;  // as LoRaMesher to a gateway: one hop

// Addresses on the link, and the node ids they claim
const uint64_t addrA = 0xA1;  // node A, a sensor node - bound in test_no_broker_lcd
const uint64_t addrB = 0xB2;  // node B, an LCD node that shows A's readings
const uint64_t addrC = 0xC3;  // test_wildcard_subscription only
const uint64_t addrD = 0xD4;  // test_identity_binding only
const uint64_t addrE = 0xE5;  // test_cross_node_subscribe only
const uint64_t addrF = 0xF6;  // test_resubscribe_on_discovery only
const uint64_t addrG = 0x67;  // test_forget_node only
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
  // D claims to be A, which 0xA1 already is
  TEST_ASSERT_FALSE(router->relayPermitted(addrD, topicOf(nodeA, "sht/temperature")));
  router->upstreamFrom(addrD, topicOf(nodeA, "sht/forged"), "99", true, 1);
  pump();
  TEST_ASSERT_FALSE(outgoingHas(topicOf(nodeA, "sht/forged")));
  // A cannot speak for B either
  TEST_ASSERT_FALSE(router->relayPermitted(addrA, topicOf(nodeB, "sht/temperature")));
  // Commanding another node is open, and binds nothing - D can still become itself afterwards
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, topicOf(nodeB, "set/led/on")));
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, discoveryTopic(), "esp32-dddddd"));
  // ... and is then held to it
  TEST_ASSERT_TRUE(router->relayPermitted(addrD, topicOf("esp32-dddddd", "sht/temperature")));
  TEST_ASSERT_FALSE(router->relayPermitted(addrD, topicOf("esp32-d0d0d0", "sht/temperature")));
  // No node in the topic at all
  TEST_ASSERT_FALSE(router->relayPermitted(addrD, discoveryTopic(), ""));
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
  TEST_ASSERT_EQUAL(1, router->queued());   // Waiting for G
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

// Upstream goes by the connected uplink with the fewest hops
void test_uplink_order() {
  const String t1 = frugal_iot.messages->path("uplink/first");
  const String t2 = frugal_iot.messages->path("uplink/second");
  // None connected: it waits, and goes when one is
  frugal_iot.messages->send(t1, "1", false, 0);
  pump();
  TEST_ASSERT_TRUE(outgoingHas(t1));
  farUplink->up = true;
  pump();
  TEST_ASSERT_TRUE(farUplink->hasSent(t1, "1"));
  TEST_ASSERT_FALSE(nearUplink->hasSent(t1, "1"));
  nearUplink->up = true;
  frugal_iot.messages->send(t2, "2", false, 0);
  pump();
  TEST_ASSERT_TRUE(nearUplink->hasSent(t2, "2"));
  TEST_ASSERT_FALSE(farUplink->hasSent(t2, "2"));
  // Down again, or the next suite's messages would drain out of outgoing before they are looked at
  nearUplink->up = false;
  farUplink->up = false;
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
  // Added after the far one, to check the list is ordered by hops rather than by when added
  farUplink = new Uplink_Fake("far", 1);
  nearUplink = new Uplink_Fake("near", 0);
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
  RUN_TEST(test_cross_node_subscribe);
  RUN_TEST(test_outside_project);
  RUN_TEST(test_downstream_coalesces);
  RUN_TEST(test_downstream_queue_limit);
  RUN_TEST(test_resubscribe_on_discovery);
  RUN_TEST(test_forget_node);
  RUN_TEST(test_uplink_order);
  UNITY_END();
}

void loop() {
  frugal_iot.loop();
}
