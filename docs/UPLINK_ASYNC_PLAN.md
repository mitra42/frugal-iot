# Asynchronous uplinks, and a priority queue - plan

Status: **done** 2026-12-09, on `uplink-async`: steps 0-5 and hardware checks 1-5. The
interim fix (below) was tried on `network-routing-lr` and left out of its merge; it is step 0 here.

## Why

Found during the Phase 2 (802.11 LR) hardware check, on a Heltec V3 LoRa gateway that is also an
ESP-NOW relay (`heltec_gateway_espnow`):

- `System_Messages::sendOutgoingQueued()` sent **every** queued message in one `loop()` pass.
- Every message goes out at QoS 1, and arduino-mqtt (256dpi, 2.6.0) waits in `lwmqtt_cycle_until()`
  for the broker's PUBACK before `publish()` returns: about **500 ms per message** from here, up to
  the library's 1 s timeout. lwmqtt has a `skip_ack` option, but arduino-mqtt does not expose it,
  and its `lwmqtt_client_t` is private.
- Timing each module's `loop()` showed `System_Messages::loop()` taking 0.5-2 s, regularly, in
  steps of about 500 ms. Everything else on the node waits that long: on this gateway, the answer
  to an ESP-NOW probe went out ~1 s after the probe arrived (6 s at boot), and the prober had
  stopped listening after 200 ms. So no node could take a gateway on a real broker as its relay.
- `LOCK_LISTS` is held throughout, so LoRaMesher's receive task waits too.

The same applies to any uplink whose send is slow, and to subscriptions (SUBACK).

### The interim fix (tried 2026-12-08, not merged)

- `sendOutgoingQueued()` sends **one** message upstream per pass (mDNS still gets every message).
  A stall is now at most one broker round trip.
- A search on one channel only (station connected) listens `SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS`
  (2 s) instead of 200 ms.

With both, the gateway answered in 400 ms and the node took it. It does not remove the stall, only
bounds it, and a node hopping channels (200 ms each) can still miss a busy gateway. Until step 0 is
done, `main` has the stall: a gateway on a real broker can miss every ESP-NOW probe.

## Aim

1. **Nothing waits on the network in the main task.** A slow uplink delays only its own messages.
2. **Our outgoing queue stays the one copy of a message until an uplink confirms it**, so a message
   handed to an uplink that then fails, or is switched away from, goes out on the next uplink
   instead of being stranded or lost. Switching uplinks with messages queued is the normal case,
   not an edge case: it happens whenever MQTT drops.
3. **Urgent messages first** (rule 10 of `MESSAGE_ROUTING.md`, listed there under "Differences"):
   readings ahead of descriptions, discovery and startup echoes.

## Design

### A message's life

```
module -> sendRemote() -> outgoing (by priority) -> uplink.send() -> inFlight -> confirmed: gone
                                ^                                           |
                                +---- failed, timed out, or uplink switched +
```

- **`outgoing`** keeps the coalescing it has now: a newer value on the same topic replaces a queued
  one (`sendRemote`).
- **`inFlight`** (new) holds what an uplink has taken but not yet confirmed: the message, the uplink,
  an id from the uplink, and when it was sent. It cannot be coalesced, as it is already on the wire.
- **Confirmed:** dropped.
- **Failed or timed out** (per uplink: `confirmTimeoutMs()`), **or the uplink that holds it is no
  longer the active one, or disconnects:** it goes back to the front of its priority in `outgoing`,
  unless a newer value for the same topic has been queued meanwhile, which then wins.
- **A confirmation arriving after the message was put back** is ignored, and the message is sent
  again: a duplicate, which `MESSAGE_ROUTING.md` already accepts ("Duplicates are accepted"; almost
  everything is a state).

### The uplink interface

`System_Uplink::publish()`/`subscribe()` return `bool` today: false means "not now, retry". They
become:

```cpp
enum System_Send : uint8_t { SEND_NOT_NOW, SEND_DONE, SEND_IN_FLIGHT };
virtual System_Send send(const System_Message& m, uint32_t& id);  // publish or subscribe
virtual uint8_t room();                    // How many more it can take in flight now; 0 = not now
virtual unsigned long confirmTimeoutMs();  // After this, an unconfirmed one goes back
// The uplink reports, from any task:  System_Messages::confirmed(this, id, ok)
```

- **`SEND_DONE`**: known delivered already, so it never enters `inFlight`. ESP-NOW (acked by the
  radio before `sendTo()` returns), mDNS, and MQTT on ESP8266 stay synchronous and return this. Their
  change is the signature only.
- **`SEND_IN_FLIGHT`**: MQTT on ESP32, once asynchronous. Confirmed later.
- **`confirmed()`** is called from another task (the MQTT task, or esp-mqtt's), so it only posts to
  a small queue under `LOCK_LISTS`; `System_Messages::loop()` applies it.
- **LoRaMesher** stays as it is for now: `SEND_DONE` once the frame is in LoRaMesher's own TX queue.
  A frame still in that queue when the uplink switches is lost, as today;
  `SYSTEM_LORAMESHER_TXQUEUE_MAX` keeps that small. Confirming on transmission is an open question.

### Priority

Three classes, kept as three lists (or one list ordered by class), set where the message is made:

| Class | What | Set in |
|---|---|---|
| 0 urgent | readings and wired `set/`s (`OUT::set`, `sendWired`); subscriptions; `route`; `frugal_iot/uplink`, `cost`, `hops` | the default |
| 1 normal | echoes of a `set/` received while running | `maybeEcho` |
| 2 background | startup descriptions (`discover`), periodic discovery, startup echoes (rule 7, `MsgFromFS`) | the callers, by a flag |

`sendOutgoingQueued()` takes the first message of the highest class the active uplink has room for.
Within a class, first in first out, as now. ~~A background message waits only while urgent ones keep
arriving, and readings are sent only on change, so it is not starved for long.~~ Wrong - see hardware
check 3: a noisy reading changes every cycle, and on LoRa that alone fills the link. So urgent and
non-urgent take turns (Mitra's countdown, 2026-12-09): a non-urgent message goes after the urgent ones
queued before it (`urgentBeforeNext`).
`SYSTEM_DISCOVERY_QUEUE_MAX` stays, to bound memory, but no longer holds up a reading.

This works whatever is decided about MQTT below, and is step 1.

### MQTT: two ways to make it asynchronous

Both fit the interface above, and both leave ESP8266 on synchronous arduino-mqtt (no threads there;
an ESP8266 cannot relay ESP-NOW or LoRa, so the stall matters less).

**(A) arduino-mqtt in a task of its own (ESP32).** The task owns the client entirely, since
`MQTTClient` is not thread-safe: connect and backoff, enrolment (its HTTP request blocks too),
`loop()`, publish, subscribe. The main task hands it one message at a time through a FreeRTOS queue
and gets `confirmed()` back. Incoming messages already go through `queueIncoming()`. A hostname
change, disconnect or credential reset becomes a request to the task.
- One MQTT implementation, and the connection code we have tested stays.
- One message in flight at a time, so about two messages a second at ~500 ms per round trip, which
  is what we get now - but without blocking anything.

**(B) esp-mqtt** (ESP-IDF's own client, `mqtt_client.h`, in the ESP32 core). Its own task connects,
reconnects and keeps alive. `esp_mqtt_client_enqueue()` does not block, and
`MQTT_EVENT_PUBLISHED` (with the message id) confirms. Events: `CONNECTED` (with session present),
`DISCONNECTED`, `DATA` (a large message arrives in pieces we would join), `SUBSCRIBED`, `ERROR`.
- `System_MQTT` would be largely rewritten for ESP32 as an event handler: two MQTT implementations
  to keep, ESP32 and ESP8266, behind one `System_Uplink_MQTT`.
- TLS through its own config (the root CA from `rootCAForServer()`), not `WiFiClientSecure`.
- Could have several in flight at once. But only a few at a time should be handed over: anything in
  its outbox is out of our queue, so loses its priority, and is resent by esp-mqtt on reconnect even
  after we have switched uplink - the stranding that aim 2 is about.
- Flash cost unknown; to measure.

**My recommendation: (A).** It is the smaller change, keeps one implementation, and the in-flight
list gives us what esp-mqtt's outbox would, under our own control.

### Things the task touches

- **Sleep:** `System_MQTT::okToSleep()` counts messages in flight as well as queued.
  `esp_light_sleep_start()` stops both cores, so the MQTT task holds `loopLock` (as the main loop
  does, `power.cpp` "External sleep") while it publishes, or sleep is refused while anything is in
  flight. `Power_Lora`'s `WIFI_PAUSED` must stop the task using the socket.
- **Watchdog:** the task resets its own, or is subscribed to none; a TLS connect can take seconds.
- **`/status`:** `mqtt` full form adds `inflight`. `messages` (or the header) shows queued by class.

## Decisions (Mitra)

1. **(A) or (B)** for MQTT.
   Answer: A 
2. **The priority classes**: are the three above right, and is anything in the wrong one?
   Answer: B - yes look good, make it an enum 
3. **In flight per uplink**: 1 for MQTT to start with (keeps priority strict), raise later if
   startup bursts are too slow.
   Answer: Yes, I think 1, since maximum added delay would be one time around loop.  Alternatively 2 might make sense - 1 in the process of being sent, and one the thread will start on as soon as the first is done, so it doesnt wait for the loop. 
4. **The interim probe window**: keep `SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS` at 2 s, or go back to one
   200 ms window once the gateway no longer stalls (step 4 measures it).
   Answer: Your decision, I don't have sufficient information
   Claude: keep 2 s. It costs only a longer search, and only when the station is connected; it also
   covers any other answerer with a slow `loop()`. Step 4 records the answer times anyway.
5. **Branch**: `uplink-async`, off `network-routing-lr` (which has the interim fix), or off `main`
   once LR is merged.
   Should merge LR, minus the interim fix, then branch off main
   Claude: with 3, take 2 (no idle gap between messages). Priority is still strict apart from the
   one waiting, which is fine.

## Steps

0. **The interim fix**, as above, first on the branch, so the gateway relays while the rest is
   built. **Done 2026-12-08** on `uplink-async`, with the docs: `CLAUDE.md` (ESP-NOW, the probe
   window) and `MESSAGE_ROUTING.md` "Differences" (one message upstream per pass). Step 3 makes the one-per-pass limit unnecessary for MQTT, and step 4 decides the window.
1. **Priority** - three classes, set at the sources in the table; `sendOutgoingQueued()` takes the
   highest. Still synchronous. Fixes rule 10, and `MESSAGE_ROUTING.md`'s "Non-urgent messages"
   difference goes. **Done 2026-12-08**: `System_Priority` (an enum) in `system/message.h`, a
   last parameter on `send()`/`sendRemote()`/`IO::send()` defaulting to urgent; the `discover()`s,
   `quickAdvertise` and `maybeEcho` pass theirs. `outgoing` is kept in order as messages are queued,
   so `sendOutgoingQueued()` is unchanged. A coalesced message takes the more urgent class and moves.
   Limit: a message relayed up from a node below is urgent whatever it is, as the frame does not
   carry its class - noted in `MESSAGE_ROUTING.md` "Differences". Tests `test_priority_order`,
   `_coalesce`, `_echo`, `_discover` in `test_router`.
2. **The uplink interface and `inFlight`** - `send()`/`room()`/`confirmTimeoutMs()`/`confirmed()`;
   put back on failure, timeout or switch; coalescing against queued but not in-flight messages.
   Every existing uplink returns `SEND_DONE`/`SEND_NOT_NOW`, so behaviour is unchanged until step 3.
   **Done 2026-12-08**. One change from the design above: `publish()`/`subscribe()` stay as they are,
   and `System_Uplink::send()` is a virtual whose default calls them and returns `SEND_DONE` or
   `SEND_NOT_NOW` - so ESP-NOW, LoRaMesher and MQTT are untouched, and only an asynchronous uplink
   overrides `send()`. `room()` defaults to 1 and `confirmTimeoutMs()` to `SYSTEM_UPLINK_CONFIRM_MS`
   (10 s). `outgoingCount()` counts what is in flight too, so discovery's backpressure and MQTT's
   `okToSleep()` wait for it. Still one message up per pass (step 0) until step 3. Tests
   `test_inflight_*` in `test_router`, with `Uplink_Fake::async`.
3. **MQTT asynchronous on ESP32**, as decided in 1. **Done 2026-12-08** (`SYSTEM_MQTT_TASK`, on any
   ESP32 unless `SYSTEM_MQTT_SYNCHRONOUS`). A task, "mqtt", owns the client: enrolment, connect and
   backoff, `client.loop()`, publish and subscribe, all in `System_MQTT::service()`, which ESP8266
   still calls from `loop()`. `System_Uplink_MQTT::send()` copies the message into a
   `System_MQTT_Job` on a FreeRTOS queue `SYSTEM_MQTT_INFLIGHT` (2) long and returns
   `SEND_IN_FLIGHT`; the task confirms each. `sendOutgoingQueued()` now stops after one only for
   `SEND_DONE`, so MQTT takes as many as `room()` allows. Things that crossed tasks:
   - `connected()` is a flag the task keeps, so LoRaMesher, the portal and `okToSleep()` never touch
     the client.
   - `setup_after_mqtt()` (LoRaMesher's gateway role) runs from `loop()`, on a flag the task sets.
   - A connection with no session re-queues the subscriptions (`reQueueSubscriptions()`) rather than
     `reSubscribeAll()`, which would hold the lists' lock, and so `loop()`, for every round trip.
   - A hostname change and `prepare()`'s disconnect are requests the task applies.
   - The boot no longer waits for the first connect in `setup_after_wifi()`.
   - Sleep: nothing is in flight when `okToSleep()` allows one (`outgoingCount()` counts it), and a
     node whose MQTT is connected is a LoRa gateway, which refuses LoRaMesher's light sleep - so the
     task does not hold `loopLock`, which would stall `loop()` behind each publish again.
   - Watchdog: the task is not subscribed to it.
   - `/status?full` `mqtt` adds `inflight`.

   - The client's ack timeout is `SYSTEM_MQTT_TIMEOUT_MS` (5 s) in the task. At arduino-mqtt's 1 s,
     against a ~500 ms round trip, D failed a QoS 1 publish with lwmqtt's -9 (no PUBACK in time) and
     reconnected every few minutes; the synchronous build keeps 1 s, as there every ms stalls `loop()`.

   Tests: `test_inflight_room`. Hardware, D as the example's gateway: connects from the task, takes
   the LoRa gateway role, readings reach the broker.
4. **Measure** on the gateway: the longest `loop()` pass, and the answer time to a probe (the "after
   N ms" in its log). Then decide 4. **Done 2026-12-09**, with a new flag `SYSTEM_FRUGAL_LOOP_DEBUG`
   (every 10 s: the longest pass, and the slowest single module call). D (`esp32-60f075`) on
   `heltec_gateway_espnow`, the C3 on `c3_pico_espnow` (no WiFi credentials) reset every 90 s to
   probe, 10 minutes per build. The answer times include the random 0-50 ms wait
   (`SYSTEM_ESPNOW_ANSWER_JITTER_MS`).

   | | MQTT task | `SYSTEM_MQTT_SYNCHRONOUS` |
   |---|---|---|
   | Longest pass, steady state | 5-10 ms (`power` `periodically()`, `loramesher` `loop()`) | ~500 ms in every 10 s (`messages` `loop()`: one publish's round trip) |
   | Longest pass, first 10 s after MQTT connects | 15 ms | 1728 ms (`messages` `loop()` 1001 ms) |
   | Probe at the boot burst | answered in 17-56 ms; C3 took D | answered after 1283 ms; C3 found nothing, waited 30 s |
   | Probes in steady state | 20-71 ms, 7 of 7 searches took D | 15-69 ms, 6 of 6 took D |
   | MQTT | 1 connect | -9 on a publish 5 s after connecting, reconnected |

   The synchronous build answers quickly in steady state only because a probe usually lands between
   publishes; at the burst it misses. **Decision 4: keep `SYSTEM_ESPNOW_PROBE_WINDOW_ONE_MS` at 2 s**
   as decided - the task gateway no longer needs it, but a synchronous one (ESP32 with
   `SYSTEM_MQTT_SYNCHRONOUS`) and the stall below still do, and it costs only a longer search with
   the station connected.

   Still on the main task: **the OTA check**, an HTTPS request in `System_OTA::maybe_ota()`, from
   `setup_after_wifi()` and then from `infrequently()` every `SYSTEM_OTA_S`. 3.7 s (counted as
   `wifi` `loop()`, which calls `setup_after_wifi()`). Not part of this plan; it could move to the
   MQTT task, which already does the other blocking HTTPS request (enrolment).
5. **Docs** - `MESSAGE_ROUTING.md`: rule 1's "implemented in", rule 10 implemented, and a new rule:
   *a message leaves the queue only when its uplink confirms it; one not confirmed goes back for
   whichever uplink is active.* `CLAUDE.md` (status table, uplinks), the wiki's Data-flow page.
   **Done 2026-12-09**: rule 11 is the new rule (rule 10 was already marked implemented, in step 1),
   rules 1 and 21 name `System_Uplink::send`, and "Differences" gains LoRaMesher confirming on
   queueing. `CLAUDE.md`: the `/status` table (`inflight`), `okToSleep` (in flight), the uplinks,
   the probe window's numbers, `SYSTEM_FRUGAL_LOOP_DEBUG`. Wiki: `Data-flow-and-format.md`.

## Tests

On-board suites (`test/`), where no broker is connected, so nothing leaves `outgoing` unless a test
adds an uplink:

- **A fake uplink** in `test/lib/FrugalTest`, whose `send()` returns what the test says and whose
  confirmations the test triggers. With it:
  - priority order: a reading queued after descriptions goes first;
  - confirmed: gone; failed: back at the front of its class; timed out: back;
  - switched away from with messages in flight: they go out on the new uplink, in order;
  - a newer value queued while the old one is in flight: the old one is not put back;
  - a late confirmation after putting back: no crash, one duplicate.
- The existing `test_router` and `test_messages` suites pass unchanged after step 2.

## Hardware checks

1. **The gateway relay** (Heltec B node, D gateway, as 2026-12-08): the node takes the gateway at
   once, and the gateway's answer time stays well under 200 ms while it publishes a burst.
   **Passed 2026-12-09 in step 4**, with the C3 as the prober in place of B: 17-71 ms, the boot
   burst included, and it took D every time.
2. **MQTT dropped mid-burst** (`~set\tmqtt/hostname\tnoroute.invalid` on the gateway's serial):
   what was in flight goes out over LoRa or ESP-NOW, nothing stranded; it comes back when MQTT
   does.
   **Passed 2026-12-09**, with the C3 (`esp32-3c7ab8`, `c3_pico_espnow_mqtt`) as the node and D as
   its ESP-NOW relay. MQTT dropped 1 s after it first connected, with only a subscription and two
   readings through. It searched at once (its station was connected, so channel 11 only), took D 3 s
   later, and ESP-NOW became the uplink after the 5 s hold-down. All 10 topics it had queued or in
   flight - descriptions, discovery, readings, `uplink`/`cost`/`hops` - reached D over ESP-NOW within
   6 s and D published them. With the hostname back after 4 minutes it reconnected at once, sent the
   burst that follows a connect through D, and moved back to MQTT 30 s later (`SYSTEM_UPLINK_SWITCH_MS`).
   No failed publishes on either board.
3. **A LoRa node at startup**: its first reading reaches the broker before its descriptions.
   **First run 2026-12-09 found starvation**: B (`esp32-b8d329`, `heltec_node`) below D. Its first
   reading reached the broker 31 s after it joined, but in 5 minutes none of its descriptions,
   discovery or echoes did: LoRa carried one message every ~13.5 s, and `uptime` plus a noisy
   `battery` changed every 10 s, so the urgent class alone filled the link. Fixed with the countdown
   above. **Rerun passed**: battery and uptime first (16 and 30 s after joining), then one non-urgent
   message after every two readings - two urgent topics - so description, route, discovery, name and
   the LED echoes all reached the broker within 5 minutes, in queue order.
4. **A `Power_Deep` leaf**: does not sleep with a message in flight; wake time not longer than now.
   **Passed 2026-12-09**: the C3 (`esp32-3c7ab8`) on `c3_pico` with `-D SYSTEM_TEST_POWER_DEEP` (60 s
   cycle, 20 s awake) - MQTT in the task, no ESP-NOW. Every wake is a real deep-sleep wake with the
   session kept: WiFi and MQTT up 8-9 s in, the 8-10 queued messages published within ~5 s, asleep
   at exactly 20 s, nothing left unsent (9 cycles). With `power/wake` set to 10 s, so that sleep fell
   due mid-burst, MQTT refused it (`okToSleep`, queued or in flight) and the node slept as the last
   one was confirmed: 12-14 s awake, nothing unsent (6 cycles). Set back to 20 s after.
   Capturing a C3 across deep sleep: reopen its USB port with DTR and RTS left asserted - lowering
   them as the port reappears resets the chip (`rst:0x15`), and every "wake" is then a reset, held
   3 minutes by the captive portal.
5. **ESP8266** (`d1_mini`): builds, and behaves as before.
   **Passed 2026-12-09** on a D1 Mini Pro (`esp8266-d7ff92`, `d1_mini_pro`): joined WiFi, enrolled,
   connected; MQTT in `loop()` as before - the longest pass ~380 ms, one QoS 1 publish
   (`SYSTEM_FRUGAL_LOOP_DEBUG`) - and in 5 minutes 60 queued, 60 published, none failed, no backlog.
   `uploadfs` to it failed (esptool `C400`, a flash write error, ~5 minutes into its 14 MB filesystem
   image) and left it unbootable (`ets_main.c`) until the firmware was flashed again; the WiFi
   credential went in over serial instead (`~set wifi/<ssid> <password>`).

Found alongside check 4, fixed: on a deep-sleep wake `System_Power::setup()` called `recover()`
before `readConfigFromFS()`, so a `power/wake` or `power/mode` set over MQTT or the portal was not yet
applied when `recover()` ran, and its "Waking for" reported the compiled-in wake. The config is now
read first. Builds on C3 and ESP8266; not yet seen on a board.

## Done when

The steps are done, the tests and hardware checks pass, ESP32 builds on 3.3.13 and 4.0, ESP8266
builds, and `MESSAGE_ROUTING.md` has no "Non-urgent messages" difference left.

## Open questions

- **LoRaMesher confirmation**: does it report when a frame has actually gone (or failed)? If so,
  it could return `SEND_IN_FLIGHT` too, and stop losing frames queued in it when the uplink switches.
  Answer: AFAIK there is no way to tell when a message was sent, we might want to reduce the number we queue in LM to 2 (one being sent, one waiting)
  Claude: it is 2 already (`SYSTEM_LORAMESHER_TXQUEUE_MAX`), so at most 2 are lost on a switch.
- **ESP-NOW** still waits up to 50 ms (150 at LR) per send on the main task. Fine for now; it
  could become asynchronous the same way if a relay with many nodes below needs it.
- **Several in flight on MQTT** (more throughput at startup) needs (B), or pipelining in (A),
  which arduino-mqtt does not support.
