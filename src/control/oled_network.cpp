#include "control/oled_network.h"
#ifdef ACTUATOR_OLED_WANT
#include "Frugal-IoT.h"
#if defined(ESP32)
  #include <WiFi.h>
#elif defined(ESP8266)
  #include <ESP8266WiFi.h>
#endif

Control_Oled_Network::Control_Oled_Network(const char* name)
: Control_Oled("control_oled_network", name)
{ }

String Control_Oled_Network::age(const unsigned long ms) {
  return (ms > CONTROL_OLED_NETWORK_DOWN_MS) ? String(F("DOWN")) : (String(ms / 1000) + "s");
}

// "esp32-60f075" -> "60f075"; a broker's hostname "frugaliot.example.org" -> "frugaliot"
String Control_Oled_Network::shortId(const String& nodeid) {
  const int dash = nodeid.indexOf('-');
  const int dot = nodeid.indexOf('.');
  return (dash >= 0) ? nodeid.substring(dash + 1) : ((dot > 0) ? nodeid.substring(0, dot) : nodeid);
}

std::vector<String> Control_Oled_Network::lines() {
  std::vector<String> out;
  const unsigned long now = millis();

  // The uplink in use, and what is at its other end
  System_Uplink* up = frugal_iot.messages->activeUplink();
  if (up && up->connected()) {
    String s = String(up->uplinkName()) + " c" + up->cost();
    const String p = up->parent();
    if (p.length()) {
      s += ' ';
      s += shortId(p);
    }
    out.push_back(s);
  } else {
    out.push_back(F("no uplink"));
  }

  // WiFi station
  if (WiFi.status() == WL_CONNECTED) {
    out.push_back(String(F("W ")) + WiFi.SSID().substring(0, 13) + " " + WiFi.RSSI());
  }

#ifdef SYSTEM_ESPNOW_WANT
  System_ESPNow* en = frugal_iot.espnow;
  if (en) {
    if (en->relayValid) {
      const String id = shortId(System_ESPNow::nodeidOf(en->relay));
      String s = String(F("E ")) + id.substring(id.length() > 4 ? id.length() - 4 : 0) + (en->isLR(en->relay) ? " LR " : " 1M ");
      const bool counted = (en->relayStatsOf == en->relay) && (en->relaySends > 0);
      if (counted) {
        const uint16_t mask = (uint16_t)((1UL << en->relaySends) - 1);
        s += String(__builtin_popcount(en->relayAcks & mask) * 100 / en->relaySends) + "%";
      } else {
        s += F("--%");
      }
      // Its sends are acked or not, so three in a row with no ack is a link that has gone
      const bool down = counted && (en->relaySends >= 3) && ((en->relayAcks & 0x7) == 0);
      if (down) {
        s += F(" DOWN");
      } else if (counted && en->relayHeardAt && ((now - en->relayHeardAt) <= CONTROL_OLED_NETWORK_DOWN_MS)) {
        // The relay sends down only now and then, so an old frame says nothing about the link - the acks
        // do. Its RSSI is shown while it is recent, and left out after.
        s += String(" ") + (int)en->relayRssi + (en->relayHeardLR ? "L " : " ") + (now - en->relayHeardAt) / 1000 + "s";
      }
      out.push_back(s);
    } else if (!(up && up->connected() && (up->cost() <= SYSTEM_COST_MQTT))) { // A node on MQTT is not looking for one
      out.push_back(F("E no relay"));
    }
  }
#endif

#ifdef SYSTEM_LORAMESHER_WANT
  System_LoraMesher* lm = frugal_iot.loramesher;
  if (lm && lm->mesher) {
    const auto status = lm->mesher->GetNetworkStatus();
    const auto table = lm->mesher->GetRoutingTable();
    if (lm->isGateway()) {
      out.push_back(String(F("L gateway, ")) + status.connected_nodes + F(" nodes"));
    } else if (status.current_state != loramesher::protocols::lora_mesh::INetworkService::ProtocolState::NORMAL_OPERATION) {
      out.push_back(String(F("L ")) + LMstatus[static_cast<int>(status.current_state)]);
    } else {
      // The next hop towards the gateway, and what is known of the link to it
      loramesher::AddressType nextHop = status.network_manager;
      for (const auto& e : table) {
        if (e.destination == status.network_manager) {
          nextHop = e.next_hop;
        }
      }
      String s = String(F("L ")) + String(nextHop, HEX);
      for (const auto& e : table) {
        if (e.destination == nextHop) {
          s += String(" ") + (e.link_quality * 100 / 255) + "% " + (int)e.last_rssi + "/" + (int)e.last_snr;
        }
      }
      s += String(" ") + age(status.time_since_last_sync_ms);
      out.push_back(s);
    }
    if (lm->isGateway()) { // The nodes it hears directly
      for (const auto& e : table) {
        if (e.hop_count == 1) {
          out.push_back(String(F("l ")) + String(e.destination, HEX) + " " + (int)e.last_rssi + "/" + (int)e.last_snr
            + " " + (e.link_quality * 100 / 255) + "% " + age(e.last_seen_ms));
        }
      }
    }
  }
#endif

#ifdef SYSTEM_ESPNOW_WANT
  if (en) { // The nodes below, on a relay
    for (const auto& c : en->children) {
      const String id = shortId(System_ESPNow::nodeidOf(c.address));
      out.push_back(String(F("e ")) + id.substring(id.length() > 4 ? id.length() - 4 : 0) + " " + (int)c.rssi + " " + age(now - c.lastHeard));
    }
  }
#endif
  return out;
}

void Control_Oled_Network::loop() {
  const unsigned long now = millis();
  // Not while hidden - in a Control_Carousel another page owns the display. The log goes on regardless
  const bool draw = enabled && ((now - drawnAt) >= CONTROL_OLED_NETWORK_REDRAW_MS);
  const bool log = CONTROL_OLED_NETWORK_LOG_MS && ((now - loggedAt) >= CONTROL_OLED_NETWORK_LOG_MS);
  if (draw || log) {
    char t[12];
    if (frugal_iot.time && frugal_iot.time->isTimeSet()) {
      const time_t clock = frugal_iot.time->now();
      struct tm lt;
      localtime_r(&clock, &lt);
      strftime(t, sizeof(t), "%H:%M:%S", &lt);
    } else {
      snprintf(t, sizeof(t), "up %lus", now / 1000);
    }
    const std::vector<String> ll = lines();
    if (draw) {
      drawnAt = now;
      auto* display = &frugal_iot.oled->display;
      display->clearDisplay();
      display->setTextSize(2); // 12x16 per character: 8 fit across 128
      display->setCursor(0, 0);
      display->print(t);
      display->setTextSize(1);
      int16_t y = 16;
      for (const String& l : ll) {
        if (y <= 56) { // 6 lines of 8 under the time
          display->setCursor(0, y);
          display->print(l);
          y += 8;
        }
      }
      display->display();
    }
    if (log) {
      loggedAt = now;
      Serial.print(F("net ")); Serial.print(t);
      for (const String& l : ll) {
        Serial.print(F(" | ")); Serial.print(l);
      }
      Serial.println();
    }
  }
}

#endif // ACTUATOR_OLED_WANT
