# How messages are routed

Status: **reference**. This is how routing works and is meant to work, and why. When existing or new
code differs from it, flag the difference: either it is an exception to add here, or the code needs
changing. Rules name the code that implements them. Where the code falls short of a rule, the rule
points to "Known limits".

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
  the way (MQTT 1, mDNS 1, ESP-NOW 2, LoRa 10 per LoRa hop), or 255 for no route. `SYSTEM_COST_*` in
  `system/uplink.h`.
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
router for nodes below it on any of its links, and for peers that subscribe to it on mDNS. The table is
what the code does, except the rows marked **Planned** or **Maybe**. "How each link works" below has
the details.

| Path | Cost | Used for | When |
|---|---|---|---|
| **Loopback** | - | A message from one module to another on the same node | Always. It is also how a message relayed up from a node below reaches a subscriber on another node below, with no broker |
| **MQTT over WiFi** | 1 | Uplink, straight to the broker | Whenever the node's WiFi is connected and the broker is reachable. Being the cheapest, nothing else is used as an uplink while it works |
| **ESP-NOW** | 2 + the relay's | Uplink through a nearby relay; and relaying for nodes below | A node with no cheaper route searches for a relay (not in the first 20 s after boot, while MQTT may still come up), and drops it once it has a cheaper way up. Range of tens of metres. Suits `Power_Deep` leaves: no AP to join. A node relays if it is `Power_Loop`, or `espnow/relay` says so. ESP32 only, `SYSTEM_ESPNOW_WANT` |
| **802.11 LR** | 2 (as ESP-NOW) | Not a separate path: ESP-NOW frames at the LR rate | With `SYSTEM_WIFI_LR_WANT` (off by default), to peers known to have LR. Reached a quarter to a half further than 1 Mbps on Heltec V3s, lossily |
| **LoRaMesher** | 10 per LoRa hop to the gateway + the gateway's | Uplink through a LoRa gateway; and being the gateway for nodes below | Boards with a LoRa radio and the LoRaMesher build. Long range (hundreds of metres, more in the open), little bandwidth. A gateway is a node on MQTT; LoRaMesher picks the nearest (hops and link quality), and every gateway's own cost is the same |
| **mDNS** | 1 + the peer's | Peers on the same WiFi, as UDP datagrams of frames, each acknowledged: each sends the others what they subscribed to, e.g. an LCD node showing another's readings without internet; and a peer as an uplink, relaying for the nodes that use it as theirs | Whenever the WiFi is connected. A peer offers its route in its mDNS TXT record (`cost`, `hops`) - never one it learned over mDNS - and a node with nothing cheaper goes up through the cheapest: for a WiFi with no internet, where a peer has another route (say a LoRa node, A in the example above), and the nodes are not in ESP-NOW range of each other. `System_Router_MDNS`, `System_Uplink_MDNS`. ESP32 only, `SYSTEM_MDNS_WANT` |
| **GSM** | 20 | **Planned**: an MQTT uplink over a cellular modem | Where there is no WiFi and no LoRa gateway in range. Waiting on hardware |
| **BLE** | - | **Maybe**, only if a need turns up that the others leave | |
| **Captive portal** (the node's AP) | - | A phone or laptop to the node: settings, `/status` | Always up. Not a path between nodes (see "Decisions") |

mDNS and ESP-NOW are not alternatives between peers. Two nodes on the same WiFi with MQTT do not use
ESP-NOW between themselves; they use mDNS whenever one subscribes to something the other has. As
uplinks the two are alternatives, chosen by cost like the rest.

## Message rules

The most general come first. A rule lower down overrides those it names.

| No | Rule | Implemented in |
|---|---|---|
| 1 | Upstream messages go out on the active uplink: the connected uplink with the lowest route cost to the broker (rules 30-32 say how it is chosen) | `System_Messages::sendOutgoingQueued` → `System_Uplink::send` on `System_Messages::activeUplink`, chosen in `System_Messages::chooseUplink` |
| 2 | Every upstream message a node sends, its own or relayed for a node below, is also looped back downstream (rule 3) | `System_Messages::send`, and `send(..., fromNode)` for relayed ones = `sendRemote` + `queueLoopback`. Exception: `OUT::sendWired` at QoS 2 does one or the other |
| 3 | Downstream messages go to every module on the node, including its routers | `System_Messages::queueIncoming` (MQTT, LoRaMesher, mDNS, captive portal, serial) and `queueLoopback` → `dispatchIncomingQueued` → `System_Message::dispatch` → `System_Frugal::dispatch` → each `System_Group::dispatch` |
| 4 | A router passes a message to every node that subscribed to it, except the node it came from (split horizon) | `System_Router::dispatch` (`match_topic`, skips `msg.fromNode`); queued and coalesced in `queueDownstream` |
| 5 | Nothing that came over WiFi - from MQTT, or from a peer over mDNS - is passed on over mDNS: the peer is on the same WiFi, so has had it directly. Except from MQTT to a node that goes up through this one, which has no working connection of its own. The same for subscriptions: one from a peer is not sent on over WiFi - not to the other peers, which it sent it to itself, and not up an MQTT or mDNS uplink - unless the peer goes up through this node; then it goes up whatever the uplink. *Overrides 4, 23 and 24* | Messages: `System_Router_MDNS::passesOn`, called by `System_Router::dispatch`; "goes up through" is `below()`: the node has claimed a node id (rule 6). Subscriptions: marked `MsgFromMDNS` (`subscribeFlags`); not sent to peers by `attemptMdns` and `subscribeViaMdns`; not sent up an uplink whose `overWiFi()` is true unless `System_Router_MDNS::heldForBelow`, in `System_Messages::sendOutgoingQueued`; a node newly going up through us re-queues the subscriptions (`System_MDNS::handleFrame`) |
| 6 | Messages from a node below, on any link, are relayed upstream (rule 1), after checking that they are in this org/project and are not this node's own id come back round a loop. The node id is recorded as the sending address's: one address may claim several - a relay speaks for the nodes below it - and a node id belongs to the last address to claim it, so a node that changes relay is relayed at once through the new one. Forgetting the address releases them | `System_Router::upstreamFrom` → `relayPermitted` → `System_Messages::send(..., fromNode)`. LoRaMesher, ESP-NOW and mDNS. On mDNS a peer advertising a route of its own (in its TXT record) has gone elsewhere without saying, so its claims are released (`System_Router_MDNS::releaseClaims`) |
| 7 | A setting read from the file system is applied to its own module straight away. It is sent upstream (rule 1) only if it differs from the compiled default. *Overrides 3: own module only* | `System_Base::readConfigFromFS` (flag `MsgFromFS`); the module's `set/` handler echoes only on a change (`System_Message::maybeEcho`), and at boot "changed" means "not the default" |
| 8 | A sensor reading is sent (rules 1 and 2) only when it changes. A wired output also sends it as a `set/` to its target | `OUTfloat::set` etc. (`changed()`) → `System_Messages::send`; `OUT::sendWired` |
| 9 | A `set/` that changes a module's value is saved to the file system, unless it came from there. Readings arriving on a wired input are not saved | `System_Message::maybeWriteToFS` (skips `MsgFromFS`), via `maybeWriteToFSandEcho` in modules' `set/` handlers |
| 10 | Upstream messages that are not urgent must not hold up sensor readings: startup descriptions, startup echoes (rule 7), periodic discovery | `System_Priority` (`system/message.h`): `outgoing` is kept in priority order - urgent, normal (echoes), background (descriptions, startup echoes) - passed to `send()` by the sender, urgent by default; a non-urgent one goes after the urgent ones queued before it, so they cannot starve it (`urgentBeforeNext`). `SYSTEM_DISCOVERY_QUEUE_MAX` (8) still pauses discovery, to bound memory. See "Known limits" for relayed messages |
| 11 | A message leaves the upstream queue only when its uplink confirms it. One not confirmed - failed, timed out, or its uplink switched away from or disconnected - goes back to the front of its priority for whichever uplink is active, unless a newer value of the topic has been queued meanwhile. A confirmation that arrives after that is ignored, so the message may go twice ("Duplicates are accepted") | `System_Messages::inFlight`: `System_Uplink::send` returns `SEND_DONE` (delivered already: ESP-NOW, LoRaMesher, mDNS, MQTT on ESP8266) or `SEND_IN_FLIGHT` (MQTT on ESP32, in its own task); `confirmed` → `applyConfirmations`, `checkInFlight` (`confirmTimeoutMs`) → `putBack`. See "Known limits" for LoRaMesher |

## Subscription rules

| No | Rule | Implemented in |
|---|---|---|
| 20 | A node subscribes to its own `set/#`, and to the topic each wired input is wired from | `System_Messages::setup`; `IN::wireFrom` → `System_Messages::subscribe` |
| 21 | A subscription goes to the active uplink (rule 1), and waits until an uplink accepts it | `System_Messages::sendOutgoingQueued` → `System_Uplink::send`; accepted ones move to `subscriptions`, and come back to `outgoing` if not confirmed (rule 11) |
| 22 | A subscription to the node's own topics, other than `set/#`, goes nowhere: the loopback (rule 2) serves it. *Overrides 21* | `System_Messages::subscribe` |
| 23 | A router remembers what each node below, or peer, subscribed to, and subscribes upstream for it (once per topic). The topic must be in this org/project | `System_Router::subscribeFrom`, `subscribePermitted`; duplicates dropped in `System_Messages::subscribe` |
| 24 | On mDNS a subscription goes to every peer, not only the uplink: the node's own, and those it makes for nodes below (rule 23). In the topology, B sends A its own `set/#` and C's, and A subscribes upstream for them over LoRa. A peer that only subscribes is told routes (rule 33) and ignores them (rule 37) | `System_Message::attemptMdns` → `System_MDNS::subscribeToPeers`, alongside the uplink; one a peer does not acknowledge is retried each cycle until it gets through or the peer is lost (`System_MDNS::unsent`); a repeat is dropped by `System_Router::subscribeFrom` and `System_Messages::subscribe` |
| 26 | A node resends all its subscriptions when its active uplink changes, or may have lost them | `System_Messages::reQueueSubscriptions`, called by `chooseUplink` on a switch, by LoRaMesher on a gateway change, and by ESP-NOW on taking a relay or when the relay asks (`resubscribe`) |
| 27 | A router or peer that may have lost a node's subscriptions asks for them again | Router: a node it holds no subscriptions for is asked to resubscribe by its first message, or any discovery packet (`System_Router::upstreamFrom`, `resubscribePending`). mDNS: a node sends each peer it finds - by its own query, or because the peer sent it a frame - all its subscriptions and a `resubscribe` (`System_MDNS::onNewPeer`, `heardFrom`), and answers a peer's `resubscribe` with all its subscriptions (`System_Messages::subscribeViaMdns`), at the address the request came from. Sending as well as asking is needed: a peer that did not notice this node restart holds its old subscriptions, which a reflash or rewire changes |
| 28 | A router drops a node's subscriptions when the node has gone | `System_Router::forgetNode`, called for mDNS when a peer is lost, by ESP-NOW for a node below not heard from for `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS` (30 min; `expireChildren`), and by LoRaMesher after `SYSTEM_LORAMESHER_NODE_TIMEOUT_MS` (2 hours; `System_Router::expireNodes`). See "Known limits" for rewiring |

## Route rules

How a node picks its uplink, and what it tells the nodes below it. "Decisions" has the reasons.

| No | Rule | Implemented in |
|---|---|---|
| 30 | A node's cost through an uplink is that link's cost plus the cost of the route behind it: the relay's or gateway's own cost. If there is no route behind it, or the sum would reach 255, it is 255 | `routeCost()` in `system/uplink.h`; each uplink's `cost()` |
| 31 | The active uplink is the connected one with the lowest cost, a tie going to the one added first. An uplink with no route (255) is used only when nothing with a route is connected: it still reaches the node it is linked to (the LCD case) | `System_Messages::chooseUplink` |
| 32 | A cheaper uplink takes over only once it has been cheaper for `SYSTEM_UPLINK_SWITCH_MS` (30 s). Losing the active one, or its route, switches at once, but nothing costlier than the route just lost is taken for `SYSTEM_UPLINK_HOLDDOWN_MS` (5 s), long enough for nodes below to hear there is no route through here. *Overrides 31* | `System_Messages::chooseUplink` (`holdingDown`) |
| 33 | A router tells each node below its own cost, hops and nodeid (`route` = `<cost> <hops> <nodeid>`), when it first hears from it and again whenever any of them changes. A node that loses its route says so at once. A LoRa node not yet told takes its gateway to be on MQTT, so a gateway gives up the gateway role `SYSTEM_LORAMESHER_MQTTWAIT` (3 s) after losing MQTT | `System_Router::loop` (`routeTold`); ESP-NOW sends it as a route advert, LoRaMesher and mDNS as a `route` frame; mDNS also puts cost and hops in its TXT record |
| 34 | A node takes a relay only if the relay's cost is lower than the node's own would be without it, or the node has no route at all. Of several, the lowest cost wins, then the strongest signal. It searches whenever it has no relay and a relay could be cheaper than its route; if it has nodes below and a route, only every `SYSTEM_ESPNOW_RESEARCH_MS` (10 min) | `advertChooseRelay` (`system/advert.cpp`), given `System_ESPNow::ownCostWithoutUs`; `wantSearch` |
| 35 | A relay answers a probe from any node of its project, unless it is not relaying, is full, is itself searching, or the probe is from the relay it is going up through. *With 34, this is what stops two nodes with no route choosing each other* | `System_ESPNow::handleAdvert` (`ADVERT_PROBE`) |
| 36 | A node drops its relay when `SYSTEM_ESPNOW_FAILS` (5) sends in a row get no ack over at least `SYSTEM_ESPNOW_FAIL_MS` (3 s), when the relay starts sending up through it (a loop of two), when the relay says it is not relaying for it (rule 36a), or once it has a cheaper way up without it. It then searches again | `System_ESPNow::relayFailed`, `handle`, `handleAdvert` (`ADVERT_ROUTE`), `dropRelayIfNotNeeded` |
| 36a | A relay that will not take a node's frame - not relaying, or full - tells it so, with a route advert whose relaying flag is clear. When relaying is switched off, it tells every node below and forgets them. *Needed because ESP-NOW acks a frame in the radio, so a refused node would otherwise see no failure* | `System_ESPNow::refuse`, `dropChildren` |
| 37 | A `route` is acted on only from the node's own relay, gateway or uplink peer: from anyone else it would change the node's cost, and so its choice of uplink. `resubscribe` is answered for any node the node sends its subscriptions to: its relay or gateway, or on mDNS any peer (rule 24). Downstream data frames are accepted from anyone, on every link: they only go down, so cannot loop, and no node is kept from sending them anyway until messages are signed | `System_ESPNow::handle` (`fromRelay`; ESP-NOW's route is an advert, `handleAdvert`); `System_LoraMesher::processReceivedPacket` (`gatewayNodeAddress`); `System_MDNS::handleFrame`. See "Decisions": minimize rules |
| 38 | A router refuses a topic that claims to be from its own node: such a message has been round a loop. *Adds to 6* | `System_Router::relayPermitted` |
| 39 | A node publishes its active uplink, cost and hops (`frugal_iot/uplink`, `cost`, `hops`, retained) once it has an uplink, and again whenever they change | `System_Messages::publishRoute` |

On ESP-NOW a node finds a relay by sending a probe on each channel in turn and listening for answers;
the relay's answer carries its cost, hops, channel and room for more nodes. Only nodes that relay
answer: by default those on `Power_Loop`, as the other power modes turn the radio off, and
`set/espnow/relay` overrides it. A relay with nodes below it refuses any sleep that turns its radio
off, and a node refuses to sleep in the middle of a search. On mDNS the same: a node refuses any sleep
that turns the WiFi off while a node goes up through it - not for a peer that only subscribed.

## How the rules combine

- **A `set/` to a peer.** A control on A is wired to `dev/lotus/B/set/relay/on`. It goes upstream
  (rule 1) and loops back (rule 2) to A's mDNS router. B sent A its `set/#` (rule 24), so A passes it
  to B (rule 4).
- **A broker message is not doubled.** With internet on the WiFi, a `set/` for B from the dashboard
  reaches A over MQTT. A does not pass it to B over mDNS (rule 5). B gets it directly.
- **The topology, WiFi without internet.** B's best uplink is A over mDNS (rule 1), so B sends A its
  subscriptions and C's (rule 24). A subscribes upstream for them over LoRa (rule 23). A message for
  B or C from the broker comes over LoRa, not WiFi, so rule 5 does not hold it back. A message for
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
  - **Split horizon, and WiFi:** a message never goes back to the node it came from (rule 4), and
    nothing that came over WiFi goes out over mDNS (rule 5).
  - **Own id refused:** a router refuses its own node id coming back up from below (rule 6).
- **Subscriptions go one step across the WiFi.** A peer's subscription is held by every peer, and
  goes up only from those whose uplink is not the WiFi (rule 5) - so a peer on LoRa serves it, and a
  peer on MQTT does not subscribe to it a second time.
- **Duplicates are accepted.** A tree makes them rare, and almost all messages are states, where a
  repeat is harmless. The exception is an event such as a button click, where a repeat is a second
  click: it needs a sequence number at the application layer, not suppression in the network. Not
  suppressed either: the gateway's own structural duplicate, a message that reaches a subscriber
  both by loopback and as the broker's echo.
- **Retain and QoS:**
  - readings and echoes: retained, QoS 1;
  - `set/` messages: not retained, QoS 1, so a sleeping node still gets them, but they don't replay
    at every subscribe;
  - discovery: not retained.

## How each link works

### The structure

Each link is a `System_Base` module holding a `System_Uplink` (its way up), a `System_Router` (its
side facing nodes below), or both - plain member classes, no multiple inheritance. Modules never call
an uplink directly: everything goes through `System_Messages`, which owns the queues and picks the
active uplink. A router keeps one `Node` record per link address, with the node ids it has claimed
and its subscriptions; records are never freed while the router exists, only emptied by
`forgetNode()`. A failed send down rests that node for `SYSTEM_ROUTER_DOWN_RETRY_MS` (10 s), or until
it is heard from, with the rest of its queue waiting behind it, so a sleeping or rebooting node costs
one failed send, not one per `loop()`. `SYSTEM_ROUTER_DOWNSTREAM_MAX` (16) bounds the queue down.

`SYSTEM_ROUTER_DEBUG` prints routing events: a node moving address, a peer gaining a route of its own,
the mDNS uplink peer chosen or dropped, a loop of two dropped, control frames ignored.

### ESP-NOW

- **Finding a relay** is a probe on each channel 1-13 in turn, listening `SYSTEM_ESPNOW_PROBE_WINDOW_MS`
  (200 ms) on each - under 3 s a search. With the station connected only its channel is searched,
  for `SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS` (2 s), which also covers an answerer with a slow `loop()`.
  Relays answer after a random 0-`SYSTEM_ESPNOW_ANSWER_JITTER_MS` (50 ms), so answers do not collide.
- **When:** not in the first `SYSTEM_ESPNOW_STARTUP_MS` (20 s) after boot, while MQTT may still come
  up; then whenever rule 34 says so, every `SYSTEM_ESPNOW_RESEARCH_MS` (10 min) for a node with nodes
  below and a route.
- **Dropping a relay:** `SYSTEM_ESPNOW_FAILS` (5) unacked sends over at least `SYSTEM_ESPNOW_FAIL_MS`
  (3 s), or rule 36. A send waits up to `SYSTEM_ESPNOW_SEND_TIMEOUT_MS` (50 ms) for the radio's ack.
- **Capacity:** ESP-NOW v2 frames up to 1470 bytes; the driver allows 20 peers, and a relay takes
  `SYSTEM_ESPNOW_CHILDREN_MAX` (10) nodes below. A full relay still answers a node already below it,
  so a node that restarts or is reflashed gets its slot back instead of waiting 30 min for it to
  expire.
- **Power:** relaying defaults to `Power_Loop` nodes, as the other modes turn the radio off;
  `espnow/relay` overrides. A `Power_Deep` leaf keeps its relay and channel in RTC memory and sends
  to it at once on waking, without searching.
- Nodes below expire after `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS` (30 min) of silence.

### 802.11 LR

ESP-NOW frames at Espressif's long-range rate, `SYSTEM_ESPNOW_LR_RATE` (500 kbps), with
`SYSTEM_WIFI_LR_WANT` (off by default). Not a separate link: the cost stays 2.

- LR is set on the **station interface only**, never the AP (phones and laptops cannot join an LR
  AP), and in every station protocol bitmap **at every boot**, as the bitmap persists in NVS.
- Frames go at LR only to peers that advertise it (`SYSTEM_ADVERT_FLAG_LR`, flags bit 1); everyone
  else is sent to at the ordinary rate, so a mixed network works. Probes go at both rates.
- An LR send waits up to `SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS` (150 ms).
- Not on the ESP32-C2, which has no LR.
- Measured on Heltec V3s: 1 Mbps solid to 45 paces; LR 16-53% delivery at 60-75 paces and gone by 90 -
  so about a quarter to a half further, lossily. 500K did as well as 250K, so the faster one is used.

### LoRaMesher

- A board is a LoRa **gateway** only while it is on MQTT itself (`checkRole()`), so every gateway's
  own cost is the same (1). LoRaMesher picks the gateway, by `CalculateRouteCost(hops, link quality)`,
  and picks one network manager when a mesh has several gateways; our cost then adds 10 per LoRa hop
  to it (`gatewayMeshHops`).
- A frame counts as sent once it is in LoRaMesher's own transmit queue, which holds at most
  `SYSTEM_LORAMESHER_TXQUEUE_MAX` (2) of ours (see "Known limits").
- Throughput is what limits a LoRa chain: about one data frame per ~14 s per node, shared between its
  own messages and those it relays. Coalescing keeps the queue bounded; after a restart a relayed
  reading can wait minutes.
- Nodes below expire after `SYSTEM_LORAMESHER_NODE_TIMEOUT_MS` (2 h), for nodes that sleep long.
- Measured on a walk: LoRa reached 360 paces where ESP-NOW reached 30, and a node that lost its
  ESP-NOW relay was going up over LoRa about 17 s later.
- LoRaMesher 1.0.0 and 2.0.0 have different wire protocols: every LoRa node in a mesh must be built
  against the same one.

### mDNS

- **Finding peers:** an mDNS query for `_frugaliot._udp`; a peer's hostname is its node id. A peer is
  lost only after `SYSTEM_MDNS_MISSES` (3) queries in a row miss it (about one query in 18 misses a peer
  that is there), or after `SYSTEM_MDNS_FAILS` (3) unacknowledged sends.
- **The TXT record** carries the node's route, `cost` and `hops`: 255 when it has none or goes up
  through mDNS itself, so peers never route through each other in a circle. A peer on firmware with
  no `cost` is never chosen. How fast a peer sees a route change is the ESP-IDF mDNS cache's
  re-query time.
- **Choosing the uplink peer:** the cheapest with a route; the current one is kept unless another is
  strictly cheaper. A switch of peer while mDNS is the active uplink resends all subscriptions. While
  in use, its cost follows its `route` frames. An upward data frame from the peer we go up through is
  a loop of two, and is dropped.
- **Subscriptions** go to every peer (rule 24). One a peer did not acknowledge is kept in
  `System_MDNS::unsent` and retried each `periodically()`, one try per peer per pass, until it gets
  through or the peer is lost.
- Every frame is acknowledged within `SYSTEM_MDNS_ACK_MS` (200 ms) - median 6 ms on the bench, against
  216 ms when frames were HTTP POSTs. `SYSTEM_MDNS_DEBUG` prints each send's time.
- ESP32 only.

### MQTT, and the upstream queue

- **On ESP32 MQTT runs in a task of its own**, "mqtt" (`SYSTEM_MQTT_TASK`, unless
  `SYSTEM_MQTT_SYNCHRONOUS`). The task owns the client: enrolment, connect and backoff, publish and
  subscribe. `System_Uplink_MQTT::send()` hands it a job on a FreeRTOS queue `SYSTEM_MQTT_INFLIGHT` (2)
  long - one being sent, one waiting - and returns `SEND_IN_FLIGHT`; the task confirms each.
  `connected()` is a flag the task keeps, so nothing else touches the client.
- The task waits `SYSTEM_MQTT_TIMEOUT_MS` (5 s) for a PUBACK; a synchronous build keeps
  arduino-mqtt's 1 s, as there every millisecond stalls `loop()`.
- **ESP8266** has no task and stays synchronous: one QoS 1 publish, ~500 ms, per `loop()`.
- An unconfirmed message goes back after `SYSTEM_UPLINK_CONFIRM_MS` (10 s) (`confirmTimeoutMs()`).
  `outgoingCount()` includes what is in flight, so discovery's backpressure and `okToSleep()` wait for
  it.
- **Priority** (`System_Priority`, rule 10): urgent - readings, wired `set/`s, subscriptions, `route`,
  `frugal_iot/uplink`/`cost`/`hops`; normal - echoes of a `set/` received while running; background -
  descriptions, periodic discovery, startup echoes. Urgent and non-urgent take turns, as a noisy
  reading changes every cycle and on LoRa would otherwise fill the link alone.
- `SYSTEM_FRUGAL_LOOP_DEBUG` prints the longest `loop()` pass and slowest module every 10 s.

### Enrolment for relays

The broker lets a node publish only its own subtree, unless it enrolled with `lora:true`, which puts
it in `<org>-gateways`. A relay publishes what it relays under its own account, so the firmware sends
`lora:true` for any build that can relay: `SYSTEM_LORAMESHER_WANT`, `SYSTEM_ESPNOW_WANT` or
`SYSTEM_MDNS_WANT` (`mqtt.cpp`). That is nearly every ESP32 build, so nearly every node may publish
anywhere in its organization - to revisit with signing. The node records which kind of build its
credential was issued to (`relay` in LittleFS). A build that can relay, holding a credential issued
to one that could not - or one stored before this was recorded - enrols again once, with its current
password as proof (`reenrolForRelay()`). Without that, a node given mDNS or ESP-NOW by OTA acks what
nodes below it send and the broker silently drops it (seen 2026-12-12: a Sonoff, enrolled
before, became the mDNS uplink for D and F). If the reply is lost the node needs `resetnode`.

## Decisions

Each with its reason. Options that were considered and rejected are not kept here.

- **A tree, one uplink at a time.** Loops are avoided by structure, not detected afterwards.
- **Hysteresis on switching (rule 32).** Without it a node near the edge of two links flaps between
  them, resending its subscriptions each time.
- **Relays found by probe and answer, not a vendor element in the AP's beacon.** The WiFi driver
  hides any element with Espressif's OUI, and the project has no OUI of its own.
- **No relaying through the AP.** An ESP32 has one station interface, the captive portal's DNS
  answers everything, each AP is its own subnet, an AP takes few clients, and an AP cannot sleep.
- **No ESP-NOW encryption.** Only 6 encrypted peers are allowed, and it would need a project-wide key
  on every node. Forging is for signing (SEC-5).
- **LR off by default, at 500K.** It helps only where both ends have it and the gain is lossy; 250K
  went no further.
- **Identity binding: last claimant wins (rule 6).** Binding a node id to the first address that
  claimed it lost every message from a node that changed path, for up to 30 min on ESP-NOW or 2 h on
  LoRa, to stop only one narrow forgery. Binding is for routing and `/status`, not security.
- **No unsubscribe, path changes left to timeouts (rule 28).** Unsubscribes are rare (a rewired input,
  a moved node), what is left behind is duplicate states, and a notification plus resubscribe on
  every move would cost more LoRa airtime than it saves.
- **No hop limit** until a loop is seen. Route cost stops loops; the chains in use are 2-4 hops.
- **Minimize rules.** No exception without a concrete harm it prevents, as each one makes a mixed
  network harder to reason about. So downstream data frames are accepted from anyone on every link
  (rule 37); only `route` (which would change our cost) and `resubscribe` must come from our uplink.
- **One router on mDNS.** A `subscribe` means the same on every link, peers included; rule 5 and
  split horizon stop loops. Two exceptions: rule 5 does not hold back from a node that goes up
  through us, and only such nodes keep our WiFi awake.
- **mDNS costs 1**, as MQTT: a LAN hop. So a relay with its own internet beats a peer going out over
  LoRa.
- **mDNS frames as UDP datagrams, not HTTP POSTs.** mDNS only finds the peers; a POST was 8-10 packets
  and a fifth of a second of blocked `loop()` per message.
- **MQTT in a task, not ESP-IDF's esp-mqtt.** One MQTT implementation for both chips, and our own
  in-flight list keeps priority and lets a message move to another uplink; esp-mqtt's outbox would
  resend it after we had switched.
- **The LoRa gateway is LoRaMesher's choice.** It already chooses by hops and link quality, and as only
  MQTT-connected boards are gateways, their own costs are equal.

## Known limits

- **One message upstream per pass on a synchronous uplink (rules 1 and 21).** ESP-NOW, LoRaMesher, and
  MQTT on ESP8266 or with `SYSTEM_MQTT_SYNCHRONOUS`, deliver before returning, so `sendOutgoingQueued`
  sends one to them per `loop()` (subscriptions to mDNS peers are not held back). An ESP-NOW send still
  holds the main task up to 50 ms (150 at LR).
- **LoRaMesher confirms on queueing (rule 11).** LoRaMesher does not say when, or whether, a frame
  went. Frames still in its queue when the uplink switches are lost - at most 2.
- **Relayed messages are urgent (rule 10).** The frame does not carry the class, so a node's
  descriptions can go ahead of its relay's own readings. Startup echoes are not capped either, only
  sent after readings.
- **Left behind on a path change (rule 28).** A node that moves keeps its subscriptions at the old
  relay until that relay forgets it (30 min ESP-NOW, 2 h LoRa), so it may get downstream messages
  twice. The subscriptions a live relay passed up for it stay at the gateway for good. A `set/` sent
  while a node was dropped is not kept for it.
- **Rewiring an input doesn't unsubscribe its old topic** (TODO in `IN::wireFrom`); it receives and
  ignores it until the node restarts. Likewise an MQTT subscription a node made for a peer that went up
  through it.
- **Rule 5 covers only WiFi.** Downstream from a LoRa or ESP-NOW uplink also goes over mDNS to a peer
  that has it over MQTT.
- **A relay at cost 255** is taken when there is nothing else, as rule 31 allows.
- **The OTA check** (an HTTPS request, ~3.7 s) still blocks the main task.

## Future

- **GSM:** an MQTT uplink over a cellular modem, cost 20. Waiting on hardware.
- **BLE:** only if a need turns up that the other links leave.
- **Signing** (SEC-5). Then revisit `lora:true` enrolment and identity binding.
- **Upstream subscriptions that expire** unless refreshed, if the ones left at a gateway after a path
  change show up as wasted LoRa airtime - rather than an unsubscribe.
- **A hop limit** (`SYSTEM_ROUTER_MAX_HOPS`), if a loop is ever seen.
- **Asynchronous ESP-NOW sends**, if a relay with many nodes below needs it; the OTA check could move
  to the MQTT task, which already makes the other blocking HTTPS request (enrolment).

The dashboard draws the network as a tree from each node's `frugal_iot/uplink` (`<link> <parent>`,
`MQTT <broker>` or `none`), in `frugal-iot-client` (`network.js`).

On MQTT the parent is the broker's host name, unless the broker says otherwise: a Pi bridging to
production publishes, retained, `<org>/<project>/route` = `<cost> <hops> <name>` (as a `route`
frame), e.g. `0 1 bridge-lotusgl`, and a node connected to it reports `MQTT bridge-lotusgl` with
its hops plus 1. Three levels, so no bridge pattern carries it up. The node subscribes on every
connection, directly on the client so it never goes up another uplink. See
`frugal-iot-server/docs/BRIDGE_NETWORK_PLAN.md`.

## Packet formats

What goes over each link. `system/frame.h`, `system/advert.h` and `system/mdns.cpp` are the code.

### The frame: ESP-NOW, LoRaMesher and mDNS

One message as bytes, the same on every link (`frameEncode()` / `frameDecode()`):

```
<qos><retain><topic>:<payload>\0
```

- **qos**: one ASCII digit, `0` `1` `2` as for MQTT, for a frame going **up**; or `QOS_DOWNSTREAM`
  (12, so the byte is `<`) for a frame going **down**. This is the frame's direction. A receiver
  takes a `<` frame as downstream from anyone, except for the control frames `route` and
  `resubscribe` (rule 37); anything else is upstream from a node below - or, for `subscribe` on
  mDNS, from a peer.
- **retain**: one ASCII digit, `0` or `1`.
- **topic**: the full topic path, `dev/lotus/esp-1234/sht/temperature`.
- **payload**: everything after the first `:`, to the NUL.

Example, a retained reading going up at QoS 1: `11dev/lotus/esp-1234/sht/temperature:21.5`.

A frame from outside the node is not trusted: shorter than 3 bytes, or longer than the link's
maximum, it is dropped; a missing NUL or `:` is tolerated (the whole body is then the topic).

Three topics are control frames, not messages:

| Topic | Direction | Payload |
|---|---|---|
| `subscribe` | up | The topic subscribed to. On mDNS, to every peer (rule 24) |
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

### mDNS: a UDP datagram per frame

To `SYSTEM_MDNS_PORT` (4242) on the peer, which advertises `_frugaliot._udp` on that port:

```
F<seq> <sender nodeid> <qos><retain><topic>:<payload>
```

`seq` is a decimal count kept by the sender. The peer answers `A<seq>` as soon as it has the
datagram, before handling it, and the sender waits up to `SYSTEM_MDNS_ACK_MS` (200) for that - so a
send that is not acknowledged counts as failed, and is retried as a failed send on any link is. A
lost acknowledgement means a frame arrives twice: a repeated subscription is dropped, and a repeated
message is published twice, as MQTT's QoS 1 allows. The frame's closing NUL is left off, as the
datagram has a length; a frame is at most `SYSTEM_MDNS_MAXFRAME` (1400) bytes, so the datagram is
never fragmented. Anything else arriving on the port is ignored. A node advertises its own route in
its mDNS TXT record as `cost` and `hops`, 255 when it has none or its route is through mDNS.

### MQTT

The topic and payload as they are, with MQTT's own qos and retain. No frame, and not JSON.

