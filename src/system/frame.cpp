/* Frugal-IoT - one message as bytes - see frame.h */

#include "system/frame.h"
#include "misc.h" // lprintf

std::vector<uint8_t> frameEncode(const String& topicPath, const String& payload, bool retain, int qos, size_t maxSize) {
  const char qos_char = '0' + qos; // 0 1 2 as for MQTT, or QOS_DOWNSTREAM which comes out as '<'
  const char retain_char = '0' + retain;
  const uint8_t* buffer = lprintf(maxSize, "%c%c%s:%s", // New buffer, deleted below
    qos_char, retain_char, topicPath.c_str(), payload.c_str());
  const size_t len = strlen(reinterpret_cast<const char*>(buffer)) + 1; // +1 to include the terminating NUL
  std::vector<uint8_t> frame(buffer, buffer + len);
  delete[] buffer;
  return frame;
}

bool frameDecode(const std::vector<uint8_t>& data, size_t maxLen,
                 String& topicPath, String& payload, bool& retain, int& qos, bool& downstream) {
  bool ok = false;
  // Three bytes is the shortest frame that can be read at all: qos, retain, and one byte of topic.
  // The test used to be (data.size() <= 0), which for an unsigned size only rejects an empty vector -
  // a one-byte packet then read data[1], and a two-byte one took the address of data[2], both past
  // the end. Nothing but the radio decides how long a packet is, so this has to be checked here.
  if ((data.size() > maxLen) || (data.size() < 3)) {
    Serial.printf("Frame: bad length=%u\n", (unsigned)data.size());
  } else {
    qos = data[0] - '0';
    downstream = data[0] == ('0' + QOS_DOWNSTREAM);
    retain = data[1] - '0'; // will be 0 or 1
    // frameEncode includes the terminating NUL, but these bytes arrived from outside, so nothing
    // guarantees one is present. strchr() and String() both read until they find a NUL, so a frame
    // without one would run off the end of the vector. Copying into a buffer terminated here means
    // neither can. On the heap rather than the stack: it used to be a stack array sized from
    // SYSTEM_LORAMESHER_MAXLEGITPACKET on App_LoRa_Recv's 4096-byte stack, which tied the largest
    // packet to that task's stack size.
    const size_t bodyLen = data.size() - 2;
    std::vector<char> body(bodyLen + 1);
    memcpy(body.data(), &data[2], bodyLen);
    body[bodyLen] = '\0';
    const char* colon = strchr(body.data(), ':');
    if (colon) {
      topicPath = String(body.data()).substring(0, colon - body.data());
      payload = colon + 1;
    } else { // Should not happen
      topicPath = body.data();
      payload = String();
    }
    ok = true;
  }
  return ok;
}
