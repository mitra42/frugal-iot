# Networking Phase 3 - multi-hop across mixed links - detailed plan

Status: **decisions taken 2026-12-09** (Mitra's answers are under "Decisions" at the end and are
applied in each section). **Step 1 (identity binding) done** on branch `network-routing-phase3`,
2026-12-09: tested on a C3 and on hardware - see the results under section 6. **Step 2 (mDNS uplink)
done** on the same branch, 2026-12-10: tested on hardware (C3 - mDNS - Heltec - LoRa - gateway) and
the on-board tests (56/58; the two `test_battery` failures are the C3 having a battery fitted) - see
"As built" under section 5 and the results under section 6. **mDNS became one router** the same day
(decision 9, "One router" under section 5) - tested on hardware (C3 - mDNS - D - LoRa - gateway); the on-board suites compile but were not run. It builds on Phases 0-2
([NETWORK_ROUTING_PLAN.md](NETWORK_ROUTING_PLAN.md)) and on uplink-async
([UPLINK_ASYNC_PLAN.md](UPLINK_ASYNC_PLAN.md)), all merged to `main`.

Throughout, **"now"** means `main` on 2026-12-09, and **"after"** means at the end of this phase.

## Aim

The overall plan's Phase 3 is "hop counts end to end, loop prevention, path-change cleanup,
topology publishing and dashboard". Some of that turned up earlier than planned. Mitra added the
mDNS uplink (2026-12-09), deferred from Phase 1:

| Item | Now | After |
|---|---|---|
| Hop counts end to end | **Done** in Phase 1: a `route` frame carries `<cost> <hops> <nodeid>` down every tree link (`System_Router::loop()`), and each node publishes `frugal_iot/uplink`, `frugal_iot/cost`, `frugal_iot/hops` | Unchanged |
| Mixed links | **Works** for one mix: a C3 on ESP-NOW below a LoRa node (Phase 1 hardware check 3). Longer chains not tried | Three-level chains tested (section 6) |
| Identity binding | A node that moves relay is refused at a shared upstream router for 30 min (ESP-NOW) or 2 h (LoRa) - see 1 | Last claimant wins: a move works at once |
| Path-change cleanup | Timeouts only | **Unchanged** (decision 2): duplicates until the old path times out |
| Loop prevention | Cost, ESP-NOW's loop-of-two check, and the own-id refusal. Nothing bounds a chain's length | **Unchanged** (decision 3): a hop limit only once a loop is seen |
| Topology publishing | The three topics are published and in the schema (`modules.yaml`, `topics.yaml`); the dashboard shows them as fields. Nothing draws a tree | A tree in `frugal-iot-client` (section 4) |
| mDNS uplink | Not built: mDNS is a peer side channel - see 5 | A node on a WiFi with no internet goes up through a peer that has a route |

So the work is: (1) the identity binding, (4) a tree on the dashboard, (5) the mDNS uplink, (6)
hardware checks. Sections 2 and 3 stay as the analysis behind decisions 2 and 3.

## 1. The identity binding - revisit it

### What it does now

`System_Router::relayPermitted()` (`router.cpp`) makes two checks on every message relayed up from
a node below:

1. **The topic is in this node's org/project.** Without it, a node below could have this node
   publish anything its broker account can reach, since a gateway publishes relayed messages under
   its own account. SECURITY-REVIEW S7, check 1. Not in question here.
2. **A node id belongs to the first link address that claims it.** Per router, per link address
   (`Node::nodeid`, `Node::relayed`). One address may speak for several ids (a relay sends for the
   nodes below it as well as itself), but each id for only one address. `set/` topics are exempt
   and bind nothing. This node's own id is refused, as a loop. S7, check 2.

A binding is released only by `forgetNode()`: an mDNS peer lost, an ESP-NOW node silent for 30
min, a LoRa node silent for 2 h (`expireNodes`).

### What it costs

Take a gateway G with two relays below it, R1 and R2, and a node X that goes up through R1. X
moves to R2 - because R1 went down, R2 is cheaper, or X was carried. At G:

- X's readings now arrive from R2's address, while R1's address still holds X.
- G refuses them all, for up to 30 min on ESP-NOW or 2 h on LoRa, logging
  `refusing: X already belongs to address R1`.
- They are refused, not queued, so X's readings for that time are lost, not late. X cannot tell:
  its own uplink (to R2) confirmed them.

The same happens when X stops using a relay and connects directly - goes up to G itself over
ESP-NOW, having been below R1. And when R1 restarts with a new MAC (rare), or when R1 is a LoRa
node G remembers for 2 h.

Node moves are not the odd case. Switching uplink on cost is the whole point of Phases 1 and 2,
and the hysteresis only slows it down. The range walks moved nodes between links every few minutes.
**Every path change below a router shared by the old and new path loses data.**

### What it buys

Protection against one attack only: a transmitter on the same link, inside the org/project, forging
readings for a node that is already known, and **not** first. It does not stop:

- A forger that is first (trust on first sight - accepted residual risk in S7).
- A forger that waits for the real node to go quiet for 30 min or 2 h.
- Any `set/` message: commanding a node is deliberately open, which is the more dangerous half.
- A forger on another router, or with its own broker credentials.

Mitra's priorities in SECURITY-REVIEW put rogue devices on a local network behind other work:
"worth fixing as we go, but not at the cost of reduced functionality or a harder deployment". This
check reduces functionality - every path change - for a narrow gain.

### Options

| | Change | Keeps | Loses |
|---|---|---|---|
| **a** | Drop check 2. Keep check 1 and the own-id loop check | Simplest; nothing refused on a move | The `below <nodeid> <address>` lines in `/status`, and `nodeidOf()`, unless the mapping is kept for display only. Nothing to drive cleanup (2) |
| **b** | **Last claimant wins**: a new address claiming an id takes it from the old one, logged | Moves work at once. The mapping stays correct for `/status`. The move is an event, so it can drive cleanup (2) | The forging check, as in a |
| **c** | Rebind only when the node says it moved - its `frugal_iot/uplink` names its new relay | Something of the forging check | A forger just publishes `frugal_iot/uplink` first. The message announcing the move is itself refused, unless exempt. Complicated for nothing |
| **d** | Keep the binding, but release it when the old address has not been heard for a short window (say 60 s) | Some of the check | Still loses up to the window on every move, and a relay that is still alive (X just moved for cost) is heard all the time, so it never releases |

**Decided: b** (Mitra, 2026-12-09). It is a few lines in `relayPermitted()` - move the id from the claimant's
`nodeid`/`relayed` to `self`'s instead of refusing - and keeps everything else. Two details:

- **Flapping.** In-flight messages sent through R1 just before the move may arrive after the first
  through R2, flipping the binding back and forth once or twice. Harmless: each message is still
  delivered. The log line should be one per change, not per message.
- **An id that was an address's own** (`Node::nodeid`, not `relayed`) being claimed elsewhere means
  that node itself now goes up another way. Same rule: move it.

So S7 in SECURITY-REVIEW and the comment above `relayPermitted()` need rewriting, and S7's check 2
becomes "binding is for routing and display, not a security control". A real fix for
forging is signing, which is a separate piece of work (SEC-5) and out of scope here.

## 2. Path-change cleanup

### What is left behind when X moves from R1 to R2

There is no unsubscribe anywhere in the system, so subscriptions are only ever removed by
`forgetNode()`. After the move:

- **R1** still holds X's subscriptions (X's own `set/#` and any wired inputs), and keeps sending X
  what matches, until R1's timeout forgets X. On ESP-NOW those sends fail if X has gone out of
  range, costing airtime and a retry per message; if X is still in range (it moved for cost), they
  arrive, and **X gets every downstream message twice**, once from each relay.
- **G** holds a subscription for X's topics from R1's address and another from R2's, so G sends
  everything for X down both. Same duplication, one hop up.
- **R1's upstream subscriptions** made for X stay at G until R1 itself is forgotten, which for a
  live R1 is never. Cheap (a few topics), but they mean G keeps sending R1 X's traffic.

A repeat is harmless - messages are states, so it sets the same value again - but it costs
bandwidth, which matters on LoRa.

### Decision 2026-12-11: no unsubscribe

Reviewed with Mitra. Unsubscribes are rare: a control's input rewired, or a route changing so that a
relay no longer carries a node. What is left behind costs little:
- A moved node gets duplicates from its old relay until that relay forgets it: 30 min on ESP-NOW,
  2 h on LoRa. Messages are states, so a duplicate is harmless, but it costs LoRa airtime.
- A rewired input keeps receiving its old topic until the node restarts, and ignores it.
- The only case that never ends: the subscriptions a live relay passed up for a node that has since
  moved stay at the gateway, which goes on sending that traffic down to the relay to be discarded.

So no unsubscribe message on any link. If the last case ever shows up as wasted LoRa airtime, have
upstream subscriptions expire unless refreshed, rather than add an unsubscribe.

### Options - the overall plan's open question "notification or liveness?"

- **Liveness** (what there is now): wait for the timeouts. 30 min / 2 h of duplicates, and never for
  a live R1's upstream subscriptions.
- **Notification, from the node that moved**: X, on changing uplink, sends a `moved` frame to its
  old relay. Simple, but X may no longer be able to reach R1 - often the reason it moved.
- **Notification, from the router that sees the move**: with option 1b, G sees X's id move from R1
  to R2. G sends R1 a `moved <X>` frame down the tree. R1 removes X's node entry (a `forgetNode`
  for X - it knows X's address, so this is a lookup by node id) and passes `moved <X>` on down if
  X was relayed for, not its own child. G also drops R1's subscriptions that X made - but G cannot
  tell which those are, as R1's subscriptions upstream do not say on whose behalf.

**Decided: leave it to the timeouts** (Mitra, 2026-12-09) rather than cause a flood of resubscribes
on each move, especially on LoRa. The duplicates are accepted until the old path's timeout. Kept
here, in case they turn out to matter, is what the notification would have been: when G moves X's
id from R1 to R2,

1. G sends `moved <X>` down to R1, which forgets X and passes it on to any relay below it that
   held X.
2. G asks R1 to **resubscribe** (the existing `resubscribe` frame), first dropping all of R1's
   subscriptions. R1 answers with the subscriptions of the nodes it still has, so X's are gone from
   G without needing to know which they were. This reuses what already recovers a router that lost
   its subscriptions.

A gap: the routers between G and R1 (if R1 is several hops down) also hold X's subscriptions. Step
1 passing `moved` down the old path covers them, if each one in turn resubscribes its child. That
needs checking against a real three-level chain (section 5).

What it costs: one new downstream frame type, handled in `System_Router`, so on every link at
once. The resubscribe means a burst of subscriptions on each move, which on LoRa is real airtime -
measure it.

## 3. Bounding loops

Cost should stop loops, as a node below always costs more than its relay. But a cost is only
right once the `route` frame has reached it, and between a change and that, two relays can briefly
pick each other. ESP-NOW catches a loop of two; nothing catches three, or a loop through two kinds
of link. The own-id check in `relayPermitted()` stops a message that has gone all the way round,
but only at its origin.

**Proposal: a maximum hop count**, `SYSTEM_ROUTER_MAX_HOPS` (default 8). A node whose best route
would be more than that many hops has no route. This bounds a loop's lifetime to the time for the
cost to climb past the limit, which is what distance-vector protocols do ("count to infinity").
No change to the frames: hops are already in them.

**Decided: not until a loop is seen** (Mitra, 2026-12-09). The chains tested so far are two or three
hops. The mDNS uplink (5) adds a way for a loop to form, which its own rule guards against.

## 4. Topology on the dashboard

The data is already published: each node's `frugal_iot/uplink` names its relay or gateway (or the
broker), with `cost` and `hops`. A tree can be drawn from that alone, in `frugal-iot-client`:

- A **Network** view per project: each node under its relay, the link type on the edge, hops
  and cost on the node, nodes on MQTT at the top. A node not heard from for a while greyed.
- Nothing new on the node side, and no schema changes - the three topics are in it.

**Decided: in this phase** (Mitra, 2026-12-09). Client work, in its own repo, independent of the rest.
`frugal_iot/uplink` is `<link> <parent nodeid>` (`System_Messages::ownUplink()`), `MQTT <broker>`,
or `none`, so the parent is the second word. Each node's parent is enough to draw the tree; a
graph rather than text from the start.

## 5. The mDNS uplink

Letters as in MESSAGE_ROUTING.md's example: A is a LoRa node, B is on the same WiFi as A, the
WiFi has no internet, and C is on ESP-NOW below B. L is a LoRa node below A.

### Two kinds of message

- **Upstream** always takes the cheapest route up: a node's one active uplink.
- **Downstream** goes down the paths its subscriptions laid. Where it could arrive twice, it is
  deduplicated to save bandwidth, not because a repeat would be wrong - every node accepts a
  repeat ("Duplicates are accepted" in MESSAGE_ROUTING.md).

**The frame carries the direction** on ESP-NOW and LoRa. Both use the one frame format,
`system/frame.h`: `<qos><retain><topic>:<payload>\0`, where qos is `QOS_DOWNSTREAM` (12, sent as
`<`) for a frame going down and an ordinary 0-2 going up. A receiver takes a `<` frame as downstream
from anyone - only the control frames `route` and `resubscribe` must come from its own relay or
gateway (rule 37, as decided under 8) - and anything else as upstream from a node below.
Inside a node the direction is which queue a message is in: `outgoing` (to the active uplink) is
upstream; `incoming`, including loopbacks, is downstream.

**mDNS does not use the frame**: it POSTs `name=<topic>&value=<payload>` form fields, with no
qos, retain or direction, so everything a peer POSTs is taken as downstream.

### What mDNS does now

- **Downstream, peer to peer.** B's messages - its own, and what it relays up from C - are also
  POSTed to each peer that subscribed to them. What B gets from A goes to B's modules and to B's
  routers, so C gets A's readings if it subscribed (read from the code; not seen on hardware).
- **Upstream: nothing.** B never sends A anything for A to pass on up, and A would not: what
  arrives over mDNS is downstream, and A's peer router does not subscribe upstream for B
  (`subscribesUpstream` false). Built in Phase 0 for peers that each had their own uplink, where
  passing a peer's messages up would only have sent them to the broker twice.

So with no internet on the WiFi, B has no uplink at all - unless it is in ESP-NOW range of a relay,
which on one WiFi it need not be (Mitra, 2026-12-09). Everything that would reach B or C from
outside, or go up from them, is stuck, including anything to or from L.

### The design (decided by Mitra 2026-12-06, in NETWORK_ROUTING_PLAN.md, Phase 1)

- **The peer advertises a route**: cost and hops in its mDNS TXT record - but only for an uplink it
  did **not** learn over mDNS, so peers cannot route through each other in a circle.
- **B adds a `System_Uplink_MDNS`**, chosen by cost like any other uplink. Cost: the peer's plus 1
  (as MQTT - a LAN hop; decision 6).
- **B's upstream messages and subscriptions go to the peer marked upstream.** Simplest is to POST
  the frame itself (`frameEncode()`), so mDNS carries direction, qos and retain the same way the
  other links do; otherwise a form field saying so. These POSTs are the "you are my route" signal:
  no handshake. B then applies rule 37 as the other links do: `route` and `resubscribe` accepted
  only from its own uplink.
- **The peer has a second, child router** on mDNS, with `subscribesUpstream` set: what B sends up
  goes on up through the peer's uplink (LoRa for A), and messages for B and C - from the broker,
  from LoRa, or from A's own modules - come back down through it, like any router.
- **The peer-to-peer side channel stays as it is.** While A is B's uplink, B's messages already
  reach A upstream, so `attemptMdns()` skips A - to save the bandwidth.

**No special case for a peer whose own uplink is the same WiFi.** Mitra's question: should A pass
B's upstream messages on when A's uplink is MQTT over the WiFi they share? It never has to decide.
B would only pick A if A's route is cheaper than B's own, and B on the same WiFi with a working
MQTT has cost 1, against A's 1 + 1. B picks A only when its own MQTT is failing and A's is not -
and then going through A is right, not a loop.

**mDNS then needs no special casing** (Mitra, 2026-12-09). A frame POSTed from B to A with qos 0-2
is upstream, and A sends it up its own uplink (LoRa); one with `<` is downstream, and A passes it to
its modules and to whoever subscribed - exactly as on ESP-NOW and LoRa, so mDNS relays like any
link. Route cost stops loops, as everywhere else.

Up and down then work as for any router. C's reading: ESP-NOW up to B, mDNS up to A, LoRa up to the
gateway. L's reading: LoRa up to A, looped back at A, matched to B's subscription held in A's
child router, mDNS down to B, ESP-NOW down to C if C subscribed.

### As built (2026-12-09)

`system/mdns.h`/`.cpp`; `System_Frugal` adds the uplink after ESP-NOW's.

- **TXT record**: `cost` and `hops`, set from `loop()` when they change. It is the child router's
  `routeAdvert()`, which says 255 while our active uplink is mDNS - the same value the child router
  sends its nodes in "route". A peer on older firmware has no `cost`, so is never chosen.
- **Choosing the peer** (`chooseUpstreamPeer`, after each query): the cheapest with a route; the
  current one is kept unless another is strictly cheaper. While in use its cost follows its "route"
  frames; while not, its TXT record. A switch of peer while mDNS is the active uplink resends all
  subscriptions, as a new gateway does. Whether to use mDNS at all is `chooseUplink()`'s, as ever.
- **`System_Uplink_MDNS`**: connected only while that peer has a route - no LCD case over mDNS, where
  the side channel does that job. After `SYSTEM_MDNS_FAILS` (3) failed POSTs in a row the peer is
  dropped, and not chosen again until a query shows its route.
- **Receiving**: the POST handler (AsyncTCP task) only queues `name=frame`; `loop()` decodes. Down:
  `route` and `resubscribe` only from the uplink peer (rule 37), data from any peer to
  `queueIncoming(MsgFromMDNS)`. Up
  from the uplink peer while we use it: a loop of two, so it is dropped, as ESP-NOW does. Any other up:
  the child router, `subscribeFrom` or `upstreamFrom`, addressed by `addressOf(nodeid)`.
- **`System_Router_MDNS_Child`** (named "mDNS relay"): every message is dispatched to it; nodes
  silent for `SYSTEM_MDNS_CHILD_TIMEOUT_MS` (30 min) expire, and a lost peer is forgotten at once.
  While it has nodes, `okToSleep()` refuses any sleep that turns the WiFi off.
- **Side channel**: `publishToPeer` and `notifyPeersOfSubscription` skip the uplink peer while it is
  in use, and report it delivered so `attemptMdns()` does not retry. A peer's `resubscribe` POST is
  not answered on the side channel then either. Nor is a subscription to a peer's own topics sent to
  it on the side channel when that peer goes up through us - it is the relay subscribing upstream for
  the peer (`System_Router::isBelow`; seen on hardware, step 2's first run).
- `/status?full`: `mdns/peers`, `mdns/uplink`; `mdns/below ...` per node going up through us.

### One router (decision 9, 2026-12-10)

Replaces the two routers and the side channel in "As built" above; that section is kept as the
history of what was tested on hardware first.

- **`System_Router_MDNS`** is the only mDNS router, subscribing upstream like any other (so the
  router's `subscribesUpstream` flag is gone). `System_Router_MDNS_Child`, `publishToPeer`,
  `notifyPeersOfSubscription`, `addPeerSubscription`, `sideChannelSkips`, `isBelow` and
  `SYSTEM_MDNS_CHILD_TIMEOUT_MS` are gone; so are the `name=<topic>`, `name=subscribe` and
  `name=resubscribe` POSTs. Everything on mDNS is a frame.
- **Subscriptions go to every peer** (rule 24): `attemptMdns()` now handles only subscriptions, via
  `subscribeToPeers()`. A newly found peer is sent all our subscriptions (`subscribeViaMdns`, no
  longer filtered to that peer's topics) and a `resubscribe` frame; a `resubscribe` from any peer is
  answered the same way (rule 37). `onNewPeer` runs after the peer list is updated, as `sendFrame`
  looks the peer up there.
- **The WiFi rule** (rule 5) is `System_Router_MDNS::passesOn()`, a new virtual on `System_Router`
  called from `dispatch()`: nothing from a peer over mDNS (`MsgFromMDNS`, or relayed up from one of
  ours - `fromNode` is one of this router's nodes) goes out over mDNS; nothing from MQTT does either,
  except to a node that goes up through us (exception 1).
- **"Goes up through us"** is `below()`, the other new virtual: a node that has claimed a node id
  (rule 6). On LoRa and ESP-NOW it stays "holds a subscription". It drives `/status`'s
  `mdns/below` lines and `okToSleep()` (exception 2: an LCD that only subscribed does not keep the
  WiFi awake).
- **A node that leaves without saying** - goes from our mDNS uplink to its own MQTT - still holds its
  claims, which would keep our WiFi awake for good now that there is no 30-minute expiry. So a peer
  whose TXT record advertises a route has its claims released (`releaseClaims`), keeping its
  subscriptions: a node going up through mDNS always advertises 255.
- **A `subscribe` from the uplink peer is no longer a loop of two**: subscriptions now go to every
  peer, so only an upward data frame from it is.
- **Rule 5 covers subscriptions too**, found on hardware (C3 - mDNS - D, 2026-12-10). Without it
  each peer's subscriptions came back to it - D's own `set/#` from the C3, by its uplink and by
  `subscribeToPeers` - and each then POSTed the other its internal `set/` loopbacks. A subscription
  made for a peer is marked `MsgFromMDNS` (the router's `subscribeFlags`) and not sent over mDNS
  again: not by `attemptMdns`, `subscribeViaMdns` or `System_Uplink_MDNS::send`. A copy made for
  ourselves or a node below is not covered by it (`System_Messages::subscribe`). After it, over
  4 minutes, D sent the C3 only its `set/#` subscription and the gateway's uptime the C3 is wired to.
- **Nor up a WiFi uplink** (Mitra, 2026-12-10): a peer's subscription is not sent up MQTT or mDNS
  (`System_Uplink::overWiFi()`), as the peer is on that WiFi and sent it there itself - unless the
  peer goes up through us (`heldForBelow`). It is taken as delivered, so a switch to LoRa or ESP-NOW
  re-queues it and it goes up there; and a peer newly going up through us re-queues them, so they go
  up our MQTT too. Without this every MQTT node subscribed on the broker to every peer's
  subscriptions.
- **Not twice to the uplink peer:** a subscription every peer has (`MsgMdnsDelivered`) is not sent
  again by `System_Uplink_MDNS`, our uplink peer being one of them.
- **Answering at the asker's address** (Mitra, 2026-12-10). A frame from a node we do not know makes
  it a peer at the address the frame came from (`heardFrom`), so a `resubscribe` is answered even
  before our own query has found the asker. Finding a peer was briefly made to only ask, to drop the
  duplicate below - but a peer that did not notice us restart then kept our OLD subscriptions: the
  C3, reflashed with a new wire to D's uptime, never got it from D over mDNS (check 1, first run).
  So a new peer is sent ours as well as asked.
- **A failed subscription POST is retried** (2026-12-11). It was retried only while the subscription
  was still in `outgoing`, so once the uplink had taken it a peer that missed it went without until
  it next asked. Now a failed POST is kept, per peer, in `System_MDNS::unsent` and tried again each
  `periodically()` until it gets through or the peer is lost; a new peer starts with an empty list,
  as it is sent everything anyway. A peer that fails once in a pass is not tried again in it, as each
  try can wait the whole POST timeout. It also ends retrying every `loop()` - at up to 500 ms a try -
  while a peer does not answer.
- **Costs, not exceptions:** a peer that only subscribed is sent `route` frames it ignores; when two
  peers find each other at once, each sends its subscriptions twice.
- **Tests:** on-board suites 56/58 on the C3 (`test_battery`'s 2 as before). Hardware, 2026-12-10:
  after D restarted, each side sent its subscriptions twice and nothing else; D then sent the C3 only
  the uptime it is wired to. After "finding a peer only asks", with the C3 restarted: one
  `resubscribe` from the C3, one answer from D, and the uptime still reached the C3 (17 frames in
  200 s) from what D held - which is what hid the bug above.

### Results, check 5 (a node below the mDNS link), 2026-12-10

Supermini (`esp32-184be1`, `supermini_espnow`: ESP-NOW only, no broker, wired to A's uptime) - ESP-NOW
- C3 (`c3_pico_mdns_espnow`: no broker, mDNS, relaying on ESP-NOW) - mDNS - D (`heltec_node_mdns`, on
USB power, so not on serial) - LoRa - A (`heltec_gateway`) - broker. Four links, three kinds.

- The supermini found the C3 as its relay (cost 12, its own 14, hops 4) at its second search, 30 s in.
- **Up:** the C3 relayed 62 of its messages to D in 6 minutes, readings, discovery and its `set/`s.
- **Down:** its subscription to A's uptime went supermini - C3 - D (one `subscribe` frame each hop);
  A's uptime came back LoRa - D - C3 (21 frames) - ESP-NOW, and the supermini's control followed it
  from 18:40:24 on, switching every 30-60 s for the rest of the run.
- **POST timing** (now printed under `SYSTEM_MDNS_DEBUG`): 141 POSTs, none failed, median 216 ms,
  90th percentile 236 ms, 36-279 ms. Size makes little difference; it is the new TCP connection and
  the round trips, probably waiting on the peer's WiFi power saving. So each mDNS message holds up the
  main loop about a fifth of a second - see "UDP" below.

### Results, check 5 again over UDP, 2026-12-11

The same chain - supermini `esp32-184be1` on ESP-NOW below the C3, the C3 up through D over mDNS, D on
LoRa to A - with frames as UDP datagrams (step 2 of the list above) and the retry of failed
subscription sends (step 1). D and C3 on serial, 17 minutes across three captures.

- **First run failed, from my mistake:** the service had moved to `_frugaliot._udp` but
  `advertiseRoute()` still set the TXT record on `tcp` ("Service doesn't exist"), so D advertised no
  route and the C3 had no uplink. With nothing better, the C3 took the supermini as its ESP-NOW relay
  at cost 255. Fixed; worth knowing that a cost-255 ESP-NOW relay is taken when there is nothing else.
- **Fixed run:** the C3 went up through D at cost 12. Up: 60 of the supermini's readings in 5 minutes
  through the C3 to D, and on over LoRa. Down: A's uptime from D to the C3 (19 in 5 minutes) and a
  `set/` for the supermini. At the broker: the supermini's `controlhysteresis/out` (07:20:28) and
  `ledbuiltin/on` (07:20:55). The control publishes only when its input changes, so A's uptime
  reached it.
- **Send time:** 107 acknowledged sends, median 6 ms, p90 9 ms, max 18 ms - against 216 ms median
  over HTTP. No ack was missed while both peers were up.
- **While a peer restarts:** D sent the rebooting C3 a `route` 32 times in 6 seconds, each waiting the
  whole 200 ms - the router's down queue retries every `loop()`. It was the same over HTTP at 500 ms,
  so not new, and stopped when the C3 came back. **Fixed 2026-12-11:** `sendDownstreamQueued` now leaves
  a node whose send failed for `SYSTEM_ROUTER_DOWN_RETRY_MS` (10 s), or until it is heard from, and
  the rest of that node's queue waits with it. That is the rest ESP-NOW already gave a sleeping leaf
  (`SYSTEM_ESPNOW_CHILD_RETRY_MS`, now gone), moved into the router so all three links have it.
  - **Rechecked** with F (`fiot03_node_mdns`, LoRa uplink) and the C3 (`c3_pico_peer`) up through it,
    resetting the C3. F's first send failed 3 s after the reset (201 ms) and was not tried again until
    13.1 s, when it got through. The C3's subscriptions arrived 0.5 s later. That is one failed send
    where there had been 32.
- **Not exercised here:** a subscription whose send failed and was retried from `unsent`, because
  no subscription send failed in these runs. It was tested separately the same day (below).
- **The `unsent` retry, 2026-12-11.** F ran a throwaway build that sent no ack for subscribe frames
  for its first 90 s; the patch was not committed. The C3 (`c3_pico_peer`) was the subscriber, and
  D was also on the LAN.
  - The C3 found F 19 s after F booted. Its two subscriptions and its `resubscribe` got no ack.
  - From then on the C3 tried F once every pass, about every 10 s: one try, then the rest of the
    list skipped. That is 7 failures, 201 ms each.
  - At 18:07:03, the first pass after the window, both subscriptions got through (ack in 7 and 8 ms),
    and F's log shows both arriving.
  - D did the same on its own: F dropped D's frames every 10 s, and D's subscription arrived at 18:07:02.

### Results, one router on the real broker, 2026-12-10

C3 (`esp32-3c7ab8`, `c3_pico_mdns_mqtt`) and D (`esp32-60f075`, `heltec_mdns_mqtt`), both on the
broker and mDNS, each wired to the other's uptime, MQTT debug on; A on USB power as the LoRa gateway.

- **Check 2, exception 1:** the C3's MQTT failing for real (refused re-enrolment, 409) - it went up
  through D at cost 2; its readings reached the broker through D (D, wired to them, got them back
  over MQTT); D sent it what came from the broker for it (A's uptime, its own `set/` echoes). After
  `frugal-iot-resetnode` the C3 enrolled, went to MQTT 30 s later (`SYSTEM_UPLINK_SWITCH_MS`), and D
  released it at its next query ("has a route of its own now").
- **Check 1, rule 5:** with both on MQTT, each sent the other its uptime over mDNS (22-23 frames in
  4 min) as well as getting it over MQTT. The C3's `set/ledbuiltin/on` from the broker reached D:
  passed on to the C3 while it went up through D, not once in 6 arrivals after the release.
  Neither subscribed on MQTT for a peer's subscription (C3: its `set/#` and D's uptime only).
- **Seen, as designed:** A still sends D over LoRa what D subscribed to when it was A's LoRa node,
  and D passes that on (LoRa is not WiFi) - the stale path of decision 2, gone after 2 h. And D keeps
  the MQTT subscription it made for the C3 while it went up through D, so goes on receiving the
  C3's `set/` and discarding it until it restarts - there is no unsubscribe (rule 28). Downstream from a LoRa or ESP-NOW uplink also goes to a peer that has the same
  message over MQTT - rule 5 covers only what came over WiFi.

### Questions this leaves (for the implementation)

- **The TXT record changes with the route**, and mDNS caches records; how fast B sees A lose its
  route is the ESP-IDF mDNS cache's re-query time. A failed child POST should drop the uplink at
  once, as ESP-NOW does after `SYSTEM_ESPNOW_FAILS`.
- **Identity binding** applies on the child router too: A's child router binds B's node id to B's
  address (a hash of B's node id, `addressOf()`), and a node below B goes up as relayed by B.
- **UDP instead of HTTP** (Mitra, 2026-12-10): mDNS only finds the peers; HTTP was used because the
  captive portal's server was already listening. Each POST is a TCP connection, ~200 bytes of
  headers, a percent-encoded body and a reply - 8-10 packets, ~216 ms measured. The frame as one UDP
  datagram to the peer's address would be one packet, with an acknowledgement of our own for upstream
  (as ESP-NOW's), so the uplink still knows a message got through. That would also make the send
  fast enough that the blocking below mostly goes away. **Done 2026-12-11**, with every frame acked,
  not only upstream ones, so every caller keeps the meaning a failed POST had (one rule, not two).
  `sendDatagram` waits up to `SYSTEM_MDNS_ACK_MS` (200). The service is now `_frugaliot._udp` on
  `SYSTEM_MDNS_PORT` (4242), and `SYSTEM_MDNS_MAXFRAME` went from 4096 to 1400 to fit one
  unfragmented datagram, as ESP-NOW v2's 1470 already limits frames. See MESSAGE_ROUTING.md, "mDNS:
  a UDP datagram per frame".
- **The send is synchronous** (`sendDatagram`, up to 200 ms for its ack; was `httpPost`, 500 ms) on the main task. For an uplink that
  matters more than for the side channel, as every message goes that way. `System_Uplink`'s
  in-flight mechanism (uplink-async) allows an asynchronous send later; synchronous first.
- **ESP32 only**, as mDNS is.

## 5a. A relay without LoRa cannot publish what it relays

Found reading `frugal-iot-server` (2026-12-09), not yet seen on hardware. The broker lets a node's
account publish only its own subtree, unless the node enrolled with `lora:true`, which puts it in
`<org>-gateways`, allowed to publish anywhere in the organization (`groupsForNode` in
`lib/dynsec-plan.js`). The firmware sends `lora:true` only for a build with `SYSTEM_LORAMESHER_WANT`
(`System_MQTT` enrolment, `mqtt.cpp`). So a relay with ESP-NOW and MQTT but no LoRa - a C3 or S2
relaying for nodes below it - has everything it relays dropped by the broker, silently at QoS 1.
Phase 1's relays were all LoRa builds, so it has not shown. The mDNS uplink (5) has the same gap:
the peer publishes B's messages under its own account.

**Done** (decision 7, 2026-12-10): `lora:true` for any build with `SYSTEM_LORAMESHER_WANT`,
`SYSTEM_ESPNOW_WANT` or `SYSTEM_MDNS_WANT` - which, as `SYSTEM_ESPNOW_WANT` is in most examples'
`build_flags_library`, is nearly every ESP32 build, so nearly every node may publish anywhere in its
organization. That is why it is to be revisited with signing. The server updates `lora` on a
re-enrolment (`enrol.js`, `ON CONFLICT ... DO UPDATE`), but a node only re-enrols when it has no
credential, so a node enrolled before this keeps its groups until it is reset (`resetnode`).

Was proposed: send the flag for any build that can relay - `SYSTEM_LORAMESHER_WANT`,
`SYSTEM_ESPNOW_WANT`, or `SYSTEM_MDNS_WANT` once the mDNS uplink exists. The server's field is
called `lora`, so either keep the name (it means "may relay") or add `relay` on the server and
accept both. A node already enrolled without it keeps its old groups until it re-enrols; check
whether the server updates groups on a re-enrolment (`syncNode`).

## 5b. A LoRa node does not choose its gateway by cost - closed 2026-12-11

The worry was that LoRaMesher picks the gateway and the node only learns its cost afterwards, so with
two gateways a node could sit on the costlier one. Reviewed with Mitra, the two parts of the cost:

- **Distance on the mesh is known, and LoRaMesher already chooses by it.** `GetClosestGateway()`
  takes the gateway with the lowest `CalculateRouteCost(hop_count, link_quality)`, and
  `GetRoutingTable()` gives every node's hops, link quality, RSSI and SNR.
- **The gateway's cost to the net is the same for every gateway.** A board takes the gateway role
  only while it is on MQTT itself (`checkRole()`). A LoRa node going out through mDNS or ESP-NOW is
  never a gateway, so the "longer way out" case cannot arise.
- **Two gateways in one mesh are fine.** LoRaMesher has its own algorithm for picking one network
  manager (Mitra).

**Fixed, from the review:** our cost ignored distance on the mesh. A LoRa uplink was 10 + the
gateway's cost whether the gateway was 1 hop away or 4, so a node far out looked as cheap as one
beside the gateway when compared with ESP-NOW or mDNS. Now `findGatewayNode()` keeps the gateway's
`hop_count` in `gatewayMeshHops`, and the uplink's cost is 10 per LoRa hop plus the gateway's cost;
its hops are the LoRa hops plus the gateway's. `/status?full` shows `lora hops`. Checked on F (`fiot03_node_mdns`), one LoRa hop from A: cost 11 and hops 2, the same as
before. No more than one hop was tried, as every bench board is in A's range.

If a gateway ever needs to tell nodes its cost, the `capabilities` byte travels in LoRaMesher's own
routing and has spare bits (only 0x01 GATEWAY and 0x40 reserved are defined). That would need
Jaimie's agreement. Not needed today.

## 6. Hardware checks

Each on the bench first, then spread out:

1. **The move, before the fix.** G (gateway), R1 and R2 (ESP-NOW relays), X below R1. Take R1 down;
   X moves to R2. Show X's readings refused at G. This is the baseline.
2. **The move, after 1b.** Same, readings arrive at once. Then R1 back up and X back to R1 on cost
   - the binding moves back.
3. **Three levels, mixed.** X on ESP-NOW below R, R on LoRa below gateway G, G on MQTT. Move X to
   another relay on the same LoRa gateway. Then a LoRa node below a gateway that is itself on
   ESP-NOW below a WiFi relay, if Mitra wants that mix (not yet tried in any order but the first).
4. **The mDNS uplink.** A, a LoRa node on the WiFi, with LoRa to a gateway G on MQTT; B on the
   same WiFi, out of ESP-NOW range or built without it. Make the WiFi lose its internet (or point
   B's and A's MQTT at an unreachable broker): B's uplink becomes `mDNS A`, its readings reach the
   broker through A and G, and a `set/` from the dashboard reaches B. Internet back: B returns to
   MQTT, and A stops relaying for it once B's node times out there.
5. **The mDNS uplink with a node below.** As 4, with C on ESP-NOW below B: C's readings reach the
   broker through B, A and G. **Done 2026-12-10** - see the results below.

### To do: network diagrams for the wiki (Mitra, 2026-12-11)

Small, simple diagrams of example topologies, for the wiki - to be done while waiting on something in
the background. At least:
- A LoRaMesher mesh with an ESP-NOW mesh below one of its nodes.
- LoRa node A and node B on one WiFi router, the router's internet shown down (an X over it), and B
  going up through A over mDNS.

### To do: LoRaMesher 2.0.0 (Jaimie, 2026-12-11)

- **2.0.0 is merged into LoRaMesher `main`**, which `platformio.ini` follows unpinned. Jaimie says the
  wire protocol has changed and the API almost not. Every build so far (2026-12-11) has 1.0.0 in
  `.pio/libdeps`; the first build to reinstall the library gets 2.0.0. So update deliberately - every
  LoRa env together, as nodes on 1.0.0 and 2.0.0 cannot talk - fix whatever API change there is, and
  retest LoRaMesher: gateway and node, the mDNS uplink through a LoRa node (check 5), and
  `Power_Lora` with light sleep.
- **Issue #153 (timing drift in light sleep):** Jaimie has asked us to check we no longer see it.
  Test with `heltec_node_sleep` on 2.0.0 - the env that showed the drift - and answer on the issue.
  Our PR #154 against the old `main` may now be moot.

**Results, 2026-12-11** (branch `loramesher-2`, LoRaMesher `main` at 4dbc2ab, the 2.0.0 merge):
- **Builds unchanged:** our code compiles against 2.0.0 with no edits and no warnings
  (`heltec_gateway`, `heltec_node_mdns`, `heltec_node_sleep`). Every demo env's 1.0.0 copy in
  `.pio/libdeps` was deleted, so each reinstalls 2.0.0 on its next build.
- **A (gateway) and D (`heltec_node_mdns`), 16 minutes:** D joined A; A forwarded 76 of D's
  messages to the broker; a `route` came down from A to D; D passed the C3's subscription up over
  LoRa while the C3 went up through D over mDNS. Not shown: the supermini did not rejoin below the
  C3 after the C3 was power-cycled, so the whole check 5 chain on 2.0.0 is still to do (ESP-NOW, not
  LoRa).
- **Issue #153, D on `heltec_node_sleep`, 15 minutes:** 228 s of light sleep (19 sleep-clock
  samples); no missed beacons and no fault recovery; after joining, the drift at each of 36 resync
  checks was at most 87 ms, nearly all under the 25 ms threshold. 69 of 70 packets reached A, the
  70th sent a second before the capture ended. 2.0.0 also calibrates the light-sleep clock itself
  ("Sleep clock: ... error now ~5000-6800 ppm"). On 1.0.0 the same setup lost about half its packets.
  Reported on the issue.
- **Check 5 on 2.0.0** (supermini reset, D back on `heltec_node_mdns`, 8 minutes): passes. Up: 65 of
  the supermini's frames from the C3 to D, 8 sent on over LoRa (the queue keeps the newest per topic
  while D waits for a TX slot), all 8 forwarded by A. Down: A sent its uptime to D 28 times, D got
  25 and passed 23 to the C3.
- **V0.3 LoRa board ("F", `esp32-04307c`), `blinken` built against the working tree (env `fiot03`):**
  the radio comes up on our pin map, F joins A at cost 11, battery reads 4186-4238 mV, the LED
  follows blinken. In `blinken`'s own project (`developers`) A refuses to relay it, as designed;
  rebuilt in `lotus`, A forwarded 17 of F's messages in 4 minutes.
- **A two-deep ESP-NOW chain below a LoRa node, 2026-12-11.** F ran `fiot03_node_espnow`, which
  relays for one node only (`SYSTEM_ESPNOW_CHILDREN_MAX=1`), so the second node had to chain. The
  C3 ran `c3_pico_espnow` and the supermini ran `supermini_espnow`, which is wired to A's uptime;
  neither had a broker.
  - **First run: found a bug.** F's one slot was held by the C3's entry from before the C3 was
    reflashed. A full relay answered no probes, the C3's own included, so the C3 found no relay
    and would have waited `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS` (30 min) for the entry to expire.
    Nothing from either node reached the broker.
  - **The fix:** `ownAdvert(kind, to)` now counts a node already below us as having a free slot,
    in the probe handler and in `answersLoop`.
  - **Second run, with the fix:** the chain formed the other way round from the plan, because the
    supermini took F's slot while the C3 was being flashed. It was still two deep: C3 -> ESP-NOW
    -> supermini -> ESP-NOW -> F -> LoRa -> A, with the C3 at cost 15 and 4 hops.
    - **Up:** both nodes' readings reached the broker.
    - **Down:** A's uptime reached the supermini, whose `controlhysteresis/out` kept toggling.
    - **The fixed path was exercised.** F's LoRa route dropped for 28 s and F told the supermini
      "route 255". When the route came back, the supermini probed again and full F answered it
      three times at cost 11, and the chain re-formed. The C3 followed the cost (13 -> 255 -> 13).
    - **No loop.** F's own periodic search got one answer, the C3's at cost 15, and F rightly
      ignored it, being at cost 11.

### Before merging: remove or gate the debugging code (Mitra, 2026-12-11)

At the end of the phase, every print and measurement added for the hardware checks is either
deleted or put under a debug flag. **Done 2026-12-11**: the routing messages added on this branch
that printed in every build are under `SYSTEM_ROUTER_DEBUG` (Mitra's choice - easy to switch on when
the information is wanted): a node moving address, a peer gaining a route of its own, the mDNS uplink
peer chosen, its cost changing or it being dropped, a peer asking for our subscriptions, an ESP-NOW
loop dropped, and ESP-NOW and LoRaMesher control frames ignored. The POST timing went with
`httpPost`; `sendDatagram`'s timing is all under `SYSTEM_MDNS_DEBUG`. Left ungated: "mDNS: failed to
listen for frames", an error. Check `git diff main -- src` again for anything added after this.

### To do at the end: clean up the design files (Mitra, 2026-12-11)

The routing plans (`NETWORK_ROUTING_PLAN.md`, `NETWORK_ROUTING_PHASE1_PLAN.md` to
`PHASE3_PLAN.md`) have built up test logs, dated results, options that were not chosen, and bugs
found and fixed along the way. A future user or developer needs how it works and why, not that history.
- **Move what is still true** into the lasting docs: `MESSAGE_ROUTING.md`, the library's
  `CLAUDE.md`, and the wiki's Data-flow page. That means the design, the decisions with their
  reasons, the limits, and the defines.
- **Then shrink or delete the plans.** Keep a phase plan only for work still open, such as 5b and
  unsubscribe.
- **Cut the narrative from code comments too.** Drop "found 2026-12-xx on hardware" stories unless
  they explain a non-obvious line.
- **Ask Mitra before deleting a file.**

### Results, step 2 (mDNS uplink), 2026-12-10

A (`esp32-e04075`, `heltec_gateway`: WiFi and the broker), D (`esp32-60f075`, `heltec_node_mdns`: LoRa
node, no broker, mDNS), the C3 (`esp32-3c7ab8`, `c3_pico_peer`: no broker, mDNS, wired to A's
uptime). D and the C3 on the same WiFi; the C3's credentials were set over serial config
(`~set wifi/<ssid>`), so its enrolment was left alone.

- D: `Uplink: none -> LoRaMesher cost 11`, and `mDNS: advertising route 11 2` in its TXT record.
- The C3 found D, chose it (`mDNS: uplink peer esp32-60f075 cost 11`, `Uplink: none -> mDNS cost
  12`, hops 3), and POSTed its subscriptions and readings as frames, all answered 200.
- D's child router ("mDNS relay") bound the C3's id to its address, subscribed upstream for it and
  forwarded its readings, which D sent to A over LoRa. D told the C3 its route (`<0route:11 2 ...`).
- Down: A's uptime (the C3's wired input) and a `set/ledbuiltin/on` came over LoRa to D and were
  POSTed to the C3 as `<` frames, and accepted.
- Found: D also sent the C3 a side-channel subscribe for the C3's own `set/#` - fixed, see "As built"
  (`sideChannelSkips`, on every side-channel path).
- Then the rule 37 change (decision 8): flashed to D and the C3, the chain still works.
- Found: D held **three** copies of the C3's `set/#` subscription. `System_Messages::subscribe()`
  checked only subscriptions already sent, so each time a router was asked again before LoRa had sent
  the first, another copy was queued - and each costs a LoRa frame. Fixed: it checks the queue and
  in-flight too. Affects every relay, not only mDNS.
- Seen, left alone: a node below that restarts is forgotten by the child router at once (its peer
  goes from the query), but the subscriptions made upstream for it stay in System_Messages (decision
  2: timeouts). When it comes back as a new peer, before it has subscribed through us again, the side
  channel sends it those - its own `set/#`. Its peer router then POSTed its internal `set/` loopbacks
  to us, which our child router echoed back down - for as long as it stayed below us. Fixed by the
  peer router's `sendDown` honouring `sideChannelSkips` as well, so the rule holds on every side-channel
  path. What is left is one redundant subscribe POST when a node below restarts.
- Found: about one mDNS query in 18 came back without a peer that was there, and a single miss lost
  the peer - so the C3 dropped its mDNS uplink and took it back at the next query, resending its
  subscriptions, every few minutes. Pre-existing for the side channel, where it mattered less. Fixed:
  a peer is lost only after `SYSTEM_MDNS_MISSES` (3) queries in a row miss it, keeping its address
  and route meanwhile; a peer really gone still drops the uplink sooner, after `SYSTEM_MDNS_FAILS`
  failed POSTs.

### Results, step 1 (identity binding), 2026-12-09

Boards: A (`esp32-e04075`, `heltec_gateway_espnow`, MQTT, ESP-NOW relaying switched off so nothing
could go round it), B (`esp32-b8d329`) and D (`esp32-60f075`) as `heltec_node_espnow` - LoRa nodes
relaying on ESP-NOW - and the C3 (`esp32-3c7ab8`, `c3_pico_espnow`, ESP-NOW only). So the shared
router was A's LoRa router.

- **Unit tests:** `test_router`, 40/40 on a C3, with the new `test_node_moves`.
- **A node moving at A, seen in A's log:** after A restarted, D briefly went up through B on ESP-NOW
  (its LoRa had no gateway for a moment) and then back to its own LoRa, three times in a minute.
  A logged `esp32-60f075 moved from address D3B8 to F060` and back, and relayed D every time. The
  old rule would have refused D for 2 h after the first.
- **The C3 moving, D to B:** with D unplugged, the C3 came up through B, and the dashboard showed its
  `frugal_iot/uplink` = `ESP-NOW esp32-b8d329` and its readings. A was not on serial, so its log
  was not seen.
- **D stalled once** for over an hour (17:08-18:34): LoRa beacons to A but no data frames. Its state
  was lost to a power cycle; a 30-minute capture afterwards showed no repeat. Unexplained - a
  suspect is LoRaMesher's own transmit queue not draining ("LoRaMesher confirms on queueing" in
  MESSAGE_ROUTING.md).
- **LoRa throughput** is what limits a relayed chain: one data frame per ~14 s per node, shared
  between its own messages and those it relays. Coalescing keeps the queue bounded; a relayed
  reading can wait minutes after a restart.
- **Not a delivery problem:** the logger keeps only significant changes, so a steady reading (the
  C3's battery) shows in `get_series` every few minutes though sent every 10 s. The dashboard
  console is the check.

## Decisions

1. **Identity binding:** b (last claimant wins, recommended), a (drop the check), or keep it as is?
   If a or b: update SECURITY-REVIEW S7, and leave forging to signing (SEC-5)?
   Answer: "b" 
2. **Path-change cleanup:** the notification from the router that sees the move, plus resubscribe
   (recommended)? Or leave it to the timeouts for now and accept the duplicates?
   Answer: I think leave it to timeouts rather than cause a flood of resubscribes each more (especially on LoRa)
3. **Hop limit:** now, or only once a loop is seen?
   Answer: Once we see loops
4. **Dashboard tree:** in this phase, or as separate client work? Text first?
   Answer: Yes - if we have the info already (each node's uplink) - graphing should be easy
5. **Order:** 1, then 2 (which depends on it), then 5's checks; 3 and 4 independent.
   Answer: No opinion
   So: 1 (small), then 5 (the mDNS uplink), with the hardware checks for each as it is done; 4 in
   the client at any point.
6. **Cost of an mDNS hop** (new, with 5): 1, as MQTT on the same WiFi? Then B through A (a LoRa
   node, 10 + its gateway's 1) costs 12, so an ESP-NOW relay with its own MQTT (3), if B can reach
   one, is preferred - a relay with internet beats a peer going out over LoRa. That seems right.
   Answer (2026-12-10): yes, cost = 1. `SYSTEM_COST_MDNS` in `uplink.h`.
7. **Relay enrolment** (new, 5a): send `lora:true` for any relaying build, keeping the server's
   field name, or add a `relay` field on the server?
   Answer (2026-12-10): yes, `lora:true` for any relaying build - **to revisit when we address
   signing** (SEC-5). Done in `mqtt.cpp`.
8. **Downstream from any peer, not only the uplink peer?** (Mitra, 2026-12-10, flagged for
   reconsideration.) As built, a frame marked `<` is accepted only from the peer we go up through
   (rule 37). The common mDNS case is different: an LCD node A subscribes to sensor node B's
   readings, and B sends them to A directly, both perhaps with working WiFi uplinks of their own.
   That is downstream too, from a peer that is not A's uplink. Today it works because it does not
   use frames: it is the side channel, `name=<topic>&value=<payload>`, which any peer may send and
   which is always taken as downstream. Rule 37 applies only to `name=frame`.
   If the side channel moved to frames as well - one format on mDNS - rule 37 would need widening
   for mDNS: a `<` from a peer accepted for a topic this node subscribed to at that peer (the
   peer router's subscriptions, rule 25), as well as anything from the uplink peer. Not decided.
   Answer (2026-12-10): accept `<` data frames from anyone, on **every** link, not just mDNS; keep
   only `route` and `resubscribe` to the node's own uplink. A `route` from anyone else would change
   our cost and so our choice of uplink - a real harm. For data there is none: it only goes down, so
   cannot loop; duplicates cost only bandwidth; and anyone can already send downstream on the side
   channel (and on any link, until signing). Mitra's general rule: **minimize rules** - no exception
   without a good reason, as each one makes a mixed network harder to reason about. Done in
   `espnow.cpp`, `loramesher.cpp` and `mdns.cpp`.

9. **One router on mDNS** (Mitra, 2026-12-10). A `subscribe` means "send me what matches, and tell
   your uplink to do the same", on every link; `resubscribe` means "send me all your subscriptions,
   your own and those below you", from a peer too. Peers exchange subscriptions both ways. Loops are
   avoided by split horizon and by not passing on over mDNS anything that came over WiFi. Two
   exceptions agreed: that WiFi rule does not apply to a node going up through us (it has no direct
   link), and only such nodes keep the WiFi awake. Answer: "go ahead with one router and both
   exceptions", and simplify MESSAGE_ROUTING.md to match - rule 25 removed, 24 rewritten, 5 rewritten,
   three "Differences" resolved. Built - see "One router" under section 5.

Disagree about mDNS - a mDNS peer does not necessarily have another uplink (think LoRaMesher node on a WiFi that has no uplink, but where nodes are out of range of ESP-NOW)
   So the mDNS uplink is in this phase - section 5.

## Not in this phase

- GSM (Phase 4) - waiting on a SIM card for Mitra's GSM board.
- BLE (Phase 5) - only if a need turns up that 1-3 leave.
- Signing messages (SEC-5).
