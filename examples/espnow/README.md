# Frugal-IoT ESP-NOW

A node with no WiFi sends its readings to the broker through a nearby node that has WiFi: the
**relay**. They talk over ESP-NOW, which uses the same radio as WiFi but needs no access point and
reaches further. One relay can serve up to 10 nodes below it. ESP32 only.

## The two roles

| Env | Role | Power | WiFi |
|---|---|---|---|
| `c3_pico`, `nodemcu-32s` | Relay | Always awake | Yes - upload `data/wifi`, or set it in the portal |
| `c3_pico_leaf` | Leaf, below the relay | Deep sleep, a reading every 5 minutes | **None** - upload firmware only |

The roles are not fixed in the code. Every node built with `SYSTEM_ESPNOW_WANT` takes the cheapest
way to the broker it has, so a leaf that is given WiFi just uses it, and a relay that loses its WiFi
looks for another relay. Only always-awake (`Power_Loop`) nodes relay by default, since the other
power modes turn the radio off; `set/espnow/relay` (`1` or `0`) changes that.

## Try it

1. Flash a relay, give it WiFi, and check it reaches the dashboard.
2. Flash `c3_pico_leaf` to a second board, **without** `uploadfs`. Within a minute of booting it
   searches the WiFi channels for a relay, finds yours, and its readings appear on the dashboard as
   a node of their own.
3. On the leaf's card, Uplink shows `ESP-NOW esp32-xxxxxx (cost 3, 2 hops)`, naming the relay.
4. Turn the leaf's LED on from the dashboard. The command goes down through the relay and reaches
   the leaf the next time it wakes.
5. The relay's `/status` page, on its access point, lists the leaf as `espnow/below`.

## Cost and hops

Each link costs something: MQTT over WiFi 1, ESP-NOW 2, LoRa 10. A node's cost is the sum along
its way to the broker, so the leaf above is 1 + 2 = 3. A node only takes a relay that costs less
than it would without it, which is what stops two nodes going up through each other. A relay can
itself be below another relay, or be a LoRa gateway; the leaf's cost then grows to match.

See `docs/MESSAGE_ROUTING.md` and `docs/NETWORK_ROUTING_PHASE1_PLAN.md` in the library for how it
works.
