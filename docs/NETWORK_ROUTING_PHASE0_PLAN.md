# Networking Phase 0 - extract the router - detailed plan

Status: **plan**, revised 2026-12-05 after review. Part of
[NETWORK_ROUTING_PLAN.md](NETWORK_ROUTING_PLAN.md), on branch `network-routing`. The Arduino 4.0
move ([ARDUINO_4_PLAN.md](ARDUINO_4_PLAN.md)) is on its own branch, `arduino-4`; this work does not
depend on it.

## Aim

Pull the choice of uplink and the router out of `System_Messages` and `System_LoraMesher` into
classes that do not depend on the link, so that Phase 1 (WiFi relaying, ESP-NOW) is "add a link",
not "copy LoRaMesher". Behaviour stays the same apart from the fixes in step 6.

Constraints:

- **Builds and runs on both Arduino-ESP32 3.3.13 and 4.0**, so app developers are not forced to
  upgrade. Nothing in Phase 0 needs 4.0.
- **LoRa compatibility with older firmware is not required**: a mesh is assumed to be all old or all
  new. The present frame format is good and is kept, but it may be extended where that helps.

## Where things are now

| Today | Becomes |
|---|---|
| `System_Message::queuedMessage()` / `queuedSubscribe()`: `if mqtt->connected() ... else if loramesher->connected()` | `System_Messages` sends through the active `System_Uplink` from its list |
| LoRa subscribe sent as `loramesher->publish("subscribe", topic)` from `queuedSubscribe()` | `System_Uplink::subscribe()`, which the LoRaMesher uplink implements that way |
| `System_LoraMesher`: `meshSubscriptions`, `meshIdentities`/`relayPermitted()`, `downstream` queue, `resubscribePending`/`resubscribeRequested`, `dispatch()` | `System_Router` |
| String handling in `System_LoraMesher::buildAndSend()` / `processReceivedPacket()` | Frame encode/decode functions shared by every link |
| `System_MDNS::_subscriptions`, `addPeerSubscription()`, `publishToSubscribers()`, `onPeerLost()` | `System_MDNS`'s router |
| Incoming messages carry only `MsgFromMQTT` / `MsgFromLoRaMesher` / `MsgFromMDNS` | They also say which node they came from |

## Structure: one module per link, which *has* its roles

No class inherits from two bases - the library has no multiple inheritance, and this does not add
any. Instead:

- **`System_Uplink`** and **`System_Router`** are plain classes, **not** `System_Base`s. Each is
  the base of a link-specific subclass (`System_Uplink_MQTT`, `System_Uplink_LoRaMesher`,
  `System_Router_LoRaMesher`, `System_Router_MDNS`), defined in that link's own file, holding a
  pointer back to the link module it belongs to.
- **Each link is one `System_Base` module** - `System_MQTT`, `System_LoraMesher`, `System_MDNS`,
  later ESP-NOW and GSM - which owns the radio or connection and **has** whichever roles it plays:
  `System_Uplink* uplink` and/or `System_Router* router` (`nullptr` when it does not play that role).

**Which objects are in a `System_Group`**, so it is clear who sees what:

| Object | In `frugal_iot.system`? | How it gets work |
|---|---|---|
| Link module (`System_LoraMesher` etc.) | **yes**, as now | `setup()`/`loop()`/`periodically()`/`okToSleep()`/`dispatch()` as any module. Its `dispatch()` and `loop()` call its router's |
| `System_Router` | no | Through its link module: `dispatch()` (match subscriptions for nodes below), `loop()` (send the downstream queue, act on resubscribes) |
| `System_Uplink` | no | Through `System_Messages`, which holds `std::vector<System_Uplink*> uplinks` and hands each outgoing message and subscription to the active one |

So every message is still tested against every module exactly as now, downstream matching happens
because the link module forwards `dispatch()` to its router, and upstream traffic never goes
through `dispatch()` at all - it goes `System_Messages` → active uplink. `frugal_iot.loramesher`,
`.mqtt` and `.mdns` stay where they are, so `control/oled_loramesher.cpp` and the rest are not
touched.

The other option considered - the uplink and router as two separate modules in the group, referring
to each other - was rejected for LoRaMesher: one radio, one `mesher`, one receive task and one
gateway role are shared by both halves, and splitting them across two modules means two places
that have to agree about all of it.

## Classes

Names are proposals.

### `System_Uplink` - `src/system/uplink.h`

```cpp
class System_Uplink {
  public:
    virtual ~System_Uplink() = default;
    virtual bool connected() = 0;           // can take a message right now
    virtual bool publish(const String& topicPath, const String& payload, bool retain, int qos) = 0;
    virtual bool subscribe(const String& topicPath) = 0;
    virtual uint8_t hops() = 0;             // 0 = this IS the broker connection. Phase 0: MQTT 0, LoRa 1
    virtual const char* uplinkName() = 0;   // for /status and debug
};
```

- `System_Uplink_MQTT` calls `System_MQTT::send()`/`subscribe()`.
- `System_Uplink_LoRaMesher` sends to `gatewayNodeAddress`, and `subscribe()` sends the `subscribe`
  control frame.
- GSM later is a second MQTT uplink on a different `Client*`.

### Uplink choice in `System_Messages`

- `System_Frugal` registers MQTT's uplink first, then LoRaMesher's, which **reproduces today's
  order exactly**. Hop counts, link quality and hysteresis come in Phase 1.
- `activeUplink()`: the first that is `connected()`, else `nullptr`.
- `queuedMessage()` becomes "active uplink's `publish()`", `queuedSubscribe()` its `subscribe()`.
- LoRaMesher's "became a node, or the gateway changed, so resend subscriptions" check stays in its
  `periodically()` for Phase 0, and moves into `System_Messages` (as "the active uplink changed")
  in Phase 1, when there are more uplinks to switch between. `reSubscribeAll()` stays with MQTT: it
  is about a broker session.

### `System_Router` - `src/system/router.h/.cpp`

Everything a node needs to serve the nodes below it, independent of how it reaches them.

```cpp
class System_Router {
  public:
    struct Node {                // one per node below, ever seen on this router
      String nodeid;
      uint64_t address;          // link's own address: LoRa address, MAC; mDNS keeps its IP in its own peer table
      bool alive = true;
    };
    void dispatch(System_Message& msg);   // called by the link module's dispatch()
    void loop();                          // called by the link module's loop()
    // From the link's receive path (any task), for a frame from address `from`
    Node* nodeFor(uint64_t from, const String& claimedNodeid);   // identity binding, see below
    bool relayPermitted(uint64_t from, const String& topicPath, const String& payload = String());
    void subscribeFrom(Node* node, const String& topicPath);
    void requestResubscribe(Node* node);
    void forgetNode(Node* node);          // drop its subscriptions (mDNS onPeerLost)
  protected:
    virtual bool sendDown(Node* node, const String& topicPath, const String& payload) = 0;
    std::mutex routerLock;                // today's meshLock, same rule: never held calling into messages
    std::forward_list<Node> nodes;        // forward_list: elements never move, so Node* stays valid
    struct Subscription { String topicPath; Node* node; };
    struct Downstream { Node* node; String topicPath; String payload; };
    std::forward_list<Subscription> subscriptions;
    std::list<Downstream> downstream;
    std::forward_list<Node*> resubscribePending;
};
```

- **A node is referred to by a pointer to its record** in the router's table of nodes - the table
  `meshIdentities` already is (address ↔ nodeid). Subscriptions, the downstream queue and an
  incoming message's origin all hold that `Node*`, so there is one record per node and nothing to
  look up or keep in step. Records are never freed while the router exists (`forgetNode()` drops
  the subscriptions and marks the record, it does not erase it), so a `Node*` held by a queued
  message cannot dangle. A handful of nodes per router makes that cost nothing.
- For mDNS, `address` is unused: `System_MDNS` already keeps its own nodeid → IP table, and its
  `sendDown()` looks the node's current IP up there by `nodeid`, as `publishToSubscribers()` does now.
- Members are `protected`, not `private` (the project rule), so a link subclass and the tests can
  reach them.
- The comments in `loramesher.h` explaining the identity binding, the resubscribe triggers, the lock
  order and the downstream coalescing **move with the code** - they are the design record.
- **Relaying upstream stays in the LoRaMesher subclass for Phase 0.** `processReceivedPacket()`
  tells "subscribe", "downstream for me" and "upstream to relay" apart by LoRa-specific markers;
  it keeps doing that, and calls the router for the generic parts (`relayPermitted()`,
  `subscribeFrom()`, `messages->send()`). Phase 1, with a second link that relays, is when to see
  what is really common.

### Frame codec - `src/system/frame.h/.cpp`

Free functions, moved out of `buildAndSend()` and `processReceivedPacket()`:

```cpp
std::vector<uint8_t> frameEncode(const String& topic, const String& payload, bool retain, int qos);
bool frameDecode(const uint8_t* data, size_t len, size_t maxLen,
                 String& topic, String& payload, bool& retain, int& qos, bool& downstream);
```

The bounds checks and their comments (under 3 bytes, missing NUL, the stack buffer sized from
`SYSTEM_LORAMESHER_MAXLEGITPACKET`) move with them. The format stays as it is in Phase 0; since
older-firmware compatibility is not needed it can be extended in Phase 1 (e.g. room for the
signature flags the main plan reserves) without a version dance.

### Where a message came from

`System_Message` gains, on incoming messages only:

```cpp
System_Router::Node* fromNode = nullptr;  // nullptr = not from a node below (MQTT, loopback of our own, captive...)
```

`System_Messages::send()` gets an overload taking it, which the router uses when it relays a
message upstream, so the **loopback copy** carries it too - the loopback is what the router's
`dispatch()` sees, and what split horizon needs. 4 bytes per queued message. The `MsgFrom...` flags
stay; other code tests them.

## Steps

Each step builds (on 3.3.13 **and** 4.0, once `arduino-4` builds at all) and passes the tests
before the next, and is one or two commits.

1. **Fakes and tests** (see Tests). *Changed while doing it (2026-12-05):* the plan was to write
   them first, against today's code, but the router could not be reached without LoRa hardware
   until it was extracted - so steps 2-4 came first, done as a pure move, and the tests were written
   against the extracted router. The fixes in step 6 were made at the same time as the move, so
   their tests pass from the start rather than having failed first; each test's comment says what
   the old code did.
2. **Frame codec** out of `System_LoraMesher`. No behaviour change.
3. **`System_Uplink`**, `System_Uplink_MQTT`, `System_Uplink_LoRaMesher`, and the uplink list in
   `System_Messages`.
4. **`System_Router`** and `System_Router_LoRaMesher`: the subscription table, node table,
   downstream queue, resubscribe handling and `dispatch()` move out of `System_LoraMesher`, which
   keeps the radio, the receive task, the role and `okToSleep()`. `meshLock` becomes `routerLock`.
   **Rename `SYSTEM_LORAMESHER_DOWNSTREAM_MAX` to `SYSTEM_ROUTER_DOWNSTREAM_MAX`** - checked
   2026-12-05: used only in `loramesher.cpp`, in no `platformio.ini`, so no alias is needed.
   (`SYSTEM_LORAMESHER_TXQUEUE_MAX` is about LoRaMesher's own queue and keeps its name.)
5. **`System_Router_MDNS`.** `_subscriptions` goes; `publishToSubscribers()` becomes the router's
   `dispatch()` plus a `sendDown()` that POSTs; `onPeerLost()` calls `forgetNode()`. mDNS is
   peer-to-peer, not part of the tree, so it keeps its side channel - `publishToPeer()` (a `set/`
   straight to the node it is for), `subscribeViaMdns()` and the `MsgMdnsDelivered` retries are
   unchanged - and it gets no uplink in Phase 0. (It could be one later, e.g. a LoRa node and a
   WiFi node on a router with no internet; unusual enough to wait.)
   *Decided by Mitra, 2026-12-05:* peer subscriptions now match `+`/`#` as the router does (they were
   exact matches) - fine. But only what this node SENDS goes to peers: `System_MDNS::dispatch()`
   gives the router loopbacks only, never a message from the broker or another peer, since in most
   topologies that reached the peer directly. That is what `publishToSubscribers()` did, as it ran
   on the outgoing queue. A peer's subscription is not made upstream either (`subscribesUpstream`
   false). A peer's router address is an FNV-1a hash of its nodeid, the only id mDNS has.
6. **Fixes**, each with a test that failed first:
   - **Split horizon.** The router's `dispatch()` skips a subscription whose `node` is the message's
     `fromNode`.
   - **Cross-node subscriptions over LoRa (confirm with the test first).** `processReceivedPacket()`
     checks a `subscribe` with `relayPermitted(source, topicSubscribedTo)`, taking the node id from
     the *topic*. A wired input on node A subscribing to node B's reading
     (`org/project/B/sht/temperature`) is then refused if A's address is already bound to A - or,
     if A has not published yet, **binds A's address to B**, after which A's own readings are
     refused. That would break the LCD-wired-to-SHT case across LoRa. Fix: a subscribe checks the
     org/project prefix only and never creates a binding.
   - **Not fixed here: duplicates.** The gateway can send a relayed message down twice (loopback,
     then the broker's echo). Content cannot tell a duplicate from a second identical event - two
     button clicks look the same, and several can be queued before the first goes - so this belongs
     at the application layer (e.g. a sequence number in the value, and a receiver rejecting a
     repeat). Recorded in the main plan.
7. **Hardware check on LoRa** (below). Needs boards - ask Mitra.
8. **Flash and RAM**: `firmware.bin` before and after for `c3_pico`, `ttgo`, `t3s3`, and free heap
   after setup on a gateway. Expect almost no change; code moves, little is added.
9. **Docs**: a "Routing" section in CLAUDE.md (the structure table above, the lock order, how to add
   a link), the comments that moved, and the wiki page on LoRaMesher.

## Tests

On the board, in `test/`, with the existing `FrugalTest` helpers. Two fakes in `test/lib/FrugalTest`:

- **`Uplink_Fake`**: a `System_Uplink` whose `connected()` the test sets, recording what is
  published and subscribed. Uplink choice can then be tested with no broker.
- **`Link_Fake`**: a `System_Base` link module with a `Router_Fake`, whose `sendDown()` records
  `(address, topic, payload)` and can be made to fail (`accept = false`). A frame "from below" is
  injected by calling the router's `subscribeFrom()`/`upstreamFrom()` directly - the calls a link's
  receive path makes, so it goes through the same `relayPermitted()` a radio frame does.

New suite **`test_router`**:

| Test | Checks |
|---|---|
| subscribe then publish | A node below subscribes; a matching local publish is sent down to it, once |
| wildcards | `+` and `#` match as `match_topic()` does |
| no broker | With no uplink connected, a reading from node A below reaches subscriber B below, and a local module's output reaches B - the LCD case |
| split horizon | A message from node A is not sent back to A, even when A subscribes to it |
| identity | Address 1 claims A; address 2 then claiming A is refused; address 1 claiming B is refused; a `set/` for another node is allowed and binds nothing |
| cross-node subscribe | A (bound) subscribes to B's topic: accepted, and A stays bound to A |
| outside org/project | Publish and subscribe outside `org/project/` refused |
| coalescing | Two values for one topic queued for one node while `sendDown()` fails: only the latest goes |
| queue limit | Past `SYSTEM_ROUTER_DOWNSTREAM_MAX` the oldest is dropped |
| resubscribe | A discovery from a node with no subscriptions queues a `resubscribe` to it |
| forgetNode (with step 5) | After `forgetNode(A)` nothing more goes to A, and a message queued earlier with `fromNode == A` is still safe to dispatch |
| uplink order | Both fakes connected: MQTT's used; only LoRa's: LoRa; none: messages stay queued and go when one connects |

The frame codec gets a host-side check (round trips, and the malformed packets: too short, too long,
no NUL, no `:`), run once rather than kept as a suite, unless a PlatformIO native test env turns out
easy to add.

## Hardware check

On LoRa boards (`ttgo`, `t3s3`, `heltec`), all on the new firmware, each as gateway and as node:

- readings from a node reach the broker through the gateway
- a `set/` from the dashboard reaches the node
- a wired input on one node from another node's reading works (the cross-node fix)
- gateway restart: subscriptions come back (both resubscribe triggers)
- gateway loses MQTT: role dropped after `SYSTEM_LORAMESHER_MQTTWAIT`, node holds messages and
  catches up when it returns
- a `Power_Lora` node still sleeps and joins (the refactor must add no work on the LoRaMesher task)
- an mDNS pair on one LAN still exchanges subscriptions and readings
- the same on 3.3.13 and, if `arduino-4` has got that far, 4.0

## Done when

- `test_router` and the existing suites pass on `c3_pico`.
- The hardware check passes.
- No change in flash or RAM worth noting.
- Every example still builds, `loramesher` and `all` especially, on 3.3.13 (and 4.0 if available).
