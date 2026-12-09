# Networking Phase 2 - 802.11 LR with ESP-NOW - detailed plan

Status: **done, merged to `main`.** Planned 2026-12-07; decided and implemented 2026-12-08
(step 2): LR behind the build flag `SYSTEM_WIFI_LR_WANT`, off by default, sent only to peers known to
have it, 500K, cost 2. Bench results and three range walks are below. It builds on Phase 1
(ESP-NOW, route cost, uplink choice), which is merged to `main`. The specification is
[NETWORK_ROUTING_PLAN.md](NETWORK_ROUTING_PLAN.md), and the rules this must follow are in
[MESSAGE_ROUTING.md](MESSAGE_ROUTING.md).

## Aim

The spec's Phase 2 is "802.11 LR - exploratory, with ESP-NOW". That means finding out whether
Espressif's Long Range mode gives our ESP-NOW links enough extra range to be worth having, and if
it does, using it with as little change as possible.

It is a **spike first**. The decision on what to build waits for the spike's results (step 2), and
"no" is an acceptable outcome. Phase 1's ESP-NOW then stays as it is, and the spec records why.

Done when there is measured evidence of what LR gains on our boards, Mitra has decided, and either
LR is working in ESP-NOW on hardware or the spec says why not.

## What LR is (from the docs and headers, checked 2026-12-07)

Sources:
- ESP-IDF v5.5 Wi-Fi guide, section "Long Range (LR)":
  `docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-guides/wifi.html`.
- The ESP-NOW page.
- The headers in Arduino-ESP32 3.3.13 (ESP-IDF 5.5).

| Fact | Source |
|---|---|
| An Espressif-only PHY mode at 1/2 and 1/4 Mbps, on the WiFi radio at 2.4 GHz. The headers call the rates `WIFI_PHY_RATE_LORA_500K`/`_250K`, but this is **not LoRa**: no relation to Semtech's sub-GHz chirp modulation that LoRaMesher uses, which is far slower (about 0.3-20 kbps) and goes far further | Docs; `esp_wifi_types_generic.h` |
| About 4 dB better sensitivity than 802.11b, "theoretically" 2 to 2.5 times 11b's distance; "1 km line of sight" | Docs. No measurements given |
| Every ESP32 series chip **except the ESP32-C2**. Documented for ESP32, S2, S3, C3 and C6. The C5 page is silent. We have no C2 boards | Docs |
| Enabled per interface with `esp_wifi_set_protocol(ifx, WIFI_PROTOCOL_11B \| _11G \| _11N \| WIFI_PROTOCOL_LR)` | `esp_wifi.h` |
| **A station** with LR in its bitmap still connects to an ordinary router, which negotiates B/G/N | Docs, compatibility table |
| **An AP** with LR in its bitmap beacons in LR, so **phones and laptops can't see it** | Docs: "incompatible with traditional 802.11 mode, because the beacon is sent in LR mode" |
| ESP-NOW can send to a peer at an LR rate with `esp_now_set_peer_rate_config(mac, {phymode = WIFI_PHY_MODE_LR, rate = ..._LORA_250K/500K})`. The older `esp_wifi_config_espnow_rate()` is deprecated in the header | `esp_now.h`, 3.3.13 |
| LR traffic doesn't hurt other WiFi devices: it uses 802.11's listen-before-talk, "similar to 802.11b" | Docs |

**The docs say nothing** about the things that decide the design. These are the spike's questions:
- whether a receiver needs LR in its own bitmap to hear an LR ESP-NOW frame;
- whether a station with LR in its bitmap still hears ordinary-rate frames;
- how broadcasts behave;
- what it does to sleep.

### What this means before any spike

- **LR goes on the station interface only, never the AP.** The AP is the captive portal, and an LR
  AP is invisible to the phones that use it. Our ESP-NOW peers already go out on the station
  interface (`peer.ifidx = WIFI_IF_STA` in `espnow.cpp`), so that is where LR is wanted anyway.
- **AP relaying over LR is out.** AP relaying was already dropped in Phase 1 (1b, decided
  2026-12-07), and an LR AP would also hide the portal.
- **No format change is needed.** The advert's `flags` byte has bit 0 used
  (`SYSTEM_ADVERT_FLAG_RELAYING`), so "I can do LR" can be bit 1 if it's needed, at version 1.
- **ESP8266 is out of scope,** as in the spec. It has neither LR nor our ESP-NOW.

## Steps

### 1. Spike (throwaway code, in the scratchpad, as in Phase 1)

Two boards running a small sketch: one sends a numbered ESP-NOW frame every second, and the other
counts what arrives and shows the RSSI and the counts. For the range walk the receiver needs to be
portable with a display, so use a Heltec V3.2 on its battery with its OLED. **Not Heltec A**
(`esp32-e04075`, the enrolled gateway). A firmware flash would be harmless, but A is better left
as the gateway.

The sketch's questions, each run both ways (LR and ordinary, sender and receiver):

| # | Question | Why it matters |
|---|---|---|
| 1 | Does an LR-rate frame arrive at a receiver **without** LR in its station bitmap? And with it? | If LR is needed at both ends, every node in a project needs the setting |
| 2 | With LR in its station bitmap, does a node still receive **ordinary-rate** frames? | If yes, a relay can serve LR and ordinary children at once, and LR can be switched on everywhere with no harm |
| 3 | Broadcasts: does `esp_now_set_peer_rate_config` on the broadcast peer `FF:FF:FF:FF:FF:FF` make probes go out at LR? | Probes are broadcasts, and a far node must be able to find a relay |
| 4 | With LR in the station bitmap: does the station still join the building router at full rate, can MQTT still publish, and does a phone still see the AP and load the portal? | The docs say yes for the station. The AP's bitmap is untouched, so it should be unaffected. Check both |
| 5 | Range: delivered-and-acked percentage and RSSI at increasing distance, for the ordinary rate (1 Mbps), LR 500K and LR 250K. Outdoors in line of sight, then through a wall or two | This is the whole question. The docs' "2 to 2.5 times" is theoretical |
| 6 | Frame size at LR: does a 1470-byte ESP-NOW v2 frame get through, and how long does the send take before its callback? | `SYSTEM_ESPNOW_SEND_TIMEOUT_MS` is 50 ms. At 250 kbps a full frame is roughly 47 ms on air before the ack, so that timeout may need raising for LR |
| 7 | Chip combinations we have: C3 to S3, ESP32 (ttgo) to S3, S2 to S3 | All documented as LR-capable; check they talk to each other |
| 8 | Arduino 4.0: do the same calls build unchanged on pioarduino `61.04.00`? | Both cores must build. The 4.0 headers aren't installed in the usual place here to check first |

**Mitra's part:** the range walk (question 5). It has to be done outdoors with the receiver in
hand, reading the OLED. The sender is plugged in at a fixed spot.

#### Bench results, 2026-12-08

Heltec V3.2 "B" (ESP32-S3, `1051DB29D3B8`) and a Lolin C3 Pico (`68B6B3B87A3C`), about 30 cm apart
(RSSI -22 to -29), Arduino 3.3.13 / IDF 5.5.6, channel 6, ESP-NOW v2. "LR on" means `B|G|N|LR` in
the station bitmap. Unicast was acked at the ESP-NOW layer; broadcast has no ack, so for broadcast
only the receiver's count means anything.

| # | Answer | Evidence |
|---|---|---|
| 1 | **No: an LR frame reaches only a receiver with LR on.** With it on, every frame arrives | S3 LR on, C3 LR off: unicast at 500K and 250K 0/8 acked, broadcast at 500K "sent" 8/8 and the C3 counted 0. With the C3's LR on: 8/8 at both rates, both ways |
| 2 | **Yes: LR on still receives ordinary frames**, unicast and broadcast | S3 with LR on received the C3's 1M unicast 8/8. C3 with LR on received the S3's 1M broadcast 8/8 |
| 3 | **Yes: rate config on the broadcast peer works**, but only LR receivers hear it, and the sender can't tell | Receiver's `rx_ctrl->rate` was 0x1A (500K) / 0x19 (250K) for broadcasts. LR-rate broadcasts to an LR-off C3: send callback OK, 0 received |
| 4 | **Station half: yes.** With LR on, the C3 joined the building router (ch 11, RSSI -31) and negotiated HT20 (802.11n), the same as with LR off. Phone half: **yes**, with the S3's station LR on, Mitra's phone saw `LRSPIKE-D3B8` and connected | `esp_wifi_sta_get_negotiated_phymode` = 4 both ways |
| 5 | **LR adds roughly a quarter to a half more distance, over which the link is lossy.** Two Heltecs: 1M solid to 45 paces and gone by 60; LR 16-53% acked at 60-75 paces, gone by 90. 500K = 250K. Nothing like the docs' 2-2.5 times | See "Range walk 1" and "Range walk 2" below |
| 6 | **Yes, 1470 bytes gets through at both LR rates. Send-to-callback times** (S3 sending, 20 frames each, all acked): | see below |
| 7 | **C3 to S3: yes, both directions.** ESP32 (ttgo) and S2: still to do | |
| 8 | **Yes** (done before the bench run): the calls build unchanged on 61.04.00 | |

Send to callback, in ms (average / max):

| Frame | 1M | LR 500K | LR 250K |
|---|---|---|---|
| 64 bytes, acked | 1.7-2.3 / 4.9 | 3.6-4.7 / 8.2 | 5.3-5.9 / 6.5 |
| 1470 bytes, acked | 13 / 16 | 27 / 30 | **52 / 52** |
| 64 bytes, **failed** (receiver LR off) | - | **84 / 88** | **157 / 170** |

So `SYSTEM_ESPNOW_SEND_TIMEOUT_MS` (50) is too short at 250K for a full frame even when it
succeeds, and for any failure at an LR rate, because the retries run at LR. The C3 sending 64 bytes
at 250K took 17 / 29 ms where the S3 took 6. Not explained; maybe retries on the C3's side.

#### Range walk 1, 2026-12-08

The C3 Pico stayed indoors, plugged into the Mac. Mitra walked Heltec B on its battery, with both
boards sending every 150 ms and rotating through the three rates. Mitra's notes, plus the C3's log
(ack% = the C3's last 20 sends to the Heltec acked):

| Time | Mitra | C3: ack% 1M / 500K / 250K | C3: RSSI heard |
|---|---|---|---|
| 11:47:40 | leaving | 100 / 100 / 100 | -77 to -86 |
| 11:47:55 | | 70 / 100 / 100 | -86 to -92 |
| 11:48:10 | ~30 paces: Heltec's 1M at 0 | 15 / 70 / 75 | -87 to -88 |
| 11:48:25 | | 70 / 100 / 95 | -88 to -90 |
| 11:48:41 | | 30 / 55 / 55 | -89 to -93 |
| 11:48:51 | ~60 paces: all at 0 | 0 / 0 / 0 | (none heard) |
| 11:51:52 | walking back | 0 / 0 / 0 | first LR frames heard, -92 to -94 |
| 11:52:12 | ~45 paces back from the far point | 90 / 100 / 100 | -85 |

- Between ~30 and ~60 paces the LR rates held up better than 1M (55-100% acked against 15-70%),
  so LR helps at the fringe. But the last frames at every rate were lost within the same ~5 s.
- The C3 heard LR frames down to -93/-94 dBm and 1M down to about -89/-92: a few dB, in line with
  the docs' "about 4 dB", which is worth far less than 2-2.5 times the distance when the path has
  walls and bodies in it.
- On the way back the LR rates were heard about 5 s before 1M, and all three were at 90-100%
  within 20 s.

**Faults in this walk, which a second one should fix:**
- The OLED's rx% froze when frames stopped coming (Mitra noticed). It is counted over the last 32
  frames *received*, so it only changes when one arrives. It should count against the frames
  *expected*, by time.
- Walking, not standing: each rate gets one frame every 450 ms, so a few seconds at each stop says
  more than a moving average.
- The fixed end was indoors, and was a C3 Pico with a small chip antenna. The weaker antenna and the
  walls may limit all three rates alike, hiding LR's gain. Better: the fixed end outdoors or at a
  window, and if possible a board with a better antenna at both ends (e.g. two Heltecs, not A).

#### Range walk 2, 2026-12-08

Fixes from walk 1: rx% counted over the last 10 s against the frames expected (so it falls to 0),
stale RSSI blanked, and each board logging a line a second to LittleFS (`/lrwalk.csv`, `dump`). Two
Heltec V3.2s, one fixed at a window (B, `1051DB29D3B8`) and one carried (D, `F09E9E75F060`), both
on battery, LR on. Stops every 15 paces, 20 s each; the figures are the average of the last 13 s of
each stop (the first seconds of a stop still hold readings from walking). Out and back agree.

ack% (each end's sends acked), as 1M / 500K / 250K:

| Paces | Out: D sends | Out: B sends | Back: D sends | Back: B sends | RSSI (dBm) |
|---|---|---|---|---|---|
| 15 | 100 / 100 / 100 | 100 / 100 / 100 | 100 / 100 / 100 | 99 / 99 / 100 | -81 to -83 |
| 30 | 93 / 100 / 100 | 97 / 100 / 100 | 100 / 100 / 100 | 97 / 100 / 100 | -83 to -90 |
| 45 | 100 / 100 / 100 | 71 / 96 / 100 | 100 / 100 / 100 | 73 / 88 / 89 | -87 to -89 |
| 60 | 0 / 19 / 19 | 10 / 36 / 38 | 0 / 38 / 38 | 0 / 31 / 30 | -93 to -96 |
| 75 | 0 / 30 / 42 | 0 / 16 / 18 | 0 / 50 / 53 | 0 / 52 / 45 | -94 to -96 |
| 90 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 4 | (none) |
| 105 | 0 / 0 / 0 | 0 / 0 / 0 | | | (none) |

- **1M** is solid to 45 paces and gone by 60.
- **LR** gets 16-53% through at 60 and 75 paces, and is gone by 90. So LR adds about one 15-pace
  step, **roughly a quarter to a half more distance**, and over that extra distance the link is
  lossy. Not the docs' 2-2.5 times.
- **500K and 250K perform the same**, so 250K's double airtime buys nothing here; if LR is used,
  500K.
- LR frames got through down to about -96 dBm. 1M stopped at about -90 to -93: the few dB the docs
  claim.

**Found along the way: the protocol bitmap is kept in NVS.** `esp_wifi_set_protocol()` survives a
reboot, both on and off (checked on both boards; Arduino's default WiFi storage is flash). So a
board that once ran LR firmware still has LR on under firmware that never mentions it, until
something clears it. Harmless for receiving, by question 2, but it means **the library must set the
bitmap explicitly at every boot, in both directions**, never only when turning LR on. The spike
boards were left with LR off.

**What this means for step 2:** option (a), every peer at an LR rate, would cut off every node
without LR, including old firmware, and broadcasts would fail silently. Questions 1 and 2 do suggest
a cheaper form of (b): **LR on in every station bitmap** (it costs nothing to receive), and **send
at an LR rate only to a peer that has said it has LR** (`SYSTEM_ADVERT_FLAG_LR` in its advert).
Probes, being broadcasts to unknown peers, would go out at both rates, because of three cases: a near
node with LR hears both (so must take the second as a duplicate), a near node without LR hears only
the ordinary one, and a far node with LR hears only the LR one. That last case also tells the
receiver to answer that sender at LR. The send timeout has to grow
for LR peers either way.

### 2. Decide (Mitra), with the spike's results

Decisions this plan needs, with the options. The spike will settle most of them.

1. **Worth it?** If LR's range gain is small in practice, stop here and record it in the spec.
2. **How LR is switched on:**
   - **(a) Always on** in builds with ESP-NOW: station bitmap B/G/N plus LR, and every ESP-NOW
     peer at an LR rate. This is simplest. It's possible only if questions 1 and 2 show that LR
     nodes still talk to non-LR ones, which matters while old firmware is in the field.
   - **(b) Per peer, adaptive:** ordinary rate by default. A peer moves to LR after failed sends or
     below an RSSI threshold, and probes go out at both rates. Robust, but more code and more
     states to test.
   - **(c) A build flag** (`SYSTEM_ESPNOW_LR`) or a setting (`espnow/lr`), off by default: whoever
     needs the range turns it on for the whole project.

   My expectation is (a) if the spike answers yes to questions 1-3, and (c) if not. (b) is only
   worth it if the airtime cost turns out to matter.
3. **Rate:** 500K or 250K. The spike shows what the extra range of 250K is worth, against double
   the airtime.
4. **Route cost of an LR hop:**
   - the same as ESP-NOW (2), if LR is just how every ESP-NOW frame goes;
   - or 3, so a node prefers a relay it can reach at the ordinary rate. That only arises under
     option (b).

**Decided (Mitra, 2026-12-08):** build the cheap form of (b), behind a build flag as in (c):
`SYSTEM_WIFI_LR_WANT`, commented out in the examples with the reason. LR in every station bitmap
(free, by question 2); frames at LR only to a peer known to have it (heard at an LR rate, or
`SYSTEM_ADVERT_FLAG_LR` in its answer or route); probes at both rates. **500K**, as 250K went no
further. **Cost stays 2**: LR is just how a frame goes to a peer that has it.

### 3. Implement what was decided

**Done 2026-12-08** on branch `network-routing-lr`, as described in CLAUDE.md under ESP-NOW. It
differs from the sketch below: the bitmap is set in `System_ESPNow::start()`, not `wifi.cpp`, and in
both directions, because it persists in NVS; there is no per-failure rate switching; and the send
timeout is raised only for LR peers (`SYSTEM_ESPNOW_SEND_TIMEOUT_LR_MS`, 150). `generate_platform_h.py`
now also leaves out a commented-out flag that an env's `build_unflags` removes. The sketch, as planned:


For option (a) or (c), roughly:
- **`wifi.cpp`:** after WiFi starts, add `WIFI_PROTOCOL_LR` to the station's bitmap (never the
  AP's), under `SYSTEM_ESPNOW_WANT` and the flag or setting.
- **`espnow.cpp`, `peerAdd()`:** `esp_now_set_peer_rate_config()` for each peer, the broadcast peer
  included.
- **`espnow.h`:** `SYSTEM_ESPNOW_SEND_TIMEOUT_MS` raised if question 6 says so.
- **`advert.h`:** `SYSTEM_ADVERT_FLAG_LR` (bit 1), if nodes need to know which relays can do LR.
- **Status:** `/status?full` shows the station's bitmap and each peer's rate. The `espnow` row in
  CLAUDE.md's status table is updated.

Option (b) would add:
- per-child and per-relay rate state, and the rule for moving a peer between rates;
- probes sent at both rates.

It gets its own sub-plan if chosen.

### 4. Tests and builds

- **`test/suites/test_router`:** encoding and decoding the new flag, if one is added. The router
  itself shouldn't change.
- **Builds:** 3.3.13 and 4.0. The 3.3.13 builds are `c3_pico_espnow`, `heltec_gateway_espnow`,
  `ttgo` and `d1_mini`; `d1_mini` checks that nothing leaks into ESP8266 builds. The 4.0 builds are
  the same as at the end of Phase 1.

### 5. Hardware checks

1. **The LCD case at a distance:** the lcd_ht and sht examples (both now built with ESP-NOW), at a
   distance where the ordinary rate fails and LR works.
2. **Mixed firmware** (if option (a)): a node with LR alongside a node from before this phase, both
   ways.
3. **The portal from a phone** on a node with LR enabled. Check the WiFi to the building router and
   MQTT at the same time.
4. **A `Power_Deep` leaf** over LR: it finds its relay after a wake, and the longer airtime doesn't
   stretch its wake noticeably.
5. **Phase 1's hardware checks 1-5 still pass.** At minimum, uplink switching between MQTT and
   ESP-NOW, and a two-hop chain.

#### Walk 3, 2026-12-08: the implementation, ESP-NOW with LR falling back to LoRa

Firmware from this branch, not the spike, with `SYSTEM_WIFI_LR_WANT` and the interim one-message-
per-tick fix (`docs/UPLINK_ASYNC_PLAN.md`). D (`esp32-60f075`, `heltec_gateway_espnow`) at the
window from walk 2 on WiFi and MQTT; B (`esp32-b8d329`, `heltec_node_espnow`, no broker) carried,
on a power bank, with its `uplink` and the time on its OLED. Both had marked the other LR. B's
only ways up were ESP-NOW to D, or LoRaMesher to D. Stops 15 paces apart to 90, then 30 apart,
30 s each; the route turned at 300 paces so the rest was through vegetation. The record is B's
battery reading arriving at the broker, and D's log for which radio it came on (the Mac slept from
16:59 to 17:15, so that half of D's log is missing; the broker's is complete).

| Paces | Arrived | ESP-NOW | LoRa |
|---|---|---|---|
| 0-30 | 16:56:51-16:57:43 | every reading (10 s) | - |
| 45 | 16:58:21 | gone - B showed LoRaMesher on arrival; last ESP-NOW reading 16:58:04 | received by D |
| 60-360 | 16:59:02-17:07:19 | - | a reading every 27-41 s, every stop |
| 390, 420 | 17:08:04, 17:08:54 | - | **nothing** (17:07:28 to 17:09:58) |
| return | 17:09:58-17:16:57 | relay found again 17:16:25, uplink 17:16:57, at about 21 paces | readings resumed by 17:09:58 |

- **ESP-NOW, with LR, reached 30 paces and not 45.** That is short of walk 2 (1M solid to 45, LR
  partly to 75), with the boards' roles swapped and B carried rather than D. This walk cannot say
  which rate the frames that got through went at.
- **The fallback worked**: B was on LoRa within ~17 s of its last ESP-NOW reading, with nothing
  from the sketch's side. One gap is not explained: no reading of B's, and only one of D's own,
  reached the broker between 16:58:04 and 16:59:58, although D logged two of B's arriving over LoRa
  at 16:58:35 and 16:58:49. D's upstream seems to have stalled for those ~2 minutes; its log for
  that time is mostly lost to the Mac's sleep.
- **LoRa reached 360 paces**, through vegetation for the last 60, and was gone at 390-420: **about
  ten times ESP-NOW's range here**, at LoRaMesher's own settings. It carried a reading every 27-41 s,
  not every 10 s - newer values replaced queued ones (B's LoRaMesher queue is 2).
- **Back to ESP-NOW took until ~21 paces**, against losing it between 30 and 45 on the way out.
  Some of that is time, not distance: on LoRa, B searches for a relay only every 30 s, and the
  uplink switched another 30 s after the relay was found (17:16:25 -> 17:16:57), while Mitra was
  walking slowly. B also reported joining a different WiFi network (`health/wifissid`, 17:15:12);
  with its station connected B probes only that network's channel, which may have delayed it.

## Done when

- The spike's results table is filled in here, as Phase 1's was.
- Mitra has decided step 2.
- If the decision is to use LR: steps 3-5 are done, everything builds on 3.3.13 and 4.0, and the
  hardware checks pass.
- If not: the spec's 802.11 LR section says what was measured and why it isn't used.

## Open questions

- **LoRa's range, measured the same way** (Mitra, 2026-12-08): a walk with two Heltecs on
  LoRaMesher's own radio settings, to put the ESP-NOW and LR figures beside it. Walk 3 gave a first
  figure along the way (360 paces, against ESP-NOW's 30), but from one carried node to one gateway,
  with no RSSI or loss beyond what reached the broker.

- **Regulatory:** LR runs on the same 2.4 GHz channels and transmit power as ordinary WiFi, so
  probably nothing new. Worth a check before the docs suggest it for long outdoor links.
- **Directional or external antennas** (fiot02's U.FL, the Heltec's spring antenna, or a better
  one) may gain more range than LR does. The range walk could try both, to put LR's gain in
  proportion.
- **Airtime with many children:** at 250K a relay with ten children spends four times as long
  on air per message as at 1 Mbps. That's harmless at our message rates, but it is the case where
  option (b) would earn its keep.
