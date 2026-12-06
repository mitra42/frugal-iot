# How messages are routed

Status: **reference**, started 2026-12-06. This is how routing is meant to work. When existing or new
code differs from it, flag the difference: either it is an exception to add here, or the code needs
changing. Rules name the code that implements them, checked against `main` at `9ca354f1`. Where
there's no code yet, or the code does something else, the rule points to "Differences".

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
- **Uplink:** a node's way upstream, over one link. One is active at a time, the one with the lowest
  route cost to the broker.
- **Router:** a node's side of a link facing nodes that use it as their uplink: **nodes below**.
- **Peer:** another node on a link this node is on, which is neither its uplink nor below it. For
  example, two nodes on the same WiFi, each with its own MQTT. A peer can become an uplink: when
  the WiFi loses its internet, a node with its own route, such as a LoRa node, is the best uplink
  left.

Example topology, used below: `broker - LoRa - A - mDNS - B - ESP-NOW - C`. A and B share a WiFi that
has lost its internet; A is a LoRa node; C is an ESP-NOW child of B.

## Message rules

The most general come first. A rule lower down overrides those it names.

| No | Rule | Implemented in |
|---|---|---|
| 1 | Upstream messages go out on the active uplink: the connected uplink with the lowest route cost to the broker | `System_Messages::sendOutgoingQueued` → `System_Message::queuedMessage` → `System_Messages::activeUplink`. See "Differences": the order is fixed today |
| 2 | Every upstream message a node sends, its own or relayed for a node below, is also looped back downstream (rule 3) | `System_Messages::send`, and `send(..., fromNode)` for relayed ones = `sendRemote` + `queueLoopback`. Exception: `OUT::sendWired` at QoS 2 does one or the other |
| 3 | Downstream messages go to every module on the node, including its routers and peer links | `System_Messages::queueIncoming` (MQTT, LoRaMesher, mDNS, captive portal, serial) and `queueLoopback` → `dispatchIncomingQueued` → `System_Message::dispatch` → `System_Frugal::dispatch` → each `System_Group::dispatch` |
| 4 | A router or peer link passes a message to every node that subscribed to it, except the node it came from (split horizon) | `System_Router::dispatch` (`match_topic`, skips `msg.fromNode`); queued and coalesced in `queueDownstream` |
| 5 | A message is never passed to a peer over the link it arrived on: the peer is assumed to have had it from that link directly. *Overrides 4* | See "Differences": mDNS passes on only this node's own messages (`System_MDNS::dispatch` checks `isLoopback()`), which is stricter |
| 6 | Messages from a node below, on any link, are relayed upstream (rule 1), after checking that they are in this org/project and that the node id is the one that address first claimed | `System_Router::upstreamFrom` → `relayPermitted` → `System_Messages::send(..., fromNode)`. LoRaMesher only so far: see "Differences" |
| 7 | A setting read from the file system is applied to its own module straight away. It is sent upstream (rule 1) only if it differs from the compiled default. *Overrides 3: own module only* | `System_Base::readConfigFromFS` (flag `MsgFromFS`); the module's `set/` handler echoes only on a change (`System_Message::maybeEcho`), and at boot "changed" means "not the default" |
| 8 | A sensor reading is sent (rules 1 and 2) only when it changes. A wired output also sends it as a `set/` to its target | `OUTfloat::set` etc. (`changed()`) → `System_Messages::send`; `OUT::sendWired` |
| 9 | A `set/` that changes a module's value is saved to the file system, unless it came from there. Readings arriving on a wired input are not saved | `System_Message::maybeWriteToFS` (skips `MsgFromFS`), via `maybeWriteToFSandEcho` in modules' `set/` handlers |
| 10 | Upstream messages that are not urgent must not hold up sensor readings: startup descriptions, startup echoes (rule 7), periodic discovery | Partly: `System_Group::discover` pauses while `SYSTEM_DISCOVERY_QUEUE_MAX` (8) messages are waiting, and resumes later, so it doesn't use memory queueing. See "Differences" |

## Subscription rules

| No | Rule | Implemented in |
|---|---|---|
| 20 | A node subscribes to its own `set/#`, and to the topic each wired input is wired from | `System_Messages::setup`; `IN::wireFrom` → `System_Messages::subscribe` |
| 21 | A subscription goes to the active uplink (rule 1), and waits until an uplink accepts it | `System_Messages::sendOutgoingQueued` → `queuedSubscribe`; accepted ones move to `subscriptions` |
| 22 | A subscription to the node's own topics, other than `set/#`, goes nowhere: the loopback (rule 2) serves it. *Overrides 21* | `System_Messages::subscribe` |
| 23 | A router remembers what each node below subscribed to, and subscribes upstream for it (once per topic). The topic must be in this org/project | `System_Router::subscribeFrom` (`subscribesUpstream` true), `subscribePermitted`; duplicates dropped in `System_Messages::subscribe` |
| 24 | A node using a peer as its uplink sends that peer all its subscriptions, including those of nodes below it. In the topology, B sends A its own `set/#` and C's. A, as B's uplink, subscribes upstream for them (rule 23) | See "Differences": not yet |
| 25 | To a peer that is not its uplink, a node sends only subscriptions to that peer's own topics (its wired inputs from that peer), and its own `set/#`. The peer does not subscribe upstream for it. *Overrides 23* | Topics of the peer: `System_MDNS::notifyPeersOfSubscription` and `System_Messages::subscribeViaMdns`; `System_Router_MDNS` has `subscribesUpstream` false. The `set/#` part: see "Differences" |
| 26 | A node resends all its subscriptions when its active uplink changes, or may have lost them | `System_Messages::reQueueSubscriptions`, called by LoRaMesher on a gateway change. Not yet on a change of uplink |
| 27 | A router or peer that may have lost a node's subscriptions asks for them again | Router: a node it holds no subscriptions for is asked to resubscribe (`System_Router` `resubscribePending`). mDNS: a new peer gets a `resubscribe` POST, and answers with `subscribeViaMdns` |
| 28 | A router drops a node's subscriptions when the node has gone | `System_Router::forgetNode`, called for mDNS when a peer is lost. See "Differences" for LoRa and rewiring |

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
- **Avoiding loops:**
  - **One uplink:** a node has one active uplink at a time, so the network is a tree.
  - **Route cost:** cost only rises away from the broker. A node never takes an uplink whose cost
    isn't lower than its own would be, so it can't take a node below it as its uplink. A node that
    loses its route advertises "no route" at once.
  - **No resending upstream:** a message that came from upstream is never sent upstream again. The
    only thing that goes back up is a module's echo of a changed value, on a different topic.
  - **Split horizon and arrival link:** a message never goes back to the node it came from (rule 4),
    nor to a peer over the link it arrived on (rule 5).
  - **Identity binding:** a node id belongs to the first address that claimed it (rule 6).
- **Duplicates are accepted.** A tree makes them rare, and almost all messages are states, where a
  repeat is harmless. See "Duplicates" in NETWORK_ROUTING_PLAN.md.
- **Retain and QoS:**
  - readings and echoes: retained, QoS 1;
  - `set/` messages: not retained, QoS 1, so a sleeping node still gets them, but they don't replay
    at every subscribe;
  - discovery: not retained.

## Differences between this and the code

Items to resolve: either the rule changes, or the code does.

- **Route cost (rule 1).** Today it's a fixed order: MQTT 0, LoRaMesher 1. Phase 1 makes it a cost
  that adds up along the path, and each uplink reports what's behind it. LoRaMesher's cost can't be
  fixed either: its gateway might itself be on GSM, so the gateway has to advertise its own cost
  over LoRa.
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
- **Non-urgent messages (rule 10).**
  - Startup descriptions: capped, not queued separately. Up to 8 can still be ahead of a reading in
    the same first-in-first-out queue.
  - Periodic discovery: not capped.
  - Startup echoes (rule 7): not capped. On LoRa (one message per ~14 s slot), a node with a few
    saved settings sends them all before its first reading.

  The fix should apply settings to modules at once, which is local and needs no queue, and send
  only the echoes upstream as non-urgent, without queueing them all in memory. To decide later:
  better fixes may come with Phase 1.
- **Coalescing a shared topic.** `System_Messages::sendRemote` matches on topic alone. So a gateway
  relaying discovery for two nodes at once (`dev/lotus` = `C`, then `dev/lotus` = `D`) replaces C's
  with D's, and C's is lost.
- **Resending on an uplink change (rule 26).** Only LoRaMesher calls `reQueueSubscriptions`.
  Phase 1's uplink choice will call it on every change.
- **Dropping subscriptions (rule 28).**
  - LoRa never drops a node's subscriptions.
  - Rewiring an input doesn't unsubscribe its old topic (TODO in `IN::wireFrom`).
  - There is no unsubscribe message on any link.
