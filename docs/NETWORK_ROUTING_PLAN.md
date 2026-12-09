# Generic networking and routing - specification

Status: **specification**, agreed in outline 2026-12-04. Next step is a detailed implementation plan
per phase; then implementation, on a separate branch until each part is safe to merge to `main`.

## Goal

Any combination of WiFi, ESP-NOW, LoRaMesher, GSM and (later) BLE can carry messages from a node up
to the MQTT broker, and messages a node subscribes to back down to it, through any number of
intermediate nodes using different links on each hop.

The motivating case: a node with an LCD and very poor WiFi gets its readings from a sensor node
that it can reach directly, wired with the existing `wireFrom()` mechanism, whether or not either
of them can currently reach the broker. A second case: nodes inside a building reach, over WiFi or
ESP-NOW, a node with LoRa that relays a long distance to a gateway.

## Scope

**In scope:** a router extracted from `System_LoraMesher`, uplink selection in `System_Messages`,
application-level relaying over the node's own AP, ESP-NOW, 802.11 LR, GSM as an MQTT transport,
multi-hop route selection and loop prevention, visibility of the resulting tree. BLE is specified
here so the design leaves room for it, but is a late phase - it may not be needed if the WiFi-based
links work well.

**Out of scope / not a constraint:**

- **ESP8266.** It gets whatever falls out naturally (it has no BLE, no LoRaMesher, and ESP-NOW only
  through a different API). The ESP32 design is not to be made more complicated or less functional
  to accommodate it.
- **Multiple paths.** The network is a **tree**: each node has at most one uplink at a time. No
  multipath, no message ids, no de-duplication beyond what the tree gives.

**Both Arduino-ESP32 cores** - 3.3.13 and 4.0 - must build and run all of this, so app
developers are not forced to upgrade (see [ARDUINO_4_PLAN.md](ARDUINO_4_PLAN.md)).

**Every ESP32 variant must build and work**, but not every one has every link. A chip or board
that
lacks a link (S2 has no Bluetooth; most boards have no LoRa radio; a board may skip BLE for flash)
simply neither offers nor uses it. Capability is per board, by build flag.

## What exists today

Read before changing anything - most of the router already exists, inside `System_LoraMesher`.

| Piece | Where | Notes |
|---|---|---|
| Uplink choice | `System_Message::queuedMessage()` / `queuedSubscribe()` in `message.cpp` | Hard-coded: MQTT if connected, else LoRaMesher. This becomes a list |
| Subscription table | `System_LoraMesher::meshSubscriptions` | (topic, LoRa address). Duplicates suppressed. **Never pruned**, no unsubscribe |
| Identity binding | `System_LoraMesher::relayPermitted()` / `meshIdentities` | Checks org/project prefix; first address to claim a node id keeps it (Phase 3: the last one does). `set/` to other nodes allowed |
| Resubscribe recovery | `resubscribeRequested`, `resubscribePending` | Node resends on gateway change; gateway asks a node it has no subscriptions for when it sees its discovery packet |
| Downstream queue | `downstream`, `queueDownstream()`, `sendDownstreamQueued()` | Latest value per (destination, topic) wins; bounded; retried from `loop()` |
| Downstream match | `System_LoraMesher::dispatch()` | Every dispatched message matched against subscriptions (`match_topic`, wildcards) |
| Gateway role | `checkRole()` | Runtime: gateway while MQTT connected, dropped after `SYSTEM_LORAMESHER_MQTTWAIT` |
| Wire format | `buildAndSend()` / `processReceivedPacket()` | `<qos><retain><topic>:<payload>\0`; `QOS_DOWNSTREAM` marks downstream; `subscribe` and `resubscribe` are control topics |
| A second router | `System_MDNS` | Its own `_subscriptions` (topic, subscriber nodeid) and peer list; a side channel alongside MQTT, delivered by HTTP POST |

**Confirmed 2026-12-04, from the code:**

- **Local delivery works without a broker, via loopback.** `System_Messages::send()` calls
  `sendRemote()` and `queueLoopback()`; the loopback is dispatched to every module, including
  `System_LoraMesher::dispatch()`, which forwards it to matching downstream subscribers. Nothing in
  the receive path calls the downstream side directly. This property must be preserved for every
  link - it is what makes the LCD case work with no internet.
- **There is no split horizon.** `dispatch()` does not know which link or address a message came in
  on, so a message from node A that matches a subscription held for A goes back to A. Low impact
  today (nodes rarely subscribe to what they publish) but the generic router must not do it.
- **Probable duplicate downstream (to verify on hardware).** On a gateway, a message relayed up from
  node A is (1) looped back and matched for node B, and (2) echoed by the broker, since the gateway
  subscribed upstream on B's behalf, and matched again. The coalescing in `queueDownstream()` hides
  this only if the first copy has not yet been sent. The tree topology makes duplicates rare
  elsewhere; this one is structural. Left to the application layer - see "Duplicates".

## Architecture

### Two roles per link

A node has **at most one uplink** and **any number of downlinks**. A link type may provide either
or both:

| Link | Uplink (towards broker) | Downlink (router for nodes below) |
|---|---|---|
| MQTT over WiFi | yes | - |
| MQTT over GSM | yes | - |
| WiFi, node's own AP (application level) | yes - as station on another node's AP | yes - nodes on our AP |
| ESP-NOW | yes | yes |
| LoRaMesher | yes (node) | yes (gateway) |
| mDNS / LAN peers | not in Phase 0 - peer-to-peer, could be either (e.g. a LoRa node and a WiFi node on a router with no internet) | yes |
| BLE (later) | yes - as central | yes - as peripheral |

Proposed classes (names to settle in the detailed plan; new defines take the `SYSTEM_` prefix):

- **`System_Uplink`** (interface): `connected()`, `publish()`, `subscribe()`, `hops()` (to the
  broker, 0 for a direct broker connection), a link-quality figure, and `reQueueSubscriptions()` on
  becoming the active uplink.
- **`System_Router`** (base class, the downlink side): everything listed above that now lives in
  `System_LoraMesher` - subscription table, identity binding, downstream queue with coalescing,
  resubscribe handshake, `dispatch()` match - generalised from "LoRa address" to a link-specific
  address. Subclasses supply only: send a frame to an address, receive a frame from an address, and
  link liveness.
- **No multiple inheritance.** `System_Uplink` and `System_Router` are plain classes, not
  `System_Base`s. Each link is one `System_Base` module (`System_LoraMesher`, `System_MQTT`,
  `System_MDNS`, later ESP-NOW and GSM) that owns the radio or connection and **has** an uplink
  and/or a router, as link-specific subclasses defined in its own file. The link module is what is in
  `frugal_iot.system`, and forwards `dispatch()`/`loop()` to its router; uplinks are reached only
  through `System_Messages`' list. Details in the Phase 0 plan.
- **`System_MDNS`** gets a router, so there is one subscription-table implementation, not two.
- **`System_MQTT`** takes a `Client*` rather than owning a `WiFiClient`, so GSM is a second MQTT
  uplink, not a router.

### Uplink selection

`System_Messages` holds the list of uplinks and sends through the **active** one, replacing the
if/else in `queuedMessage()`/`queuedSubscribe()`. Selection:

1. Only uplinks that are connected **and** advertise a route to the broker (finite hop count).
   An uplink with no route is still usable for local delivery to the node it connects to (the LCD
   case) - see "Routing without a broker" below.
2. Prefer fewest hops, then best link quality, then a configured priority.
3. Hysteresis: switch only if the new one is better by a margin, or the active one has been down for
   a set time. No flapping.
4. On a switch: `reQueueSubscriptions()` (exists) to the new uplink; the old path's subscriptions
   are cleaned up as in "Subscriptions" below.

### Frame format

One frame format on every link, based on LoRaMesher's present `<qos><retain><topic>:<payload>`,
with room for:

- extensions as needed - compatibility with older firmware on LoRa is **not** required (a mesh is
  all old or all new), so the format can simply be extended;
- a **flags** field for future signing (see Security) without changing the layout;
- optional **topic compression** (eliding `org/project/` when it is the network's own) - matters on
  LoRa and ESP-NOW v1 (250 bytes), not elsewhere;
- **fragmentation** only where a link needs it (BLE without a large MTU, ESP-NOW v1). Decide per link
  in the detailed plan; better to keep messages small than fragment.

Control topics stay as they are (`subscribe`, `resubscribe`) plus whatever route advertisement needs.

### Message source

`MsgFromLoRaMesher`, `MsgFromMDNS`, `MsgFromMQTT` generalise to "came in on link L from address A".
The router uses it for **split horizon** (never send a message back to the address it came from)
and for the duplicate fix above.

## Routing

### Tree, hops and loop prevention

Each node advertises its **hop count to the broker**: 0 if it has MQTT, else its uplink's count + 1,
or "none". A node only picks an uplink whose advertised count is finite and lower than its own
would become, which stops A choosing B while B uses A. When a node loses its route it advertises
"none" **immediately** (not after a timeout), so the change propagates down rather than counting up
around a loop.

`checkRole()`'s gateway logic is the one-link special case of this and should become an instance of
it.

### Routing without a broker

The LCD case must work with no broker anywhere: the LCD node uses the sensor node as its uplink even
though that node advertises no route, because the sensor node's router delivers its own published
values locally, through the loopback described above. So "has a route to the broker" decides
*preference*, not whether an uplink may be used at all.

### Subscriptions

- A relay subscribes upstream **once per topic**, whatever the number of downstream subscribers.
- Nodes rarely change their own subscriptions, so per-subscription leases are not essential. The
  real problem is a **path change**: subscriptions still held on the old relay keep pulling messages
  down a branch nobody is on. Options for the detailed plan: the new uplink notifies, or the old
  relay drops a node's subscriptions when link liveness says it has gone. Prefer liveness - it
  needs no message from a node that may no longer be able to reach the old relay.
- **Retained values need nothing new.** A node subscribes to its own `set/` topics, which are not
  retained; only wired inputs subscribe to other topics, and getting those via the broker is
  acceptable. No retained-value cache on relays.

### Duplicates

Accepted. In a tree they are rare and, as state messages, almost all harmless. Button-click events
are the known exception. The router does **not** try to suppress them, including the structural
gateway duplicate above: content cannot tell a duplicate from a second identical event (two clicks
look the same, and several can queue before the first is sent). Where it matters it is handled at
the application layer - e.g. a sequence number carried in the value, and the receiver rejecting a
repeat.

## Links

### WiFi: application-level relaying via the node's AP

**Application-level, not NAPT.** NAPT only suits a chain that is all WiFi; the target is mixed links
(WiFi to a LoRa node that relays further), which needs application-level routing anyway, so WiFi
uses the same router as everything else. For reference, ESP-WIFI-MESH has its own forwarding layer
below IP and does not use NAPT; Espressif's lighter ESP-Mesh-Lite does give each node its own subnet
and uses NAPT.

- Downstream node joins the relay's AP as a station and exchanges frames with it (transport to
  decide in the detailed plan: a socket, or HTTP POST as `System_MDNS` does).
- **Subnets by depth.** A node's AP uses `192.168.(4 + depth).1/24`, where depth is its own hop
  count, so its station side (the parent's AP) and its AP side never share a subnet. To check:
  that the chosen subnet does not collide with the subnet of the building's router when the node's
  uplink is that router, and what "depth" means when a WiFi hop sits below a LoRa hop.
- **Single radio, shared channel.** The AP follows the station's channel; when a relay joins or
  changes its own uplink, its AP changes channel and its downstream nodes drop and must rescan.
  `wifi.cpp` already notes that a scan disturbs the AP.
- **AP client limit**: 4 stations by default, 10 at most.
- **The captive portal stays.** The AP is also how a phone configures a node; relaying must not
  break that.

### ESP-NOW

Connectionless frames between ESP32s by MAC address, alongside or instead of joining the AP.

- Works while the station is connected - but **on the station's channel**, so a relay is reachable
  only on the channel its own uplink uses, and a leaf has to scan channels to find a relay.
- No association, no IP, no subnet problem, no AP client limit; frames are acknowledged; low power.
- Payload 250 bytes; larger (1470) in ESP-NOW v2 on recent ESP-IDF - check what our Arduino core
  provides before relying on it.
- Peer table limits (roughly 20 peers, fewer encrypted) bound how many children a relay can have.
- Broadcast frames are the natural place for route advertisement.

### 802.11 LR

Espressif's long-range mode, ESP32-to-ESP32 only, at much lower data rates. To explore: range gained
in practice, which chips support it, whether it combines with ESP-NOW (expected to be the useful
case), and how it coexists with a normal-mode AP so phones can still reach the captive portal.

### LoRaMesher

Behaviour unchanged; it becomes a `System_Uplink` + `System_Router`. Its light sleep is tightly
coordinated with the mesh's slots (see `Power_Lora` in CLAUDE.md); the refactor must not add work
on the LoRaMesher task or touch that timing.

### GSM

An MQTT uplink over a cellular modem (likely via TinyGSM, which supplies a `Client`), with hop count
0. Needs: modem power and sleep handling under `System_Power`, APN and SIM PIN configuration
(LittleFS, like WiFi credentials), signal quality as link quality, data-cost awareness (a GSM node
should probably prefer any other route to the broker when it has one), and a board to test on.
TLS over the modem for enrolment (`System_MQTT::enrolIfNeeded()` uses HTTPS) needs checking.

### BLE (later phase)

Only if the WiFi-based links prove insufficient. Notes for then: NimBLE rather than Bluedroid;
flash and RAM are significant (`c3_pico` is already about 73% of `min_spiffs`), so some boards will
not carry it; WiFi and BLE time-share one radio; negotiate a larger MTU; a few connections per
relay; one GATT service with an upstream characteristic (write with response) and a downstream one
(notify); advertise route data in service data. Range is often shorter than WiFi's, which matters
for the poor-WiFi case.

## Route advertisement

What a relay offers: a short hash of org/project (don't join other networks' trees), hop count to
the broker, number of children or remaining capacity, protocol version.

Where: **not the SSID** (32 bytes, already holds the name). WiFi: vendor-specific elements in the
beacon (`esp_wifi_set_vendor_ie`, read with `esp_wifi_set_vendor_ie_cb` - not visible through
Arduino's `scanNetworks()`). ESP-NOW: broadcast frames. LoRaMesher: already has its own routing
and gateway capability. BLE: service data.

## Security

`relayPermitted()` (org/project check plus first-claim identity binding) is today's only defence,
and everything relayed reaches the broker under the relay's account (SECURITY-REVIEW.md S7). An
open AP or unencrypted ESP-NOW lets anything nearby inject frames. Not solved in this project, but
**leave space for it**: the flags field in the frame for a signature or MAC, `relayPermitted()`
generalised into the router so every link goes through it, and ESP-NOW's own encryption as an option.

## Power

- A node with children refuses sleep, as the LoRaMesher gateway does now.
- Whether a node may relay is **configurable**, not decided by its power source: a battery node
  with a decent solar panel may relay well. A sensible default (e.g. no relaying under
  `Power_Deep`) can be overridden.
- `Power_Deep` nodes are normally leaves: connect, deliver, receive their `set/` messages, sleep. ESP-NOW
  suits this better than joining an AP.
- LoRaMesher's light sleep stays as it is.

## Configuration and visibility

- Per node, persisted and settable like other settings: which links are enabled, link priority,
  whether it may act as a relay.
- Each node publishes its uplink (link type, parent node id) and hop count, so the dashboard
  (`frugal-iot-client`) can draw the tree. Needs schema entries in `modules.yaml`.
- `/status` and the captive portal show the active uplink, hop count and downstream children.

## Testing

- A **fake link** (in-memory loopback) so router logic - subscription matching, split horizon,
  coalescing, uplink switching - can be tested on one board in the existing `test/` suite.
- Multi-board tests for each real link, by hand at first.
- The refactor phase is tested against LoRaMesher hardware **before** anything else builds on it.

## Phases

Detailed plans: [ARDUINO_4_PLAN.md](ARDUINO_4_PLAN.md) (before Phase 0, merges to `main` on its own),
[NETWORK_ROUTING_PHASE0_PLAN.md](NETWORK_ROUTING_PHASE0_PLAN.md) (merged to `main` 2026-12-06),
[NETWORK_ROUTING_PHASE1_PLAN.md](NETWORK_ROUTING_PHASE1_PLAN.md) (merged to `main` 2026-12-07;
WiFi AP relaying dropped, the mDNS uplink deferred), and
[NETWORK_ROUTING_PHASE2_PLAN.md](NETWORK_ROUTING_PHASE2_PLAN.md) (802.11 LR, merged to `main`
2026-12-08: behind `SYSTEM_WIFI_LR_WANT`, off by default), and
[NETWORK_ROUTING_PHASE3_PLAN.md](NETWORK_ROUTING_PHASE3_PLAN.md) (multi-hop, plan 2026-12-09).
[UPLINK_ASYNC_PLAN.md](UPLINK_ASYNC_PLAN.md) (messages confirmed by their uplink, MQTT in its own
task) came between Phases 2 and 3, merged to `main`.

- **Alongside: Arduino-ESP32 4.0.0** (ESP-IDF 6.1), on its own branch `arduino-4`, merged to `main`
  when ready - which may wait on OneWireNg and LoRaMesher. Everything here builds on both cores.

0. **Extract, no behaviour change.** `System_Uplink` / `System_Router` out of `System_LoraMesher`;
   `System_MDNS` onto the router; uplink list in `System_Messages`; message source on incoming
   messages. Fix split horizon and cross-node subscriptions over LoRa. Fake link and tests. Verify on LoRaMesher
   hardware.
1. **WiFi application-level relaying** via the AP, with depth-based subnets, and **ESP-NOW**.
   Reaches the LCD case. Route advertisement and uplink selection with hysteresis.
   **mDNS uplink** (decided by Mitra, 2026-12-06: a later phase, possibly after ESP-NOW). For a LAN
   whose router has no internet but where a peer (say a LoRa node) has its own path. The peer
   advertises a route and hop count in its mDNS TXT record, but only for an uplink it did not learn
   over mDNS, so routes cannot loop. B then adds a `System_Uplink_MDNS`, used only when its own MQTT
   is down. B's upstream publishes and subscriptions (including its `set/#`) go to the peer as
   "child" POSTs, and those POSTs are the "you are my route" signal, so no handshake is needed. The
   peer gets a second, child router with `subscribesUpstream` set and no loopback-only filter, so
   broker or LoRa messages for B come back down to it, with split horizon. Peer-to-peer mDNS (Phase
   0) stays as it is: only a node's own readings, and only to peers subscribed to that node.
2. **802.11 LR** - exploratory, with ESP-NOW.
3. **Multi-hop across mixed links** - hop counts end to end, loop prevention, path-change cleanup,
   topology publishing and dashboard. And the **mDNS uplink** deferred from Phase 1 (Mitra,
   2026-12-09). The identity binding becomes last claimant wins; path-change cleanup stays with
   the timeouts, and a hop limit waits for a loop to be seen - see the Phase 3 plan.
4. **GSM** as an MQTT uplink. Waiting on a SIM card for Mitra's GSM board (2026-12-09).
5. **BLE**, only if 1-3 leave a gap - a maybe, only if it meets a need.

## Open questions

- WiFi transport between nodes: socket or HTTP POST?
- Depth-based subnets: collision with the building router's subnet; depth across a LoRa hop.
- Path-change cleanup: notification or liveness?
- ESP-NOW version available in our Arduino core; channel scanning strategy for leaves.
- 802.11 LR support across chips, and coexistence with the phone-facing AP.
- GSM: modem and board to standardise on; TLS for enrolment over the modem.
- Flash budget per board once ESP-NOW, GSM and (maybe) BLE are compiled in.
