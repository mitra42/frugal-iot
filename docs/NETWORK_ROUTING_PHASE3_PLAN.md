# Networking Phase 3 - multi-hop across mixed links - detailed plan

Status: **decisions taken 2026-12-09** (Mitra's answers are under "Decisions" at the end and are
applied in each section). **Step 1 (identity binding) done** on branch `network-routing-phase3`,
2026-12-09: tested on a C3 and on hardware - see the results under section 6. It builds on Phases 0-2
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
only from its own relay or gateway (rule 37), and anything else as upstream from a node below.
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
  no handshake. A then applies rule 37 as the other links do: `<` accepted only from its own uplink.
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

### Questions this leaves (for the implementation)

- **The TXT record changes with the route**, and mDNS caches records; how fast B sees A lose its
  route is the ESP-IDF mDNS cache's re-query time. A failed child POST should drop the uplink at
  once, as ESP-NOW does after `SYSTEM_ESPNOW_FAILS`.
- **Identity binding** applies on the child router too: A's child router binds B's node id to B's
  address (a hash of B's node id, `addressOf()`), and a node below B goes up as relayed by B.
- **The send is synchronous** (`httpPost`, 500 ms timeout) on the main task. For an uplink that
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

**Proposed:** send the flag for any build that can relay - `SYSTEM_LORAMESHER_WANT`,
`SYSTEM_ESPNOW_WANT`, or `SYSTEM_MDNS_WANT` once the mDNS uplink exists. The server's field is
called `lora`, so either keep the name (it means "may relay") or add `relay` on the server and
accept both. A node already enrolled without it keeps its old groups until it re-enrols; check
whether the server updates groups on a re-enrolment (`syncNode`).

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
   broker through B, A and G.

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
7. **Relay enrolment** (new, 5a): send `lora:true` for any relaying build, keeping the server's
   field name, or add a `relay` field on the server?

Disagree about mDNS - a mDNS peer does not necessarily have another uplink (think LoRaMesher node on a WiFi that has no uplink, but where nodes are out of range of ESP-NOW)
   So the mDNS uplink is in this phase - section 5.

## Not in this phase

- GSM (Phase 4) - waiting on a SIM card for Mitra's GSM board.
- BLE (Phase 5) - only if a need turns up that 1-3 leave.
- Signing messages (SEC-5).
