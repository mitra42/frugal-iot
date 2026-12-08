/* Frugal-IoT - the probe and the route advertisement, as bytes
 *
 * For ESP-NOW (docs/NETWORK_ROUTING_PHASE1_PLAN.md, "Finding a relay: probe and answer"). A node
 * with no relay broadcasts a PROBE on each channel; a relay that will take it unicasts an ANSWER
 * carrying its advertisement; a relay whose own cost changes sends a ROUTE, with the same fields, to
 * every node below it (decision 2).
 *
 *    probe        F I O T  version  kind  hash[4]                          10 bytes
 *    answer/route F I O T  version  kind  hash[4]  cost hops capacity flags channel  15 bytes
 *
 * hash is little-endian. These share a link with message frames (frame.h), which start with an ASCII
 * qos digit - or '<' for QOS_DOWNSTREAM - and never with 'F', so the first byte tells them apart:
 * advertIs() before frameDecode().
 *
 * Plain functions on a struct, like frame.h, so the tests can reach them with no radio. Portable,
 * though only ESP32 has ESP-NOW.
 */
#ifndef SYSTEM_ADVERT_H
#define SYSTEM_ADVERT_H

#include <Arduino.h>
#include <vector>
#include "system/uplink.h" // SYSTEM_ROUTE_NONE

#define SYSTEM_ADVERT_VERSION 1
#define SYSTEM_ADVERT_PROBE_LEN 10
#define SYSTEM_ADVERT_LEN 15
#define SYSTEM_ADVERT_FLAG_RELAYING 0x01 // flags bit 0: relaying is enabled on the sender
#define SYSTEM_ADVERT_FLAG_LR       0x02 // flags bit 1: the sender has 802.11 LR (SYSTEM_WIFI_LR_WANT) - send to it at LR

enum System_Advert_Kind : uint8_t {
  ADVERT_PROBE = 'P',  // broadcast by a node looking for a relay
  ADVERT_ANSWER = 'A', // a relay's unicast reply to a probe
  ADVERT_ROUTE = 'R',  // a relay telling the nodes below it that its cost has changed
};

struct System_Advert {
  System_Advert_Kind kind = ADVERT_PROBE;
  uint32_t projectHash = 0;          // advertProjectHash() of the sender's org/project
  // The rest is not in a probe, and decodes as these defaults from one
  uint8_t cost = SYSTEM_ROUTE_NONE;  // The sender's own cost to the broker. 255 = no route
  uint8_t hops = 0;                  // The sender's hops to the broker - for display only
  uint8_t capacity = 0;              // Nodes it can still take below it. 0 = full
  uint8_t flags = 0;                 // SYSTEM_ADVERT_FLAG_*
  /* The WiFi channel the sender is on, 0 = not known. What a node moves to when it picks this relay:
   * the channel the answer was heard on can be one off, as a probe or answer on the next channel
   * along is often heard too (found on hardware, 2026-12-06). */
  uint8_t channel = 0;
};

// FNV-1a, 32 bit, of "org/project". The 64-bit form is System_Router_MDNS::addressOf's; four bytes
// are plenty to tell the projects that can hear each other apart.
uint32_t advertProjectHash(const String& org, const String& project);
// The same, for this node's own org and project - read each call, as either can be set at runtime
uint32_t advertOwnProjectHash();

// Does this frame start with the magic? Cheap, for sorting adverts from message frames on receive
bool advertIs(const uint8_t* data, size_t len);

// 10 bytes for a probe, 15 for an answer or route
std::vector<uint8_t> advertEncode(const System_Advert& advert);

/* Decode bytes that arrived from outside, so nothing about them can be trusted. False, leaving
 * advert unchanged, unless the magic, version and kind are right and the length is exactly that
 * kind's. Says nothing about the project: compare projectHash with advertOwnProjectHash().
 */
bool advertDecode(const uint8_t* data, size_t len, System_Advert& advert);

/* One answer heard during a search, with what the radio said about it */
struct System_AdvertHeard {
  uint64_t address;     // The sender - its STA MAC, as the link's address
  System_Advert advert;
  int8_t rssi;          // dBm
  uint8_t channel;      // Where it was heard - used only if the answer's own channel is 0
};

/* Which of the answers heard to pick as this node's relay - an index into heard, or -1 for none.
 * Only an ANSWER from this project, relaying, with capacity left, and cheaper than ownCost: this
 * node's cost without ESP-NOW. That last is what stops a node picking one below it, whose cost is
 * always higher (decision 2). A node with no route at all (ownCost SYSTEM_ROUTE_NONE) may take a
 * relay with none either - the LCD case, where the relay still delivers its own readings.
 * Then lowest cost, then strongest signal. Not the first heard: answers come in a random order.
 */
int advertChooseRelay(const std::vector<System_AdvertHeard>& heard, uint32_t ownHash, uint8_t ownCost);

#endif // SYSTEM_ADVERT_H
