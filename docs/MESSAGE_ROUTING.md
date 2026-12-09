# How messages are routed

Status: **reference**, started 2026-12-06. This is how routing is meant to work. When existing or new
code differs from it, flag the difference: either it is an exception to add here, or the code needs
changing. Rules name the code that implements them, checked against `main` at `9ca354f1`, and after
Phase 1 (route cost and ESP-NOW) against `network-routing` at `69801b5c`. Where there's no code yet,
or the code does something else, the rule points to "Differences".

Examples use node `esp-1234` in project `lotus` of org `dev`.

## Who subscribes to what, and sends what

| Who | Subscribes to | Sends |
|---|---|---|
| Node | Its own `set/` topics: `dev/lotus/esp-1234/set/#` | Discovery, every `SYSTEM_DISCOVERY_S`: `dev/lotus` = `esp-1234` (not retained) |
| Node, at startup | | A description of each module, a few at a time: `dev/lotus/esp-1234/sht/...` |
| Sensor | | Readings, retained: `dev/lotus/esp-1234/sht/temperature` |
| Module, on a `set/` | | An echo of the new value, retained: `set/sht/temperature/max` → `sht/temperature/max` |
| Control input (IN), wired | Its input, anywhere in the project: `dev/lotus/esp-3456/sht/temperature` | |
| Control output (OUT), wired | | A `set/` to its wired topic, anywhere in the project: `dev/lotus/esp-3456/set/relay/on` (not retained) |
| UX (frugal-iot-client) | A project's discovery: `dev/lotus`, then each node: `dev/lotus/esp-1234/#` | `set/` messages from its controls: `dev/lotus/esp-1234/set/frugal_iot/description` |
| Logger (frugal-iot-logger) | Everything in its org: `dev/#`; and each project's discovery, to record when nodes were last seen | |

## Terms

- **Upstream:** from a module, through any number of nodes, to the broker.
- **Downstream:** from the broker, through any number of nodes, to a module.
- **Link:** the medium a message travels over: WiFi, LoRa, ESP-NOW. MQTT and mDNS on the same WiFi
  are **one link**.
- **Route cost:** what it costs to reach the broker from a node: the sum of the cost of each link on
  the way (MQTT 1, ESP-NOW 2, LoRa 10), or 255 for no route.
- **Relay:** on ESP-NOW, the node another node uses as its uplink. On LoRa the same role is the
  **gateway**.
- **Uplink:** a node's way upstream, over one link. One is active at a time, the one with the lowest
  route cost to the broker.
- **Router:** a node's side of a link facing nodes that use it as their uplink: **nodes below**.
- **Peer:** another node on a link this node is on, which is neither its uplink nor below it. For
  example, two nodes on the same WiFi, each with its own MQTT. A peer can become an uplink: when
  the WiFi loses its internet, a node with its own route, such as a LoRa node, is the best uplink
  left.

Example topology, used below: `broker - LoRa - A - mDNS - B - ESP-NOW - C`. A and B share a WiFi that
has lost its internet; A is a LoRa node; C is an ESP-NOW child of B.

## The communication paths, and when each is used

A node has one **uplink** at a time - the lowest route cost of those it has - and may also be a
router for nodes below it on any of its links. mDNS is the exception: a side channel alongside
whatever uplink is in use. The table is what the code does **now** (`main`, 2026-12-09), except the
rows marked **Planned** or **Maybe**.

| Path | Cost | Used for | When |
|---|---|---|---|
| **Loopback** | - | A message from one module to another on the same node | Always. It is also how a message relayed up from a node below reaches a subscriber on another node below, with no broker |
| **MQTT over WiFi** | 1 | Uplink, straight to the broker | Whenever the node's WiFi is connected and the broker is reachable. Being the cheapest, nothing else is used as an uplink while it works |
| **ESP-NOW** | 2 + the relay's | Uplink through a nearby relay; and relaying for nodes below | A node with no cheaper route searches for a relay (not in the first 20 s after boot, while MQTT may still come up), and drops it once it has a cheaper way up. Range of tens of metres. Suits `Power_Deep` leaves: no AP to join. A node relays if it is `Power_Loop`, or `espnow/relay` says so. ESP32 only, `SYSTEM_ESPNOW_WANT` |
| **802.11 LR** | 2 (as ESP-NOW) | Not a separate path: ESP-NOW frames at the LR rate | With `SYSTEM_WIFI_LR_WANT` (off by default), to peers known to have LR. Reached a quarter to a half further than 1 Mbps on Heltec V3s, lossily |
| **LoRaMesher** | 10 + the gateway's | Uplink through a LoRa gateway; and being the gateway for nodes below | Boards with a LoRa radio and the LoRaMesher build. Long range (hundreds of metres, more in the open), little bandwidth. A gateway is the node with a cheaper route |
| **mDNS** (peer-to-peer) | - | Direct delivery between peers on the same WiFi, as HTTP POSTs | Alongside the uplink, not instead of it. Each message this node sends - its own, and those it relays up from below - is also POSTed to each peer that subscribed to it; a subscription to a peer's topics, or a `set/` to it, is POSTed to that peer. So a peer gets it at once, and without internet, e.g. an LCD node showing another's readings. What arrives from a peer also goes down to this node's own nodes below that subscribed. It does **not** go up: nothing received from a peer is passed on to the broker. Nor does it reach a peer's nodes below, as nothing says which peer they are below. ESP32 only, `SYSTEM_MDNS_WANT` |
| **mDNS uplink** | peer's + 1 (proposed) | **Planned** (Phase 3): a peer on the same WiFi as an uplink | For a WiFi with no internet, where a peer has another route (say a LoRa node, A in the example above), and the nodes are not in ESP-NOW range of each other. See `NETWORK_ROUTING_PHASE3_PLAN.md`, section 5 |
| **GSM** | - | **Planned** (Phase 4): an MQTT uplink over a cellular modem | Where there is no WiFi and no LoRa gateway in range. Waiting on hardware |
| **BLE** | - | **Maybe** (Phase 5), only if a need turns up that the others leave | |
| **Captive portal** (the node's AP) | - | A phone or laptop to the node: settings, `/status` | Always up. Not a path between nodes - relaying through the AP was dropped in Phase 1 |

Now, mDNS and ESP-NOW are not alternatives to each other. ESP-NOW is only ever an uplink or a
router, used by a node with no cheaper way up; two nodes on the same WiFi with MQTT do not use it
between themselves. mDNS is used between such nodes regardless of ESP-NOW, whenever one subscribes
to the other. With the planned mDNS uplink, the two do become alternatives as uplinks, chosen by
cost like the rest.

## Message rules

The most general come first. A rule lower down overrides those it names.

| No | Rule | Implemented in |
|---|---|---|
| 1 | Upstream messages go out on the active uplink: the connected uplink with the lowest route cost to the broker (rules 30-32 say how it is chosen) | `System_Messages::sendOutgoingQueued` → `System_Uplink::send` on `System_Messages::activeUplink`, chosen in `System_Messages::chooseUplink` |
| 2 | Every upstream message a node sends, its own or relayed for a node below, is also looped back downstream (rule 3) | `System_Messages::send`, and `send(..., fromNode)` for relayed ones = `sendRemote` + `queueLoopback`. Exception: `OUT::sendWired` at QoS 2 does one or the other |
| 3 | Downstream messages go to every module on the node, including its routers and peer links | `System_Messages::queueIncoming` (MQTT, LoRaMesher, mDNS, captive portal, serial) and `queueLoopback` → `dispatchIncomingQueued` → `System_Message::dispatch` → `System_Frugal::dispatch` → each `System_Group::dispatch` |
| 4 | A router or peer link passes a message to every node that subscribed to it, except the node it came from (split horizon) | `System_Router::dispatch` (`match_topic`, skips `msg.fromNode`); queued and coalesced in `queueDownstream` |
| 5 | A message is never passed to a peer over the link it arrived on: the peer is assumed to have had it from that link directly. *Overrides 4* | See "Differences": mDNS passes on only this node's own messages (`System_MDNS::dispatch` checks `isLoopback()`), which is stricter |
| 6 | Messages from a node below, on any link, are relayed upstream (rule 1), after checking that they are in this org/project and are not this node's own id come back round a loop. The node id is recorded as the sending address's: one address may claim several - a relay speaks for the nodes below it - and a node id belongs to the last address to claim it, so a node that changes relay is relayed at once through the new one. Forgetting the address releases them | `System_Router::upstreamFrom` → `relayPermitted` → `System_Messages::send(..., fromNode)`. LoRaMesher and ESP-NOW; not mDNS: see "Differences" |
| 7 | A setting read from the file system is applied to its own module straight away. It is sent upstream (rule 1) only if it differs from the compiled default. *Overrides 3: own module only* | `System_Base::readConfigFromFS` (flag `MsgFromFS`); the module's `set/` handler echoes only on a change (`System_Message::maybeEcho`), and at boot "changed" means "not the default" |
| 8 | A sensor reading is sent (rules 1 and 2) only when it changes. A wired output also sends it as a `set/` to its target | `OUTfloat::set` etc. (`changed()`) → `System_Messages::send`; `OUT::sendWired` |
| 9 | A `set/` that changes a module's value is saved to the file system, unless it came from there. Readings arriving on a wired input are not saved | `System_Message::maybeWriteToFS` (skips `MsgFromFS`), via `maybeWriteToFSandEcho` in modules' `set/` handlers |
| 10 | Upstream messages that are not urgent must not hold up sensor readings: startup descriptions, startup echoes (rule 7), periodic discovery | `System_Priority` (`system/message.h`): `outgoing` is kept in priority order - urgent, normal (echoes), background (descriptions, startup echoes) - passed to `send()` by the sender, urgent by default; a non-urgent one goes after the urgent ones queued before it, so they cannot starve it (`urgentBeforeNext`). `SYSTEM_DISCOVERY_QUEUE_MAX` (8) still pauses discovery, to bound memory. See "Differences" for relayed messages |
| 11 | A message leaves the upstream queue only when its uplink confirms it. One not confirmed - failed, timed out, or its uplink switched away from or disconnected - goes back to the front of its priority for whichever uplink is active, unless a newer value of the topic has been queued meanwhile. A confirmation that arrives after that is ignored, so the message may go twice ("Duplicates are accepted") | `System_Messages::inFlight`: `System_Uplink::send` returns `SEND_DONE` (delivered already: ESP-NOW, LoRaMesher, mDNS, MQTT on ESP8266) or `SEND_IN_FLIGHT` (MQTT on ESP32, in its own task); `confirmed` → `applyConfirmations`, `checkInFlight` (`confirmTimeoutMs`) → `putBack`. See "Differences" for LoRaMesher |

## Subscription rules

| No | Rule | Implemented in |
|---|---|---|
| 20 | A node subscribes to its own `set/#`, and to the topic each wired input is wired from | `System_Messages::setup`; `IN::wireFrom` → `System_Messages::subscribe` |
| 21 | A subscription goes to the active uplink (rule 1), and waits until an uplink accepts it | `System_Messages::sendOutgoingQueued` → `System_Uplink::send`; accepted ones move to `subscriptions`, and come back to `outgoing` if not confirmed (rule 11) |
| 22 | A subscription to the node's own topics, other than `set/#`, goes nowhere: the loopback (rule 2) serves it. *Overrides 21* | `System_Messages::subscribe` |
| 23 | A router remembers what each node below subscribed to, and subscribes upstream for it (once per topic). The topic must be in this org/project | `System_Router::subscribeFrom` (`subscribesUpstream` true), `subscribePermitted`; duplicates dropped in `System_Messages::subscribe` |
| 24 | A node using a peer as its uplink sends that peer all its subscriptions, including those of nodes below it. In the topology, B sends A its own `set/#` and C's. A, as B's uplink, subscribes upstream for them (rule 23) | See "Differences": not yet |
| 25 | To a peer that is not its uplink, a node sends only subscriptions to that peer's own topics (its wired inputs from that peer), and its own `set/#`. The peer does not subscribe upstream for it. *Overrides 23* | Topics of the peer: `System_MDNS::notifyPeersOfSubscription` and `System_Messages::subscribeViaMdns`; `System_Router_MDNS` has `subscribesUpstream` false. The `set/#` part: see "Differences" |
| 26 | A node resends all its subscriptions when its active uplink changes, or may have lost them | `System_Messages::reQueueSubscriptions`, called by `chooseUplink` on a switch, by LoRaMesher on a gateway change, and by ESP-NOW on taking a relay or when the relay asks (`resubscribe`) |
| 27 | A router or peer that may have lost a node's subscriptions asks for them again | Router: a node it holds no subscriptions for is asked to resubscribe by its first message, or any discovery packet (`System_Router::upstreamFrom`, `resubscribePending`). mDNS: a new peer gets a `resubscribe` POST, and answers with `subscribeViaMdns` |
| 28 | A router drops a node's subscriptions when the node has gone | `System_Router::forgetNode`, called for mDNS when a peer is lost, by ESP-NOW for a node below not heard from for `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS` (30 min; `expireChildren`), and by LoRaMesher after `SYSTEM_LORAMESHER_NODE_TIMEOUT_MS` (2 hours; `System_Router::expireNodes`). See "Differences" for rewiring |

## Route rules

How a node picks its uplink, and what it tells the nodes below it. Phase 1 of the routing plan
(`NETWORK_ROUTING_PHASE1_PLAN.md`) has the reasons.

| No | Rule | Implemented in |
|---|---|---|
| 30 | A node's cost through an uplink is that link's cost plus the cost of the route behind it: the relay's or gateway's own cost. If there is no route behind it, or the sum would reach 255, it is 255 | `routeCost()` in `system/uplink.h`; each uplink's `cost()` |
| 31 | The active uplink is the connected one with the lowest cost, a tie going to the one added first. An uplink with no route (255) is used only when nothing with a route is connected: it still reaches the node it is linked to (the LCD case) | `System_Messages::chooseUplink` |
| 32 | A cheaper uplink takes over only once it has been cheaper for `SYSTEM_UPLINK_SWITCH_MS` (30 s). Losing the active one, or its route, switches at once, but nothing costlier than the route just lost is taken for `SYSTEM_UPLINK_HOLDDOWN_MS` (5 s), long enough for nodes below to hear there is no route through here. *Overrides 31* | `System_Messages::chooseUplink` (`holdingDown`) |
| 33 | A router tells each node below its own cost, hops and nodeid (`route` = `<cost> <hops> <nodeid>`), when it first hears from it and again whenever any of them changes. A node that loses its route says so at once. A LoRa node not yet told takes its gateway to be on MQTT, so a gateway gives up the gateway role `SYSTEM_LORAMESHER_MQTTWAIT` (3 s) after losing MQTT | `System_Router::loop` (`routeTold`); ESP-NOW sends it as a route advert, LoRaMesher as a `route` frame |
| 34 | A node takes a relay only if the relay's cost is lower than the node's own would be without it, or the node has no route at all. Of several, the lowest cost wins, then the strongest signal. It searches whenever it has no relay and a relay could be cheaper than its route; if it has nodes below and a route, only every `SYSTEM_ESPNOW_RESEARCH_MS` (10 min) | `advertChooseRelay` (`system/advert.cpp`), given `System_ESPNow::ownCostWithoutUs`; `wantSearch` |
| 35 | A relay answers a probe from any node of its project, unless it is not relaying, is full, is itself searching, or the probe is from the relay it is going up through. *With 34, this is what stops two nodes with no route choosing each other* | `System_ESPNow::handleAdvert` (`ADVERT_PROBE`) |
| 36 | A node drops its relay when `SYSTEM_ESPNOW_FAILS` (5) sends in a row get no ack over at least `SYSTEM_ESPNOW_FAIL_MS` (3 s), when the relay starts sending up through it (a loop of two), when the relay says it is not relaying for it (rule 36a), or once it has a cheaper way up without it. It then searches again | `System_ESPNow::relayFailed`, `handle`, `handleAdvert` (`ADVERT_ROUTE`), `dropRelayIfNotNeeded` |
| 36a | A relay that will not take a node's frame - not relaying, or full - tells it so, with a route advert whose relaying flag is clear. When relaying is switched off, it tells every node below and forgets them. *Needed because ESP-NOW acks a frame in the radio, so a refused node would otherwise see no failure* | `System_ESPNow::refuse`, `dropChildren` |
| 37 | Downstream frames are accepted only from the node's own relay or gateway | `System_ESPNow::handle` (`fromRelay`); `System_LoraMesher::processReceivedPacket` (`gatewayNodeAddress`) |
| 38 | A router refuses a topic that claims to be from its own node: such a message has been round a loop. *Adds to 6* | `System_Router::relayPermitted` |
| 39 | A node publishes its active uplink, cost and hops (`frugal_iot/uplink`, `cost`, `hops`, retained) once it has an uplink, and again whenever they change | `System_Messages::publishRoute` |

On ESP-NOW a node finds a relay by sending a probe on each channel in turn and listening for answers;
the relay's answer carries its cost, hops, channel and room for more nodes. Only nodes that relay
answer: by default those on `Power_Loop`, as the other power modes turn the radio off, and
`set/espnow/relay` overrides it. A relay with nodes below it refuses any sleep that turns its radio
off, and a node refuses to sleep in the middle of a search.

## How the rules combine

- **A `set/` to a peer.** A control on A is wired to `dev/lotus/B/set/relay/on`. It goes upstream
  (rule 1) and loops back (rule 2) to A's mDNS link. B subscribed to its `set/#` at A (rule 25), so
  A passes it to B (rule 4). This replaces the separate path that sends a `set/` straight to a peer
  (`System_MDNS::publishToPeer`).
- **A broker message is not doubled.** With internet on the WiFi, a `set/` for B from the dashboard
  reaches A over MQTT, on the WiFi link. A does not pass it to B over mDNS, which is also the WiFi
  (rule 5). B gets it directly.
- **The topology, WiFi without internet.** B's best uplink is A over mDNS (rule 1), so B sends A its
  subscriptions and C's (rule 24). A subscribes upstream for them over LoRa (rule 23). A message for
  C comes down LoRa to A, over mDNS to B, and over ESP-NOW to C (rules 3 and 4 at each node). C's
  readings go up the same way (rule 6 at each node).

## Important features

- **Only changes are sent.** Sensors send a reading only when it changes, and modules echo a `set/`
  only when it changes their value (rules 7-9). This keeps traffic down, and stops a `set/` and its
  echo from bouncing back and forth.
- **Coalescing: the newest value wins while waiting.** A queued message is replaced by a newer one on
  the same topic, upstream in `System_Messages::sendRemote` and downstream in
  `System_Router::queueDownstream`. This doesn't hold for a topic that several nodes send to, such as
  discovery (`dev/lotus`). There, only an exact repeat (same topic and same value) may be dropped.
  See "Differences".
- **Works with no broker.** The loopback (rule 2) and rule 4 deliver a node's own readings to wired
  inputs on the same node, on nodes below it and on peers, with no broker anywhere.
- **Startup doesn't hold up readings:** rules 7 and 10.
- **Switching uplink loses nothing:** a message stays ours until its uplink confirms it (rule 11),
  so what MQTT had not delivered when it dropped goes out over LoRa or ESP-NOW instead.
- **Avoiding loops:**
  - **One uplink:** a node has one active uplink at a time, so the network is a tree.
  - **Route cost:** cost only rises away from the broker. A node never takes an uplink whose cost
    isn't lower than its own would be, so it can't take a node below it as its uplink. A node that
    loses its route advertises "no route" at once.
  - **No resending upstream:** a message that came from upstream is never sent upstream again. The
    only thing that goes back up is a module's echo of a changed value, on a different topic.
  - **Split horizon and arrival link:** a message never goes back to the node it came from (rule 4),
    nor to a peer over the link it arrived on (rule 5).
  - **Own id refused:** a router refuses its own node id coming back up from below (rule 6).
- **Duplicates are accepted.** A tree makes them rare, and almost all messages are states, where a
  repeat is harmless. See "Duplicates" in NETWORK_ROUTING_PLAN.md.
- **Retain and QoS:**
  - readings and echoes: retained, QoS 1;
  - `set/` messages: not retained, QoS 1, so a sleeping node still gets them, but they don't replay
    at every subscribe;
  - discovery: not retained.

## Differences between this and the code

Items to resolve: either the rule changes, or the code does.

- **Arrival link (rule 5).** mDNS passes on only this node's own messages, which is stricter than
  rule 5. To apply rule 5, a message needs to record the link it arrived on. Today it records only
  the protocol (`MsgFromMQTT`, `MsgFromMDNS`), so MQTT and mDNS have to be marked as the same WiFi
  link. Until then, `System_MDNS::publishToPeer` is a separate path that sends a `set/` straight to
  a peer, as well as through the broker.
- **Relaying for a node below over mDNS (rules 6 and 24).** Not implemented. Today everything a peer
  sends is treated as downstream: it goes to this node's modules and to LoRa nodes below, never
  upstream. This is the "mDNS uplink" phase.
- **A node's own `set/#` at its peers (rule 25).** Not sent today. Only subscriptions to the peer's
  own topics go to a peer.
- **One message upstream per pass on a synchronous uplink (rules 1 and 21).** `sendOutgoingQueued`
  sends at most one message or subscription each time round `loop()` to an uplink that delivers
  before returning - ESP-NOW, LoRaMesher, and MQTT on ESP8266 (mDNS still gets them all). An MQTT
  QoS 1 publish waits for the broker's acknowledgement, ~500 ms, and sending the whole queue at once
  held `loop()` up for seconds - long enough that a gateway's ESP-NOW answers missed every prober.
  MQTT on ESP32 runs in a task of its own and takes up to `SYSTEM_MQTT_INFLIGHT` (2) at once
  (`docs/UPLINK_ASYNC_PLAN.md`).
- **LoRaMesher confirms on queueing (rule 11).** A frame counts as delivered once it is in
  LoRaMesher's own transmit queue, which does not say when, or whether, it went. Frames still there
  when the uplink switches are lost; `SYSTEM_LORAMESHER_TXQUEUE_MAX` (2) bounds that.
- **Relayed messages are urgent (rule 10).** A message relayed up from a node below goes up as
  urgent whatever it is, as the frame does not carry its class - so a node's descriptions can be
  ahead of the relay's own readings. Startup echoes are not capped either, only sent after readings.
- **Dropping subscriptions (rule 28).**
  - ESP-NOW drops a node after 30 minutes without hearing from it, LoRa after 2 hours (longer, for
    nodes that sleep an hour or more). Until then a node that has moved to another relay still has
    its subscriptions at the old one, so downstream messages may reach it both ways (accepted, Mitra
    2026-12-09: a repeat is harmless, and resubscribing on every move would cost more, on LoRa
    especially). A node that comes back is asked for its subscriptions with its first message (rule 27), but a `set/`
    sent while it was dropped is not kept for it.
  - Rewiring an input doesn't unsubscribe its old topic (TODO in `IN::wireFrom`).
  - There is no unsubscribe message on any link.

## Packet formats

What goes over each link. `system/frame.h`, `system/advert.h` and `system/mdns.cpp` are the code.

### The frame: ESP-NOW and LoRaMesher

One message as bytes, the same on both links (`frameEncode()` / `frameDecode()`):

```
<qos><retain><topic>:<payload>\0
```

- **qos**: one ASCII digit, `0` `1` `2` as for MQTT, for a frame going **up**; or `QOS_DOWNSTREAM`
  (12, so the byte is `<`) for a frame going **down**. This is the frame's direction. A receiver
  accepts a `<` frame only from its own relay or gateway (rule 37); anything else is upstream from a
  node below.
- **retain**: one ASCII digit, `0` or `1`.
- **topic**: the full topic path, `dev/lotus/esp-1234/sht/temperature`.
- **payload**: everything after the first `:`, to the NUL.

Example, a retained reading going up at QoS 1: `11dev/lotus/esp-1234/sht/temperature:21.5`.

A frame from outside the node is not trusted: shorter than 3 bytes, or longer than the link's
maximum, it is dropped; a missing NUL or `:` is tolerated (the whole body is then the topic).

Three topics are control frames, not messages:

| Topic | Direction | Payload |
|---|---|---|
| `subscribe` | up | The topic subscribed to |
| `resubscribe` | down | Empty: "send me your subscriptions again" (rule 27) |
| `route` | down | `<cost> <hops> <nodeid>` of the router's own route (rule 39) |

Nodes on older firmware need not understand an extended format - a mesh is all old or all new - so
the frame can grow (a flags field for signing, topic compression) without a version byte.

### The advertisement: ESP-NOW only

Binary, for finding a relay. It shares the link with frames and starts with `FIOT`, which no frame
does (a frame starts with a digit or `<`), so the first byte tells them apart (`advertIs()`).

```
probe        F I O T  version  kind  hash[4]                                10 bytes
answer/route F I O T  version  kind  hash[4]  cost hops capacity flags channel  15 bytes
```

- **kind**: `P` probe (broadcast by a node looking for a relay), `A` answer (a relay's unicast
  reply), `R` route (a relay telling nodes below that its cost changed).
- **hash**: FNV-1a, 32 bit, of the sender's `org/project`, little-endian - so a node only takes a
  relay in its own project.
- **cost**, **hops**: the sender's own route (255 = none); **capacity**: nodes it can still take
  (0 = full); **channel**: the WiFi channel it is on (0 = not known).
- **flags**: bit 0 relaying is on; bit 1 the sender has 802.11 LR.

### mDNS: an HTTP POST

To `SYSTEM_MDNS_ENDPOINT` (`/`) on the peer, form-encoded, with the sender's node id in the
`X-Frugal-Device` header:

```
name=<topic>&value=<payload>
```

`name=subscribe` (value: the topic) and `name=resubscribe` are the control messages. There is no
qos, retain or direction, so a peer takes everything as downstream. For the mDNS uplink
(`docs/NETWORK_ROUTING_PHASE3_PLAN.md`, section 5) the POST is to carry the frame instead, so mDNS
has direction, qos and retain as the other links do.

### MQTT

The topic and payload as they are, with MQTT's own qos and retain. No frame, and not JSON.

