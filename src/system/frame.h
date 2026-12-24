/* Frugal-IoT - one message as bytes, for links that carry raw frames rather than MQTT
 *
 * Used by every link a router talks over - LoRaMesher, ESP-NOW and mDNS (see "Packet formats" in
 * docs/MESSAGE_ROUTING.md). The format is LoRaMesher's original one:
 *
 *    <qos><retain><topic>:<payload>\0
 *
 * qos and retain are each one ASCII digit. A qos of QOS_DOWNSTREAM marks a frame going DOWN the
 * tree (gateway to node); everything else is going up. Two topics are control frames rather than
 * messages: "subscribe" (up, payload = the topic) and "resubscribe" (down, payload empty).
 *
 * Nodes on older firmware need not understand an extended format - a mesh is assumed to be all old
 * or all new - so this can grow, but nothing has needed to yet.
 */
#ifndef SYSTEM_FRAME_H
#define SYSTEM_FRAME_H

#include <Arduino.h>
#include <vector>

#define QOS_DOWNSTREAM 12 // In the qos byte: a downstream message (broker -> gateway -> node)

/* Encode a message. Includes the terminating NUL. Never longer than maxSize: a message that would be
 * is truncated, with a warning - which is what LoRaMesher's lprintf() did before this was split out.
 * A truncated frame still decodes, but carries a damaged payload, so maxSize wants to be generous.
 */
std::vector<uint8_t> frameEncode(const String& topicPath, const String& payload, bool retain, int qos, size_t maxSize);

/* Decode a frame that arrived from outside the node, so nothing about it can be trusted.
 * Returns false, after reporting, if it is shorter than 3 bytes (qos, retain and one byte of topic)
 * or longer than maxLen. A missing NUL or a missing ':' are tolerated: the first because the bytes
 * are copied into a terminated buffer, the second by treating the whole body as the topic.
 */
bool frameDecode(const std::vector<uint8_t>& data, size_t maxLen,
                 String& topicPath, String& payload, bool& retain, int& qos, bool& downstream);

#endif // SYSTEM_FRAME_H
