/* Frugal-IoT - the probe and the route advertisement, as bytes - see advert.h */

#include "system/advert.h"
#include "system/frugal.h" // frugal_iot.org, .project

static const uint8_t advertMagic[4] = { 'F', 'I', 'O', 'T' };

uint32_t advertProjectHash(const String& org, const String& project) {
  const String s = org + "/" + project;
  uint32_t hash = 0x811c9dc5UL;
  for (size_t i = 0; i < s.length(); i++) {
    hash ^= (uint8_t)s[i];
    hash *= 0x01000193UL;
  }
  return hash;
}

uint32_t advertOwnProjectHash() {
  return advertProjectHash(frugal_iot.org, frugal_iot.project);
}

bool advertIs(const uint8_t* const data, const size_t len) {
  return data && (len >= sizeof(advertMagic)) && (memcmp(data, advertMagic, sizeof(advertMagic)) == 0);
}

std::vector<uint8_t> advertEncode(const System_Advert& advert) {
  std::vector<uint8_t> out(advertMagic, advertMagic + sizeof(advertMagic));
  out.push_back(SYSTEM_ADVERT_VERSION);
  out.push_back(advert.kind);
  for (uint8_t i = 0; i < 4; i++) {
    out.push_back((advert.projectHash >> (8 * i)) & 0xFF);
  }
  if (advert.kind != ADVERT_PROBE) {
    out.push_back(advert.cost);
    out.push_back(advert.hops);
    out.push_back(advert.capacity);
    out.push_back(advert.flags);
    out.push_back(advert.channel);
  }
  return out;
}

bool advertDecode(const uint8_t* const data, const size_t len, System_Advert& advert) {
  bool ok = false;
  if (advertIs(data, len) && (len >= SYSTEM_ADVERT_PROBE_LEN) && (data[4] == SYSTEM_ADVERT_VERSION)) {
    const uint8_t kind = data[5];
    const bool kindOk = (kind == ADVERT_PROBE) || (kind == ADVERT_ANSWER) || (kind == ADVERT_ROUTE);
    const size_t want = (kind == ADVERT_PROBE) ? SYSTEM_ADVERT_PROBE_LEN : SYSTEM_ADVERT_LEN;
    if (kindOk && (len == want)) {
      System_Advert a; // Defaults for the fields a probe does not carry
      a.kind = (System_Advert_Kind)kind;
      a.projectHash = (uint32_t)data[6] | ((uint32_t)data[7] << 8) | ((uint32_t)data[8] << 16) | ((uint32_t)data[9] << 24);
      if (kind != ADVERT_PROBE) {
        a.cost = data[10];
        a.hops = data[11];
        a.capacity = data[12];
        a.flags = data[13];
        a.channel = data[14];
      }
      advert = a;
      ok = true;
    }
  }
  return ok;
}

int advertChooseRelay(const std::vector<System_AdvertHeard>& heard, const uint32_t ownHash, const uint8_t ownCost) {
  int best = -1;
  for (size_t i = 0; i < heard.size(); i++) {
    const System_AdvertHeard& h = heard[i];
    const System_Advert& a = h.advert;
    const bool usable = (a.kind == ADVERT_ANSWER) && (a.projectHash == ownHash) && (a.capacity > 0)
      && (a.flags & SYSTEM_ADVERT_FLAG_RELAYING)
      && ((a.cost < ownCost) || (ownCost >= SYSTEM_ROUTE_NONE));
    if (usable) {
      const bool better = (best < 0) || (a.cost < heard[best].advert.cost)
        || ((a.cost == heard[best].advert.cost) && (h.rssi > heard[best].rssi));
      if (better) {
        best = (int)i;
      }
    }
  }
  return best;
}
