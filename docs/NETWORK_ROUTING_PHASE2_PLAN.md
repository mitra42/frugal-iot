# Networking Phase 2 - 802.11 LR with ESP-NOW - detailed plan

Status: **plan, 2026-12-07.** Nothing implemented, and no decisions taken yet. It builds on Phase 1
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

### 3. Implement what was decided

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

## Done when

- The spike's results table is filled in here, as Phase 1's was.
- Mitra has decided step 2.
- If the decision is to use LR: steps 3-5 are done, everything builds on 3.3.13 and 4.0, and the
  hardware checks pass.
- If not: the spec's 802.11 LR section says what was measured and why it isn't used.

## Open questions

- **Regulatory:** LR runs on the same 2.4 GHz channels and transmit power as ordinary WiFi, so
  probably nothing new. Worth a check before the docs suggest it for long outdoor links.
- **Directional or external antennas** (fiot02's U.FL, the Heltec's spring antenna, or a better
  one) may gain more range than LR does. The range walk could try both, to put LR's gain in
  proportion.
- **Airtime with many children:** at 250K a relay with ten children spends four times as long
  on air per message as at 1 Mbps. That's harmless at our message rates, but it is the case where
  option (b) would earn its keep.
