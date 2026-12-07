# Networking Phase 1 - ESP-NOW, route cost, uplink choice - detailed plan

Status: **plan, decisions taken 2026-12-06**. Nothing implemented. Builds on Phase 0, which is merged
to `main`. The specification is [NETWORK_ROUTING_PLAN.md](NETWORK_ROUTING_PLAN.md). The rules this
must follow are in [MESSAGE_ROUTING.md](MESSAGE_ROUTING.md); rule numbers below refer to it.

## Aim

The spec's Phase 1 is "WiFi application-level relaying via the AP, with depth-based subnets, and
ESP-NOW. Reaches the LCD case. Route advertisement and uplink selection with hysteresis."

It is done in two parts, and after the first we decide whether the second is still needed:

- **1a - ESP-NOW**, with both roles: uplink, and router for nodes below. It includes:
  - **route cost**, which replaces hop count;
  - **route advertisement**;
  - **uplink choice** by cost, with hysteresis;
  - **ESP-NOW chains**, so a node with an ESP-NOW uplink can relay for nodes below it, which extends
    range.

  This reaches both motivating cases:
  - **The LCD case:** a node with poor WiFi gets readings from a sensor node it can reach directly,
    with or without a broker anywhere.
  - **The building case:** nodes indoors reach a node with LoRa, which relays to a gateway.
- **1b - relaying through the node's AP**, only if 1a leaves a gap. See "Why ESP-NOW first".

Done when both cases work on hardware: nodes switch between MQTT and ESP-NOW as their WiFi comes and
goes, without flapping, and a chain of two ESP-NOW hops works.

## Why ESP-NOW first

Decided by Mitra, 2026-12-06. Relaying through the AP has problems that ESP-NOW doesn't:

| Problem | AP relaying | ESP-NOW |
|---|---|---|
| A child has one station interface | Joining a relay's AP means leaving the building WiFi | No association. A node keeps its WiFi and talks ESP-NOW on the same channel |
| Captive portal DNS | The relay's AP answers every DNS name with itself (`dnsServer.start(53, "*", ...)`). A child's MQTT would resolve the broker to the relay | No IP, no DNS |
| Subnets | Needs depth-based subnets and their collision checks | No IP, no subnets |
| Child limit | 4 stations by default, 10 at most, shared with phones on the portal | 20 peers, configurable cap |
| Open AP | Anything nearby can join and POST | Same exposure, but frames carry only our format, checked by `relayPermitted()` |
| Power | Associate and DHCP on every wake | Send a frame, get an ack. Suits `Power_Deep` leaves, as the spec says |

What AP relaying would add: children that are not ESP32 (ESP8266 is out of scope) and phones, which
already have the captive portal.

## Decisions (Mitra, 2026-12-06)

1. **ESP-NOW first,** AP relaying only if needed.
2. **ESP-NOW chains are in Phase 1.** Loops are prevented by route cost:
   - **A node below always costs more.** If A finds an ESP-NOW node B whose uplink is A, B's cost is
     already higher than A's. So the advertisement doesn't need to carry the parent.
   - **The remaining case is losing a route.** If A loses its route, B still advertises its old cost
     until it hears about it. Two guards:
     - A tells its nodes below "no route" **at once**: whenever its cost changes it sends each of them
       a `route` frame with the new cost, so B drops its route too;
     - after losing its route, A waits a **hold-down** (`SYSTEM_UPLINK_HOLDDOWN_MS`, a few seconds)
       before taking a costlier uplink, so B's stale cost has gone before A could pick B.
3. **Relaying:**
   - **Default:** on under `Power_Loop` only.
   - **Why:** `Power_Light` and `Power_Lora` pause WiFi between cycles, and `Power_Deep` turns it off,
     so a relay under those would miss its children's frames.
   - **A relay with nodes below** refuses any sleep that turns the radio off (`PauseWiFiBit`,
     `LightSleepBit`, `DeepSleepBit`), as a LoRa gateway does.
   - **A setting** (`espnow/relay`) overrides the default either way: for example, a solar node
     under `Power_Light` that should relay.
4. **No encryption** in Phase 1, leaving room for it. ESP-NOW's encryption allows only 6 encrypted
   peers and needs a key shared across the project; the frame's reserved flags field is the better
   place. Noted in SECURITY-REVIEW.md.
5. **Relays are found by ESP-NOW probes alone,** not by a vendor element in the AP's beacon. The spike
   showed the driver hides any element with Espressif's OUI, and we have no OUI of our own (option (c)
   in "Spike results", decided 2026-12-06). The org/project hash is a field in the probe and the
   answer, so relaying across projects later is a rule change, not a format change.
6. **Route cost replaces hop count** (Mitra's suggestion):
   - **Per link:** each link has a cost. Defaults:

     | Link | Cost |
     |---|---|
     | MQTT over WiFi | 1 |
     | ESP-NOW | 2 |
     | LoRaMesher | 10 |
     | GSM (later; data costs money) | 20 |

   - **Per route:** a route's cost is the sum along the path. So an ESP-NOW relay with MQTT behind it
     (2 + 1 = 3) beats one with LoRa behind it (2 + 10 + 1 = 13).
   - **"No route"** is 255.
   - **Hop count** is still published, for the dashboard.
7. **The startup-message fix (rules 7 and 10) waits.** Better fixes may come out of this phase.

## Spike results (step 1, 2026-12-06)

Run on a C3 Pico (node: station not connected) and a Heltec V3.2 (relay: on the real WiFi, channel
11). The code was throwaway, not in the repo.

| Question | Result |
|---|---|
| ESP-NOW v2, 1000-byte frames | **Yes.** Version 2, max data length 1470 on both chips. 1000-byte frames both ways, every one acked |
| Which MAC a relay in AP+STA mode receives on | **Both.** Frames to its STA MAC and to its AP MAC both arrive (54 and 55 of each). The source is the sender's MAC for the interface it sent on (`WIFI_IF_STA` → STA MAC). Use the STA MAC, as planned |
| `esp_wifi_set_channel` with the station disconnected | **Works.** The node's softAP followed to channel 11 and kept beaconing (the relay's scan saw it there) |
| Vendor IE seen during normal scans | **Only with a non-Espressif OUI.** The callback fires during `WiFi.scanNetworks()` (88 elements from other networks in 3 scans), but an element with Espressif's OUI `18:FE:34` never reaches it: the driver keeps that OUI for itself. With another OUI, the first scan found ours, with the right channel and STA MAC |
| ESP-NOW-only discovery (fallback tried) | **Works.** The node hops channels 1-13, sends a broadcast probe on each, and waits 200 ms. The relay answered on channel 11, about 1 s after the hop began |
| Broadcast probe and unicast answer | **Works**, every time |
| Flash and RAM cost on `c3_pico` | ESP-NOW adds **9,624 bytes of flash, 104 bytes of RAM** |
| Arduino 4.0 | The same code builds unchanged for both boards (pioarduino 61.04.00) |

**Decision 5 was revisited:** we can't use Espressif's OUI. Options:
- **(a)** Register an OUI or CID with the IEEE.
- **(b)** Use an unregistered CID-format value. The `FIOT` magic and the version byte make a clash
  harmless.
- **(c)** Drop the beacon element and find relays by ESP-NOW probes alone, channel by channel.

**Decided: (c)** (Mitra, 2026-12-06). It's what worked here, it removes the IE code and the OUI question, and it
doesn't disturb the AP any more than a scan does. A node needs it only when it has no relay: a
`Power_Deep` leaf keeps its relay and channel across sleeps, and probes only when that relay stops
acking. The advertisement becomes the payload of the probe's answer, with the same fields.

## Where things are now (after Phase 0)

| Piece | Where | What Phase 1 changes |
|---|---|---|
| Uplink interface | `src/system/uplink.h` | `hops()` becomes `cost()`, dynamic, with 255 for "no route" |
| Uplink choice | `System_Messages::addUplink()` / `activeUplink()` | Today: sorted once by fixed hops, first connected wins. Becomes a choice by cost, made in `loop()`, with hysteresis and hold-down |
| Resending subscriptions | `System_Messages::reQueueSubscriptions()`, called by LoRaMesher | Also called on every change of uplink (rule 26) |
| Router | `src/system/router.h/.cpp` | Unchanged. ESP-NOW is a third subclass. Addresses are `uint64_t`, so a MAC fits |
| Frame codec | `src/system/frame.h/.cpp` | Unchanged. ESP-NOW uses it as LoRa does |
| Message source | `MsgFromLoRaMesher`, `MsgFromMDNS` in `message.h` | Adds `MsgFromESPNow` |
| LoRaMesher's cost | Fixed at 1 | The gateway sends its own cost down, so a node's cost is 10 + the gateway's (rule 1's "Differences") |
| WiFi | `wifi.cpp`: AP+STA, one radio | Sets the channel when the station is not connected, so ESP-NOW can follow a relay |

Checked in Arduino-ESP32 3.3.13 (ESP-IDF 5.5):
- The core has the `ESP_NOW` library (`ESP32_NOW.h`: `ESP_NOW_Class`, `ESP_NOW_Peer`, `onNewPeer`,
  `getVersion()`, `getMaxDataLen()`).
- ESP-NOW v2 is there: `ESP_NOW_MAX_DATA_LEN_V2` is 1470 bytes. All our nodes are on 3.3.13 or later,
  so frames can be up to 1470 bytes and need no fragmenting. v1 (250 bytes) is not supported.
- Peer limits: `ESP_NOW_MAX_TOTAL_PEER_NUM` is 20, `ESP_NOW_MAX_ENCRYPT_PEER_NUM` is 6.
- `esp_wifi_set_vendor_ie()` and `esp_wifi_set_vendor_ie_cb()` are there, but not used: see decision 5.

## How it works

### Route cost

- `System_Uplink::cost()` replaces `hops()`. It is the cost from this node to the broker through that
  uplink, or 255 for no route.
  - **MQTT:** its link cost, 1 over WiFi.
  - **LoRaMesher:** 10 + the gateway's own cost. A gateway on WiFi has 1, so a LoRa node has 11. The
    gateway sends its cost down in a control frame (`route`, payload `<cost> <hops> <nodeid>` - the
    last two for display, added in step 6; older firmware's `toInt()` still reads the cost), when a
    node joins and whenever any of them changes. 255 while there is no gateway.
  - **ESP-NOW:** 2 + the relay's advertised cost.
- A node's **own cost** is its active uplink's `cost()`. That's what it advertises to nodes below it,
  on every link.
- **Hops** are counted alongside, for the dashboard (step 6), but never used to choose. A node's hops
  are the links between it and the broker: 1 on MQTT, the relay's or gateway's own hops + 1 otherwise.
  An ESP-NOW node gets its relay's from the answer and `route` adverts, a LoRa node from `route`.

### Finding a relay: probe and answer

A node looks for a relay only when it has none: at start, or after its relay stops acking. A
`Power_Deep` leaf keeps its relay and channel across sleeps (RTC memory) and starts with those.

1. **Probe.** On each channel in turn, 1 to 13, the node sends a short ESP-NOW **broadcast**: the
   probe, carrying its org/project hash. A node whose station is connected stays on its own channel
   and probes only there.
2. **Answer.** A relay that hears the probe answers with a **unicast** to the node, carrying its
   advertisement, if all of these hold: relaying is allowed, the org/project hash is its own, and it
   has capacity left. Before answering it waits a **random 0-50 ms**
   (`SYSTEM_ESPNOW_ANSWER_JITTER_MS`). That spreads out answers from relays that can't hear each other
   but can all hear the node, where the radio's own listen-before-talk can't help.
3. **Choose.** The node listens for the whole window on each channel (`SYSTEM_ESPNOW_PROBE_WINDOW_MS`,
   200 ms), collecting every answer, then picks the best of all of them: lowest cost, then strongest
   signal. Not the first to answer.

Why answers rarely clash: the radio doesn't transmit while it hears another transmission, and backs
off for a random time. Unicast answers are acknowledged, and retried by the hardware if they collide.
An answer is about 20 bytes, well under a millisecond on air, against a 200 ms window. The probe is a
broadcast and isn't acknowledged, so a lost probe just means the node tries again on its next search.

A full search takes 13 x 200 ms, under 3 s. While the node hops channels, its own captive AP hops
with it, as it does during a WiFi scan.

The advertisement, the payload of the answer and of the `route` frame (decision 2):

| Field | Size | |
|---|---|---|
| magic `FIOT` | 4 | So a stray ESP-NOW frame from another application is never taken for ours |
| version | 1 | 1 |
| kind | 1 | `P` probe, `A` answer, `R` route - added in step 3, so an answer and a relay's unprompted `route` can be told apart without relying on length |
| org/project hash | 4 | FNV-1a, 32 bit, little-endian, of `org/project` (`System_Router_MDNS::addressOf` uses the 64-bit form). Ignored only by a future cross-project rule |
| cost | 1 | The relay's own cost to the broker. 255 = no route (it can still deliver its own readings) |
| hops | 1 | For display only |
| capacity | 1 | Nodes it can still take below it. 0 = full |
| flags | 1 | Bit 0: relaying enabled |
| channel | 1 | The sender's WiFi channel, 0 = unknown. Added in step 4: the channel an answer is heard on can be one off, as the next channel along often hears it too |

A probe is the first three fields and the hash, 10 bytes; an answer or route all of them, 15. Message
frames on the same link start with an ASCII qos digit, never `F`, so the magic sorts the two apart.
Encoded and decoded by `src/system/advert.h`.

The relay's ESP-NOW address is the source of the answer: its STA MAC, which the spike showed works.

### Channel

ESP-NOW only works on the channel the radio is on, and with one radio that is the station's channel:

- **A node whose station is connected** is on its router's channel. It can only use relays on the
  same channel, which in practice means relays on the same WiFi. That is the case where WiFi is up but
  the router has no internet.
- **A node with no station connection** switches to the relay's channel (`esp_wifi_set_channel`),
  learned from the answer to its probe. Its own captive AP moves with it, so a phone on its portal drops and
  reconnects. That's acceptable: it already happens when the station changes channel.
- **A node in a chain** relays on the channel it uses for its own uplink, so the whole chain is on
  one channel. Nodes below it find that channel by probing.
- **When a relay's channel changes,** nodes below it stop getting acks. After `SYSTEM_ESPNOW_FAILS`
  consecutive failed sends, a node treats the uplink as disconnected and scans again. Its own nodes
  below then see its "no route" and do the same.

### The uplink side: `System_Uplink_ESPNow`

- `connected()`: a relay is chosen, and there has been no run of `SYSTEM_ESPNOW_FAILS` failed sends.
- `cost()`: 2 + the relay's advertised cost, or 255 if the relay has no route.
- `publish()` / `subscribe()`: `frameEncode` with `getMaxDataLen()`, then send to the relay.
- **Choosing a relay:** same org/project hash, capacity above 0, a cost lower than this node's own
  would become, then lowest cost, then best RSSI. When it changes relay, it calls
  `reQueueSubscriptions()` (rule 26).

### The router side: `System_Router_ESPNow`

- `subscribesUpstream` true: a tree link, like LoRa (rule 23).
- `sendDown()`: adds the node below as an ESP-NOW peer if needed, then sends. It returns false when
  there is no ack, so the message stays queued, as on LoRa.
- **Liveness:** a node below is forgotten (`forgetNode()`, and its peer slot freed) after
  `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS` with nothing heard from it (rule 28). That deals with path
  changes: the spec prefers liveness to notification, and this is it.
- **Sleeping nodes below:** a frame from a node triggers an immediate send of what is queued for it.
  A `Power_Deep` leaf wakes, sends, and gets its `set/` messages in the reply window before it sleeps
  again.
- **Capacity:** `SYSTEM_ESPNOW_CHILDREN_MAX` (default 10, under the 20-peer limit). It is advertised,
  and a full relay ignores new nodes.

### The link module: `System_ESPNow`

- A `System_Base` in the system group, like `System_LoraMesher`. It has an uplink and a router, and
  forwards `dispatch()` and `loop()` to the router.
- Behind a build flag, `SYSTEM_ESPNOW_WANT`, like `SYSTEM_MDNS_WANT`, so a board that is short of
  flash can leave it out.
- Settings, persisted like other settings: `espnow/relay` (decision 3), `espnow/enabled`.
- Receive: `onReceive` runs in the WiFi task. It decodes the frame, then:
  - **downstream** frames go to `messages->queueIncoming(..., MsgFromESPNow)`;
  - **upstream** frames and subscriptions go to the router's `upstreamFrom()` / `subscribeFrom()`
    (rule 6), which are already safe from another task.
- Answers probes with its current cost and capacity, when relaying is allowed (see "Finding a
  relay"). With no route it still answers (cost 255), so a node below can get its readings (the LCD
  case).
- When its own cost changes, sends a `route` frame with the new advertisement to every node below
  it, so they learn at once, in particular that the route has gone (decision 2).

### Uplink choice in `System_Messages`

This replaces "first connected in fixed order":

1. Candidates: connected uplinks.
2. Lowest `cost()` wins. 255 ("no route") loses to any route, but is still used when nothing else is
   connected: the LCD case, where the parent still delivers its own readings. On a tie, the order the
   uplinks were added.
3. **Hysteresis:** keep the active uplink while it is connected, unless another has been cheaper for
   `SYSTEM_UPLINK_SWITCH_MS` (default 30 s). Switch at once if the active one disconnects.
4. **Hold-down:** after the active uplink loses its route, take only a costlier one once
   `SYSTEM_UPLINK_HOLDDOWN_MS` has passed (decision 2).
5. On a switch: `reQueueSubscriptions()` (rule 26), and report it (a debug line, and `/status`,
   step 6).

The choice is made in `loop()` and remembered, so `activeUplink()` stays cheap. That matters because
it's called for every queued message.

## Steps

Each step builds on both cores (3.3.13 and 4.0) and leaves the tests passing.

1. **Spike, on two boards, thrown away afterwards - done 2026-12-06, see "Spike results".** Confirm before relying on them:
   - ESP-NOW v2 between two 3.3.13 nodes, with a 1000-byte frame;
   - which MAC (STA or AP) a node in AP+STA mode receives ESP-NOW on;
   - that the vendor IE callback sees our IE during the WiFi state machine's normal scans (it does not
     with Espressif's OUI - see "Spike results");
   - that `esp_wifi_set_channel` works while the station is disconnected, without breaking the
     captive AP;
   - the flash cost of the ESP-NOW library on `c3_pico` (about 73% of `min_spiffs` today).

   Also build the spike on 4.0 to check the `ESP_NOW` library's API is the same.
2. **Route cost and uplink choice - done 2026-12-06** (not yet on LoRa hardware; tests in `test_router`).
   - `hops()` becomes `cost()`.
   - `System_Messages` makes the choice in `loop()`, with hysteresis, hold-down and
     `reQueueSubscriptions()` on a switch.
   - LoRaMesher: the gateway sends its cost down in a `route` control frame, and a node's cost is
     10 + that, or 255.
   - Tests with fake uplinks.
3. **Route advertisement codec - done 2026-12-06** (tests in `test_advert`). `src/system/advert.h/.cpp` encodes and decodes the probe and the
   advertisement (the answer and `route` frames). Tests.
4. **`System_ESPNow` - done 2026-12-06** (`src/system/espnow.h/.cpp`; on hardware: a C3 with no WiFi
   found the Heltec gateway on channel 11 and its readings reached the broker at cost 3; `set/` down
   not yet checked). Found on the way, and in the code:
   - A node that took a relay while it had no route (e.g. MQTT not up yet at boot) kept it after MQTT
     came up, and so stayed a node below it, invisible to that relay's probes. It now drops the relay
     once `System_Messages` has moved to something cheaper (`dropRelayIfNotNeeded`), and does not
     search in the first `SYSTEM_ESPNOW_STARTUP_MS` (20 s) after boot.
   - A relay answers every probe except from the relay of the uplink it is actually using (Mitra,
     2026-12-06): with routes, cost alone prevents a loop; only between nodes with no route (the LCD
     case) is that refusal needed.
   - Loops between nodes with no route (which may pick each other): a relay drops its relay if that
     relay sends up through it, and every router now refuses a topic claiming its own node id
     (`relayPermitted`), so a message cannot go round a loop more than once.
   - Received frames are queued by the WiFi task and handled in `loop()`, so `sendTo()` can wait for
     the send callback without risk of a lock-order stall.
   - The relay's channel was taken from where its answer was heard, which can be one off as the next
     channel along often hears it too. The answer (and route) now carry the sender's channel.
   Was: **`System_ESPNow`**, with its uplink and router, receive path, probe and answer (jitter, window,
   best of all answers), and `route` frames on a change of cost.
   Add `MsgFromESPNow`. Tests through the fake link where they make sense, since the router logic is
   Phase 0's.
5. **Relay power and limits - done 2026-12-06** (on hardware: a C3 on `Power_Deep` goes straight back
   to its relay on every wake, from RTC memory, and its readings get through). Checked on hardware
   2026-12-07, after the fixes below: the sleep veto (a `Power_Deep` relay, LoRa left out of the build
   so it could not hold it awake, logged "sleep refused by espnow" while the C3 was below it, and
   slept every cycle once the C3 was gone); `espnow/relay` both ways; and expiry of a node below
   (with the timeout cut to 3 minutes - see hardware check 5).
   Found on the way: a leaf back on its relay sent its queued messages before the radio was ready,
   got five failures in milliseconds and dropped a good relay - so failures must also span
   `SYSTEM_ESPNOW_FAIL_MS` (3 s), and WiFi still starting counts as busy.
   Found later, in step 6 (2026-12-07), both fixed:
   - A relay forgot each node below as soon as it heard from it: `loop()` took `now` before handling
     received frames, which then set `lastHeard` later than `now`, and `now - lastHeard` wrapped. Its
     subscriptions went too, so nothing sent down - `route`, `set/` - could reach a node below.
   - A `Power_Deep` leaf that lost its relay never found another: its search waited out
     `SYSTEM_ESPNOW_STARTUP_MS` (20 s), which is when its 20 s wake ended. Now a deep-sleep wake skips
     that wait when ESP-NOW was the last uplink used (`rtcUsedESPNow`), and sleep waits for a search
     in progress. Checked by holding the gateway off for 100 s: the leaf dropped it, searched on its
     next wake, and took it again once it was back.
   And testing `espnow/relay` (2026-12-07): setting it to 0 stopped new nodes and probe answers, but
   a node already below went on being relayed, and a node refused would never have known - ESP-NOW
   acks a frame in the radio, so it saw no failures. A relay now tells a node it will not take, and
   every node below when relaying goes off, with a route advert whose relaying flag is clear; the
   node drops it and searches (MESSAGE_ROUTING.md rule 36a).
   The same test showed a leaf with no WiFi losing a good relay a second after taking it: its
   periodic WiFi scan hops every channel and leaves the radio where it ended, so every send failed
   (84 in 3 s) until it dropped the relay and searched again. `loop()` now puts the radio back on the
   relay's channel whenever the station is not connected and nothing is scanning or searching.
   Was: **Relay power and limits.**
   - Relaying defaults by power mode, with the setting to override.
   - A relay with nodes below refuses sleep that turns the radio off (`okToSleep`).
   - Liveness timeout and peer slots.
   - The prompt send to a sleeping node below when it is heard from.
6. **Visibility - done 2026-12-07** (on hardware: the gateway publishes `frugal_iot/uplink` "MQTT
   frugaliot.naturalinnovation.org", `cost` 1 and `hops` 1 at boot; a node below is not yet checked,
   nor the dashboard). As built:
   - `System_Uplink` gained `hops()` and `parent()`, display only. The parent is the relay's nodeid
     (ESP-NOW, worked out from its MAC, as `System_Frugal` makes its own), the gateway's (LoRa, from
     the `route` payload, now `<cost> <hops> <nodeid>`) or the broker's host name (MQTT).
   - `System_Messages::publishRoute()` publishes the three topics retained, on any change, once there
     is an uplink. `/status` has an `uplink ... cost N hops N` header line, and the portal an "Uplink"
     line (refreshed with the WiFi and MQTT lines). The ESP-NOW and LoRaMesher modules list
     `<id>/below <nodeid> <address>` for every live node below; their full forms add the relay or
     gateway. A router re-sends `route` when the hops change as well as the cost.
   - The schema is in frugal-iot-server (`config.d/schema/`), not frugal-iot-client: three leaves in
     the `frugal_iot` module. The client's card does not show `frugal_iot` leaves other than its
     identity ones, so the dashboard needs a line in `cards.js`'s `renderDeviceSection()`.
   Was:
   - `/status` and the captive page show the active uplink, its cost, hops and parent, and a relay's
     nodes below.
   - Publish `frugal_iot/uplink` (link type and parent nodeid), `frugal_iot/cost` and
     `frugal_iot/hops`.
   - Add schema entries in `modules.yaml` in frugal-iot-client, so the dashboard can show them.
7. **Docs - done 2026-12-07.** As built:
   - MESSAGE_ROUTING.md: rules 1, 6, 26 and 28 now name the Phase 1 code, and their "Differences"
     are gone or narrowed; new "Route rules" 30-39 (cost, choice, hysteresis and hold-down, `route`
     to nodes below, relay choice and answering, dropping a relay, downstream from the relay only,
     the own-nodeid refusal, publishing the route). Found writing them: LoRaMesher accepts a frame
     marked downstream from any node, not only its gateway. Fixed (Mitra, 2026-12-07): any downstream
     frame not from `gatewayNodeAddress` is now dropped, with a message, as `resubscribe` and `route`
     already were. Checked on hardware the same day (two Heltec V3.2s, `heltec_gateway` and
     `heltec_node`): an LED `set/` from the dashboard reached the node over LoRa and was taken as from
     its gateway, and the gateway did not apply it to itself - so the frame's source is the
     gateway's address, as the check assumes.
   - Found on hardware afterwards (2026-12-07), the first `set/` from the dashboard to the ESP-NOW leaf:
     it reached the leaf, but the relay applied it to itself too - saved `ledbuiltin.on` and echoed it
     as its own. `System_Message::parse()` cut this node's prefix off every topic without checking it
     matched, and nodeids in a project are all one length. Older than Phase 1, and true of LoRa
     gateways and mDNS peers too; it showed only now because nothing had sent a `set/` through a relay
     before. Fixed: twig, module, leaf and the set flag are filled in only for this node's topics.
     Test: `test_set_for_other_node_not_applied`.
   - CLAUDE.md's Routing section rewritten for route cost and ESP-NOW.
   - `examples/espnow`: one sketch, relay envs `c3_pico` and `nodemcu-32s`, leaf env
     `c3_pico_leaf` (Power_Deep, an SHT, no WiFi). Built against the working tree, not yet on
     hardware. No `platform.h` yet, as that is generated at release.
   - The wiki.
   Was: MESSAGE_ROUTING.md (rule 1's difference resolved; add the ESP-NOW rules), CLAUDE.md's
   Routing section, the wiki, and an example sketch showing a relay and a node below it.

## Tests

On one board, in `test/`, alongside `test_router`:

| Test | What it checks |
|---|---|
| `test_choice_lowest_cost` | Lowest cost wins; ties keep insertion order |
| `test_choice_route_beats_none` | Any route beats 255; 255 is used when it is all there is (LCD case) |
| `test_choice_hysteresis` | A cheaper uplink takes over only after `SYSTEM_UPLINK_SWITCH_MS`; a disconnect switches at once |
| `test_choice_holddown` | After losing its route, a costlier uplink is taken only after `SYSTEM_UPLINK_HOLDDOWN_MS` |
| `test_switch_requeues` | Subscriptions go to the new uplink after a switch (rule 26) |
| `test_route_published` | `frugal_iot/uplink`, `cost`, `hops` go up once there is an uplink, and again only on a change; `/status` header |
| `test_route_told_to_nodes` | A node below is told `<cost> <hops> <nodeid>`, again when only the hops change; the router lists it as `below` |
| `test_advert_roundtrip` | Advertisement encodes and decodes; wrong magic, version or length rejected |
| `test_advert_other_project` | Another project's hash is ignored, in a probe and in an answer |
| `test_probe_picks_best` | Of several answers in the window, the lowest cost wins, then the strongest signal; not the first |
| `test_relay_requires_lower_cost` | A relay whose cost isn't lower than this node's would be is never chosen |

For hysteresis and hold-down, the choice takes "now" as a parameter, so the tests don't wait.

## Hardware check

Boards: Mitra has a C3 Pico and two Heltec V3.2s, and two USB ports. The third board can run from a
USB charger whenever it doesn't need logging; each test says which one that is.

1. **LCD case, no broker anywhere.**
   - Boards: C3 Pico as the "LCD" node, Heltec B as the sensor node. Both with WiFi credentials
     for an SSID that doesn't exist.
   - Check: the C3 wires from B's uptime, and its LED follows it over ESP-NOW.
   - **Passed 2026-12-07**, wired to B's LED instead of its uptime (uptime only rises, so a
     hysteresis on it flips once). Both flash-erased, with credentials for `NoSuchNet` set over serial,
     A switched off. The C3 took B at cost 255 (rule 31) and kept it through its WiFi scans; B's LED
     was toggled over serial every 30 s and the C3's followed. The first try did not: `Actuator::
     dispatch()` passed messages to its inputs only for its own module, so a wired value never
     arrived. Wiring to the same module on another node had worked only by the `parse()` bug fixed
     earlier the same day. Fixed as `Control::dispatch()` does it; `test_actuator_wired_from_other_node`.
2. **WiFi comes and goes.**
   - Boards: as in test 1, but both on the real WiFi and broker.
   - Steps: turn off the C3's WiFi (`~set` a bad SSID), then turn it back on.
   - Check: it moves to ESP-NOW after the hold time and back to MQTT afterwards, with no flapping.
   - **Passed 2026-12-07**, losing the broker rather than the WiFi: the C3's MQTT hostname was set to
     an unknown host over serial and back 5 minutes later (turning the WiFi off would have cut this
     session off). B was `heltec_gateway_espnow`, the C3 the new `c3_pico_espnow_mqtt`; the C3 enrolled
     for the first time. Off at 19:21:39; on ESP-NOW through B at cost 3 by 19:21:44 (hold-down); B
     published 42 of its messages to the broker meanwhile. Back at 19:26:43, and on MQTT at 19:27:13
     (hysteresis), dropping B; no switch after that. An unprompted 1 s MQTT drop at 19:21:12 started a
     search but no switch. Not covered: finding the relay's channel with no WiFi of its own (check 1
     covers it while scanning). The C3 does not tell B it has left, so B keeps it below - and sends
     it its `set/` messages, which it also gets over MQTT - until the 30-minute expiry.
3. **Building case.**
   - Boards: Heltec A as LoRa gateway (MQTT); Heltec B as LoRa node with no WiFi, relaying on
     ESP-NOW; C3 Pico with no WiFi as B's ESP-NOW node below.
   - Check: the C3's readings reach the broker through B and A, and a `set/` from the dashboard
     reaches the C3. B's cost is 11, the C3's 13.
   - USB: B and C3 logged; A on a charger.
   - **First run, 2026-12-07**: the C3 took B as its relay (cost 13, 3 hops), and B sent its readings
     on over LoRa, about one message per 13.5 s slot (rule 10). A `set/` from the dashboard reached
     the C3 through A and B in its next wake. But none of the C3's readings reached the broker: A
     bound B's LoRa address to B's own nodeid and refused everything B relayed. A LoRa node had
     always been assumed to be a leaf. Fixed by letting one address claim several node ids, released
     by `forgetNode()`. Also found: B's queue replaced its own discovery message with the C3's and back
     again, as both are on `org/project`. Fixed in `sendRemote`.
   - **Passed 2026-12-07** with both fixes: A logged "address D3B8 also relays for esp32-3c7ab8",
     and the C3's battery reading reached the broker through B and A. B's queue now keeps its own
     discovery and the C3's apart. It passed again after A was restarted (to add the LoRa expiry,
     `System_Router::expireNodes`, 2 hours): B's and the C3's subscriptions came back to A
     within a minute. A's MQTT connection dropped once for a second at 16:40, telling B "no route"
     and then route 1 again; cause not found, as with the "Missing or Wrong packet" seen earlier.
4. **ESP-NOW chain.**
   - Boards: Heltec A on WiFi and MQTT, relaying on ESP-NOW; Heltec B with no WiFi, an ESP-NOW node
     of A and relaying; C3 with no WiFi, an ESP-NOW node of B.
   - Check: the C3's readings reach the broker and a `set/` reaches it.
   - Then take A off the WiFi. Check: B and the C3 go to "no route" with no loop, and recover when A
     is back.
   - **First run, 2026-12-07.** B (WiFi, but built with no broker; also a LoRa node of A) took A as
     its ESP-NOW relay at cost 3, and the C3 B at cost 5; the C3's readings reached the broker and an
     LED `set/` reached it. A was taken off the broker by setting its MQTT hostname to an unknown host
     over serial (not the WiFi, which would have cut this session off). Two faults:
     - **A loop for 47 s.** A kept the LoRa gateway role for `SYSTEM_LORAMESHER_MQTTWAIT` (then 60 s)
       after losing MQTT. B, never told A's cost over LoRa (A held its subscriptions on ESP-NOW only),
       took it to be on MQTT and went to LoRa at cost 11; A, with no route, then took B as its ESP-NOW
       relay. Costs counted up (13, 23, 25) until A dropped the role. Messages did not go round: B
       refused its own coming back (rule 38). Fixed by cutting the grace to 3 s (Mitra), checked from
       `loop()`.
     - **No way back to the cheaper route.** Once A was back, B stayed on LoRa (11) rather than ESP-NOW
       (3): a relay with nodes below and a route never searched. Now it searches every
       `SYSTEM_ESPNOW_RESEARCH_MS` (10 min) while a relay could be cheaper.
     - **Rerun with both fixes, passed.** A dropped the gateway role 3 s after losing MQTT; no loop, no
       count-up, and the loop guard never fired. B was on LoRa for 5 s while LoRaMesher passed the
       change on, then on A over ESP-NOW at 255 (rule 31). A was back on MQTT at 18:35:11 and B on
       ESP-NOW at cost 3 by 18:36:14 (built with a 2-minute search interval for the test). The C3 had
       moved to A directly while B was being reflashed, so the rerun tested A and B only; the chain was
       shown in the first run.
     - Also: the C3 had the test suite's settings on its LittleFS (a hysteresis wired to its LED), so it
       sent `set/ledbuiltin/on` every wake - erase a board's flash after `pio test`.
5. **Sleeping leaf.**
   - Boards: the C3 on `Power_Deep` as an ESP-NOW node below B.
   - Check: readings arrive, and `set/` messages reach it in its wake window.
   - **Expiry of a node below, checked 2026-12-07**: a gateway built with
     `SYSTEM_ESPNOW_CHILD_TIMEOUT_MS=180000` forgot the C3 three minutes to the second after it was
     unplugged, with its subscriptions. A first try at the real 30 minutes showed nothing, but that
     capture lost two stretches of serial output (10 and 15 minutes, seen as jumps in LoRaMesher's
     clock), one of them over the moment it was due - so capture every line with its own timestamp.
   - **Passed 2026-12-07**, with the C3 directly below Heltec A (gateway on MQTT) rather than below B:
     readings arrive, and an LED `set/` from the dashboard reached it in its wake window - once the
     relay stopped applying it to itself (see step 7).

## Done when

- Steps 1-7 are complete. The tests pass on the C3 Pico, and everything builds on 3.3.13 and 4.0.
  4.0 checked 2026-12-07 in a scratchpad copy of the demo on pioarduino `61.04.00` (Arduino 4.0.0):
  `c3_pico_espnow` (76.1% of `min_spiffs`) and `heltec_gateway_espnow` (LoRa + ESP-NOW, 49.0%) both
  build with no warnings. OneWireNg 0.14.2 builds there, and LoRaMesher pins RadioLib `^7.1.2`, so
  RadioLib 8 does not reach it - both were listed as 4.0 risks in ARDUINO_4_PLAN.md.
  Rebuilt after the hardware-check fixes, 2026-12-07: both still build with no warnings
  (`c3_pico_espnow` 76.1%, `heltec_gateway_espnow` 49.1%).
- Hardware checks 1-5 pass. **All passed by 2026-12-07** - see each check for what it found.
- Mitra has decided whether 1b (AP relaying) is still needed. If it is, it gets its own plan.
  **Decided 2026-12-07: not needed.**

## Open questions

- **The mDNS uplink** (rules 24 and 25, a later phase) can reuse step 2's uplink choice unchanged. Its
  link cost, and whether MQTT and mDNS on the same WiFi share an arrival link (rule 5), are decided
  then.
- **802.11 LR (Phase 2)** with ESP-NOW: `esp_wifi_set_protocol` per interface. The spike could check
  whether it can be set without breaking the AP for phones.
