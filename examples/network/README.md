# Network - LoRaMesher, ESP-NOW and WiFi, and how far each reaches

A node on a LoRa board, showing on its display which way its readings go up and how well each link
is doing: LoRa through LoRaMesher, ESP-NOW, mDNS, or straight to the broker over WiFi. It has two
modes, chosen by env:

- **Ordinary** (`heltec_wifi_lora_32_V3`, `heltec_wifi_lora_32_V32`, `ttgo-lora32-v21`,
  `lilygo_t3_s3_sx127x`, `tbeam`, `tbeam_oled`, `fiot03`) - a reading every 10 minutes, with `Power_Lora`
  sleeping the sensors, WiFi and CPU in between. Every board gets the same build: one that can
  reach the broker becomes the LoRaMesher gateway and stays awake, and the others go up through it.
  Until 2026-12 this was a separate example, `loramesher`.
- **Walk** (`heltec_v32_gateway`/`heltec_v32_node`, `heltec_v3_gateway`/`heltec_v3_node`) - a range
  test. Leave a **gateway** in place, carry a **node** away from it, and watch on the node's display
  how far each link reaches - ESP-NOW with 802.11 LR, and LoRa. Walk back, and see where each link
  returns. The rest of this README is about the walk.

What it found the first time (2026-12-08, two Heltec V3.2s, one at a window, along a suburban
street): ESP-NOW with LR reached about 30 paces, LoRa about 360, through trees for the last 60.
See `docs/MESSAGE_ROUTING.md` in the library.

## Ordinary nodes

Flash one board that has WiFi and the broker (the enrolment secret in `platformio-secrets-local.ini`,
and a network through `data/wifi` or its portal), and as many more as you like anywhere in LoRa range.
Within about a minute the display's LoRa line shows `L gateway, 2 nodes` on the gateway and the next
hop towards it on each node. A T-Beam's LoRa radio is on the AXP192's LDO2 rail: if its routing table
stays empty, check that rail is on.

## The walk: what you need

- Two boards with a LoRa radio and a display - the envs here are for the Heltec WiFi LoRa 32 V3 and
  V3.2. ESP32 only: ESP-NOW, LR and LoRaMesher all are.
- A power bank for the node, and a laptop for the gateway if you want its side of the walk.
- A notebook, or your phone's notes, for the time at each stop.

## The walk: setting up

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

- **LR** is on in the walk envs (`build_flags_walk`), as it is the thing being tested, and off in
  the ordinary ones. Comment out `SYSTEM_WIFI_LR_WANT` there to measure ESP-NOW at the ordinary
  rate. The display shows which rate the node is sending at.
- **`seq` is not in the server's schema** (`modules.yaml`) yet, and the server does not record a
  field it does not know. Until it is added, the gateway's Serial log has each one it passes up,
  as `ESP-NOW forwarding upstream: .../seq/seq=123` or `LoRaMesher forwarding upstream: ...`.
- The `net` line and the display are `Control_Oled_Network` (`src/control/oled_network.h`), which any
  sketch with an OLED can add while working on its links.

<!-- BEGIN generated by scripts/generate_platform_h.py - do not edit inside -->

## PlatformIO

1. Copy this folder (`examples/network` in [frugal-iot](https://github.com/mitra42/frugal-iot)) to wherever you keep projects.
2. In VS Code, **PlatformIO Home > Open Project**, and choose that folder.
3. In the status bar, pick the environment for your board from the table below, and plug the board in.
4. **Upload** (→), then **Serial Monitor** (the plug icon) to watch it start.

Or from a terminal: `pio run -e ttgo-lora32-v21 -t upload -t monitor`

## Arduino IDE

1. **Tools > Manage Libraries**, install **Frugal-IoT**, and choose **Install All** when it asks about dependencies.
2. **Tools > Board > Boards Manager**, and install **esp32** by Espressif Systems.
3. **File > Examples > Frugal-IoT > network**, then **File > Save As** to keep your own copy.
4. **Tools > Board**: the row for your hardware in the table below. **Tools > Port**: your board.
5. **Upload** (→), then **Tools > Serial Monitor** at 115200 baud to watch it start.

| Tools > Board | configuration | also define |
| --- | --- | --- |
| TTGO LoRa32-OLED, with Board Revision = TTGO LoRa32 V2.1 (1.6.1) | `ttgo-lora32-v21` |  |
| LilyGo T3-S3 | `lilygo_t3_s3_sx127x` |  |
| Heltec WiFi LoRa 32(V3) | `heltec_wifi_lora_32_V3` |  |
| Heltec WiFi LoRa 32(V3) | `heltec_wifi_lora_32_V32` | `HELTEC_WIFI_LORA_32_V32` |
| Heltec WiFi LoRa 32(V3) | `heltec_v32_gateway` | `HELTEC_V32_GATEWAY` |
| Heltec WiFi LoRa 32(V3) | `heltec_v32_node` | `HELTEC_V32_NODE` |
| Heltec WiFi LoRa 32(V3) | `heltec_v3_gateway` | `HELTEC_V3_GATEWAY` |
| Heltec WiFi LoRa 32(V3) | `heltec_v3_node` | `HELTEC_V3_NODE` |
| T-Beam | `tbeam` |  |
| T-Beam | `tbeam_oled` | `TBEAM_OLED` |
| ESP32S3 Dev Module | `fiot03` |  |

For `fiot03`, also set **Tools > USB CDC On Boot > Enabled**, or the Serial Monitor stays empty.

## Next steps

* Connect it to WiFi and see it on the dashboard: [Getting Started](https://github.com/mitra42/frugal-iot/wiki/Getting-Started).
* Debug messages (PlatformIO): copy `templates/platformio-local.ini.template` from the library to `platformio-local.ini` beside `platformio.ini`, and uncomment the flags you want.
* So the node joins your organization without an administrator approving it, add its enrolment secret: `templates/platformio-secrets-local.ini.template` (PlatformIO) or `platform-secrets-local.h.template` (Arduino IDE) - each says how.
* Won't build? Run `python3 frugal_iot_doctor.py` (from the library's `scripts/`) in this folder, or see [Getting Started](https://github.com/mitra42/frugal-iot/wiki/Getting-Started#if-it-does-not-work).

## Arduino IDE problems

* *Frugal-IoT.h: No such file or directory* - the library is not installed (step 1); opening the `.ino` from a download does not install it.
* *text section exceeds available space* - **Tools > Partition Scheme > Minimal SPIFFS** if offered. Otherwise rename `min_spiffs.csv` to `partitions.csv` in the sketch folder and choose **No OTA (2MB APP/2MB SPIFFS)**; OTA still works, as `partitions.csv` sets the real layout.
* *loramesher.hpp: No such file* (Heltec WiFi LoRa 32(V3), LilyGo T3-S3, T-Beam and TTGO LoRa32-OLED) - download [LoRaMesher as a zip](https://github.com/loramesher/LoRaMesher/archive/refs/heads/main.zip), **Sketch > Include Library > Add .ZIP Library**, then install **RadioLib** from the Library Manager.
* A board listed twice - you get the row with an empty last column unless you define that macro: on ESP32 put the line `-DHELTEC_WIFI_LORA_32_V32` in a file `build_opt.h` beside `network.ino` (compiler flags, not a `#define`).
* Board not in the table - the build stops and lists the ones that are. `examples/all/platformio.ini` has more boards: copy one into this `platformio.ini`, add this example's pins, and re-run `scripts/generate_platform_h.py`.

<!-- END generated -->
