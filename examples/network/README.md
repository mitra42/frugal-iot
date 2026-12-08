# Network - how far does each link reach?

A range test for Frugal-IoT's links. Leave a **gateway** in place, carry a **node** away from it,
and watch on the node's display which way its readings go up and how well each link is doing:
ESP-NOW (with 802.11 LR), LoRa through LoRaMesher, or WiFi. Walk back, and see where each link
returns.

What it found the first time (2026-12-08, two Heltec V3.2s, one at a window, along a suburban
street): ESP-NOW with LR reached about 30 paces, LoRa about 360, through trees for the last 60.
See `docs/NETWORK_ROUTING_PHASE2_PLAN.md`, walk 3.

## What you need

- Two boards with a LoRa radio and a display - the envs here are for the Heltec WiFi LoRa 32 V3 and
  V3.2. ESP32 only: ESP-NOW, LR and LoRaMesher all are.
- A power bank for the node, and a laptop for the gateway if you want its side of the walk.
- A notebook, or your phone's notes, for the time at each stop.

## Setting up

1. **The gateway** (`heltec_v32_gateway` or `heltec_v3_gateway`) needs WiFi and the broker, as any
   gateway does: the enrolment secret in `platformio-secrets-local.ini`, and a WiFi network through
   `data/wifi` or its portal.
2. **The node** (`heltec_v32_node` or `heltec_v3_node`) is built with `SYSTEM_NETWORK_NODE`: it is
   given a broker that does not exist, so it can only go up through the gateway.
3. **The node should not know a WiFi network it will pass on the walk.** It would join it, and an
   ESP-NOW node on a network searches for a relay only on that network's channel - in walk 3 the node
   joined a neighbouring network on the way back and took longer to find the gateway again. Either
   build the node with `SYSTEM_WIFI_FORGET` (in `build_flags_node`), which **deletes every stored
   network and its password** at every boot, or remove them through the portal. Put them back with
   the portal or `uploadfs` afterwards. Beware: on an enrolled board `uploadfs` also erases its
   broker credential.
4. **Set the node's clock.** With no WiFi it cannot get the time, and shows seconds since boot.
   Join its access point (`Network xxxxxx`) from a phone, and press **Set time from browser** on the
   portal. The time survives a reset, but not unplugging it, so do it on the power bank. The
   gateway gets the time from NTP; `SYSTEM_TIME_ZONE` in `platformio.ini` sets its zone.
5. Put the gateway where it will stay, and wait for the node's display to show
   **`ESP-NOW c3 ...`** on its second line - it has found the gateway as its relay.

## The display

```
16:58:21              the time - large, to read outdoors
ESP-NOW c3 60f075     the uplink in use, its cost, and the node at its other end
W MYNETWORK -67       WiFi: the network and RSSI, if the station is connected
E f075 LR 90% -82L 3s ESP-NOW relay (end of its nodeid), the rate sent to it (LR or 1M), the share
                      of the last 10 sends it acknowledged, and the RSSI and age of the last frame
                      heard from it ("L": that frame came at LR) - left out once that is over
                      45 s old, as the relay sends to the node only now and then
L f060 67% -93/5 12s  LoRaMesher: the next hop towards the gateway (its LoRa address), the link
                      quality (packets received out of those expected), RSSI/SNR of the last packet
                      from it, and the time since the gateway's last sync beacon
```

A link that has gone shows **DOWN**: ESP-NOW after three sends in a row with no acknowledgement,
LoRa after `CONTROL_OLED_NETWORK_DOWN_MS` (45 s, about three of LoRaMesher's ~14 s superframes)
with no sync beacon. Watch these rather than the uplink line: an uplink can still count as
connected after its link has gone - LoRaMesher did, the whole of walk 3.

On the gateway the lines below are the nodes it hears: `e` for ESP-NOW and `l` for LoRa, each with
its RSSI and how long ago. Every 10 s both boards also print all of it to Serial as one line
starting `net `, so a board on a laptop records the walk:

```
pio device monitor -e heltec_v32_gateway | grep --line-buffered -v -e 'wifi/' -e password | tee walk.log
```

(The `grep` keeps the WiFi and broker passwords a board prints at boot out of the log. Keep the
laptop awake - `caffeinate -i` on a Mac - or the log stops while the boards carry on.)

## The walk

1. Start next to the gateway. Note the time.
2. Walk 15 paces, stop for 30 s, and note the time you stopped and the node's link lines. Readings
   come every 10 s, so 30 s is three of them.
3. Keep going until every link is DOWN, then walk on a little further and wait 2 minutes, to see
   whether anything comes back.
4. Come back the same way, stopping as before. Links usually come back closer in than where they
   were lost: the node looks for an ESP-NOW relay every 30 s, and takes up to another 30 s to switch
   to it.
5. Every reading carries `seq/seq`, a number that goes up by one every 10 s. Gaps in it are lost
   readings, whichever way they went - once the server records it (see Notes).

Walk 15 paces at a time close in, where ESP-NOW is lost; once only LoRa is left, 30 paces at a time
gets you far enough without taking all day.

## Notes

- **LR** is on in this example's `platformio.ini`, as it is the thing being tested. Comment out
  `SYSTEM_WIFI_LR_WANT` to measure ESP-NOW at the ordinary rate. The display shows which rate the
  node is sending at.
- **`seq` is not in the server's schema** (`modules.yaml`) yet, and the server does not record a
  field it does not know. Until it is added, the gateway's Serial log has each one it passes up,
  as `ESP-NOW forwarding upstream: .../seq/seq=123` or `LoRaMesher forwarding upstream: ...`.
- The `net` line and the display are `Control_Oled_Network` (`src/control/oled_network.h`), which any
  sketch with an OLED can add while working on its links.
