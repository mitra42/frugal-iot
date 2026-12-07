/* The ESP-NOW probe and route advertisement codec (system/advert.h) - bytes in and out, no radio.
 *
 * Also advertChooseRelay(), which relay a node picks from the answers to its probe. The rest of what a
 * node does with an advertisement needs the radio, and is checked on hardware.
 */
#include "FrugalTest.h"
#include "system/advert.h"
#include "system/frame.h"

System_Frugal frugal_iot("test", "test", "Test", "Frugal-IoT test node");

void setUp() { }
void tearDown() { }

static System_Advert anAnswer() {
  System_Advert a;
  a.kind = ADVERT_ANSWER;
  a.projectHash = 0x12345678;
  a.cost = 3;
  a.hops = 2;
  a.capacity = 7;
  a.flags = SYSTEM_ADVERT_FLAG_RELAYING;
  a.channel = 11;
  return a;
}

// Every field survives, in the documented layout; a probe carries only the header and hash
void test_advert_roundtrip() {
  const System_Advert a = anAnswer();
  const std::vector<uint8_t> bytes = advertEncode(a);
  TEST_ASSERT_EQUAL(SYSTEM_ADVERT_LEN, bytes.size());
  const uint8_t expected[SYSTEM_ADVERT_LEN] = { 'F', 'I', 'O', 'T', 1, 'A', 0x78, 0x56, 0x34, 0x12, 3, 2, 7, 1, 11 };
  TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes.data(), SYSTEM_ADVERT_LEN); // hash is little-endian
  System_Advert b;
  TEST_ASSERT_TRUE(advertDecode(bytes.data(), bytes.size(), b));
  TEST_ASSERT_EQUAL(ADVERT_ANSWER, b.kind);
  TEST_ASSERT_EQUAL_HEX32(0x12345678, b.projectHash);
  TEST_ASSERT_EQUAL(3, b.cost);
  TEST_ASSERT_EQUAL(2, b.hops);
  TEST_ASSERT_EQUAL(7, b.capacity);
  TEST_ASSERT_EQUAL(SYSTEM_ADVERT_FLAG_RELAYING, b.flags);
  TEST_ASSERT_EQUAL(11, b.channel);

  System_Advert r = anAnswer(); // A route frame is the same fields under another kind
  r.kind = ADVERT_ROUTE;
  r.cost = SYSTEM_ROUTE_NONE;
  const std::vector<uint8_t> rbytes = advertEncode(r);
  TEST_ASSERT_TRUE(advertDecode(rbytes.data(), rbytes.size(), b));
  TEST_ASSERT_EQUAL(ADVERT_ROUTE, b.kind);
  TEST_ASSERT_EQUAL(SYSTEM_ROUTE_NONE, b.cost);

  System_Advert p;
  p.kind = ADVERT_PROBE;
  p.projectHash = 0xCAFEF00D;
  const std::vector<uint8_t> pbytes = advertEncode(p);
  TEST_ASSERT_EQUAL(SYSTEM_ADVERT_PROBE_LEN, pbytes.size());
  System_Advert q = anAnswer(); // Filled in, to see a probe's decode reset the fields it lacks
  TEST_ASSERT_TRUE(advertDecode(pbytes.data(), pbytes.size(), q));
  TEST_ASSERT_EQUAL(ADVERT_PROBE, q.kind);
  TEST_ASSERT_EQUAL_HEX32(0xCAFEF00D, q.projectHash);
  TEST_ASSERT_EQUAL(SYSTEM_ROUTE_NONE, q.cost);
  TEST_ASSERT_EQUAL(0, q.capacity);
  TEST_ASSERT_EQUAL(0, q.channel);
}

// Anything not exactly right is refused, and leaves the struct as it was
static void assertRejected(const std::vector<uint8_t>& bytes) {
  System_Advert out = anAnswer();
  out.cost = 99; // A value no rejected decode should touch
  TEST_ASSERT_FALSE(advertDecode(bytes.data(), bytes.size(), out));
  TEST_ASSERT_EQUAL(99, out.cost);
}
void test_advert_rejects_bad_frames() {
  const std::vector<uint8_t> good = advertEncode(anAnswer());
  std::vector<uint8_t> b;
  b = good; b[0] = 'X'; assertRejected(b);                 // magic
  b = good; b[3] = 't'; assertRejected(b);
  b = good; b[4] = 2; assertRejected(b);                   // version
  b = good; b[4] = 0; assertRejected(b);
  b = good; b[5] = 'Z'; assertRejected(b);                 // kind
  b = good; b.pop_back(); assertRejected(b);               // length: short
  b = good; b.push_back(0); assertRejected(b);             // long
  b = good; b[5] = ADVERT_PROBE; assertRejected(b);        // a probe with an answer's length
  b = good; b.resize(SYSTEM_ADVERT_PROBE_LEN); assertRejected(b); // an answer with a probe's length
  b.assign(good.begin(), good.begin() + 4); assertRejected(b);    // just the magic
  b.clear(); assertRejected(b);
  System_Advert out;
  TEST_ASSERT_FALSE(advertDecode(nullptr, SYSTEM_ADVERT_LEN, out));
}

// The hash is what tells a node another project's probe or answer is not for it
void test_advert_other_project() {
  TEST_ASSERT_EQUAL_HEX32(0xC99F7AF8, advertProjectHash("dev", "lotus")); // Fixed: mixed firmware must agree
  TEST_ASSERT_EQUAL_HEX32(advertProjectHash("test", "test"), advertOwnProjectHash());
  TEST_ASSERT_NOT_EQUAL(advertProjectHash("test", "other"), advertOwnProjectHash());
  TEST_ASSERT_NOT_EQUAL(advertProjectHash("other", "test"), advertOwnProjectHash());
  System_Advert theirs = anAnswer();
  theirs.projectHash = advertProjectHash("dev", "lotus");
  const std::vector<uint8_t> bytes = advertEncode(theirs);
  System_Advert got;
  TEST_ASSERT_TRUE(advertDecode(bytes.data(), bytes.size(), got)); // Decodes - the caller decides
  TEST_ASSERT_NOT_EQUAL(advertOwnProjectHash(), got.projectHash);
}

// On a link that carries both, the first byte sorts adverts from message frames
void test_advert_is_not_a_frame() {
  const std::vector<uint8_t> advert = advertEncode(anAnswer());
  TEST_ASSERT_TRUE(advertIs(advert.data(), advert.size()));
  const std::vector<uint8_t> up = frameEncode("dev/lotus/esp32-aaaaaa/sht/temperature", "21.5", true, 1, 250);
  const std::vector<uint8_t> down = frameEncode("FIOT/x", "1", false, QOS_DOWNSTREAM, 250); // Even a topic starting FIOT
  TEST_ASSERT_FALSE(advertIs(up.data(), up.size()));
  TEST_ASSERT_FALSE(advertIs(down.data(), down.size()));
}

static System_AdvertHeard heardFrom(uint64_t address, uint8_t cost, int8_t rssi) {
  System_AdvertHeard h;
  h.address = address;
  h.advert = anAnswer();
  h.advert.projectHash = advertOwnProjectHash();
  h.advert.cost = cost;
  h.rssi = rssi;
  h.channel = 6;
  return h;
}

// Of every answer in the window, the lowest cost, then the strongest signal - not the first heard
void test_probe_picks_best() {
  const uint32_t own = advertOwnProjectHash();
  std::vector<System_AdvertHeard> heard;
  TEST_ASSERT_EQUAL(-1, advertChooseRelay(heard, own, SYSTEM_ROUTE_NONE)); // Nothing heard
  heard.push_back(heardFrom(0xA1, 13, -40)); // First, and loudest, but via LoRa
  heard.push_back(heardFrom(0xB2, 3, -80));
  heard.push_back(heardFrom(0xC3, 3, -60)); // Same cost as B, stronger
  heard.push_back(heardFrom(0xD4, 5, -30));
  TEST_ASSERT_EQUAL(2, advertChooseRelay(heard, own, SYSTEM_ROUTE_NONE));
  // Not usable, however cheap: another project, full, not relaying, not an answer
  std::vector<System_AdvertHeard> bad;
  bad.push_back(heardFrom(0xE1, 1, -20)); bad.back().advert.projectHash = advertProjectHash("dev", "lotus");
  bad.push_back(heardFrom(0xE2, 1, -20)); bad.back().advert.capacity = 0;
  bad.push_back(heardFrom(0xE3, 1, -20)); bad.back().advert.flags = 0;
  bad.push_back(heardFrom(0xE4, 1, -20)); bad.back().advert.kind = ADVERT_ROUTE;
  TEST_ASSERT_EQUAL(-1, advertChooseRelay(bad, own, SYSTEM_ROUTE_NONE));
  bad.push_back(heardFrom(0xE5, 9, -90));
  TEST_ASSERT_EQUAL(4, advertChooseRelay(bad, own, SYSTEM_ROUTE_NONE));
}

// A relay is only taken if it is cheaper than the route this node already has - so never one below
// it, whose cost is always higher. With no route at all, one with no route will do (the LCD case).
void test_relay_requires_lower_cost() {
  const uint32_t own = advertOwnProjectHash();
  std::vector<System_AdvertHeard> heard;
  heard.push_back(heardFrom(0xA1, 11, -50));
  TEST_ASSERT_EQUAL(-1, advertChooseRelay(heard, own, 11)); // Equal is not cheaper
  TEST_ASSERT_EQUAL(-1, advertChooseRelay(heard, own, 3));
  TEST_ASSERT_EQUAL(0, advertChooseRelay(heard, own, 12));
  std::vector<System_AdvertHeard> none;
  none.push_back(heardFrom(0xB2, SYSTEM_ROUTE_NONE, -50));
  TEST_ASSERT_EQUAL(-1, advertChooseRelay(none, own, 11)); // We have a route; it has none
  TEST_ASSERT_EQUAL(0, advertChooseRelay(none, own, SYSTEM_ROUTE_NONE)); // Neither has: still useful
  none.push_back(heardFrom(0xC3, 5, -90));
  TEST_ASSERT_EQUAL(1, advertChooseRelay(none, own, SYSTEM_ROUTE_NONE)); // A route beats none
}

void setup() {
  delay(2000); // Let the test runner open the serial port
  UNITY_BEGIN();
  frugalTestPreSetup();
  frugal_iot.setup();

  RUN_TEST(test_advert_roundtrip);
  RUN_TEST(test_advert_rejects_bad_frames);
  RUN_TEST(test_advert_other_project);
  RUN_TEST(test_advert_is_not_a_frame);
  RUN_TEST(test_probe_picks_best);
  RUN_TEST(test_relay_requires_lower_cost);
  UNITY_END();
}

void loop() {
  frugal_iot.loop();
}
