/*
  Base class for pretty much everything - or should be ! 
*/

#include "_settings.h"  // Settings for what to include etc
#include <Arduino.h>
#include <string>     // std::string, std::stoi
#include <string.h> // for strcmp in statusLines
#include "system/io.h"
#include "misc.h" // For StringF, changed(), IO_PAYLOAD_INVALID
#include <cmath> // for std::isnan
#include "system/frugal.h" // For frugal_iot

// ========== IO - base class for IN and OUT ===== 


IO::IO(const char * const sensorId, const char * const id, const String name, const char* const color, const bool w)
: sensorId(sensorId), id(id), name(name), 
topicTwig(StringF("%s/%s", sensorId, id)), 
color(color), default_color(color), wireable(w), wiredPath()
{};

IN::IN(const char* sensorId, const char * const id, const String name, const char * const color, const bool w)
: IO(sensorId, id, name, color, w) { };

OUT::OUT(const char* sensorId, const char * const id, const String name, const char * const color, const bool w)
: IO(sensorId, id, name, color, w) { };

void IO::wireTo(String topicPath) {
  // TODO probably should unsubscribe from previous BUT could be subscribed elsewhere
  wiredPath = topicPath; // can set to empty
  // Intentionally not subscribing out to its wired path, leads to unnecessary loopback
}
void IN::wireFrom(String topicPath) {
  // TODO probably should unsubscribe from previous BUT could be subscribed elsewhere
  IO::wireTo(topicPath);
  if (topicPath.length()) {
    frugal_iot.messages->subscribe(wiredPath);
  }
}
void IN::wireTo(String topicPath) { // Deprecated - see io.h
  wireFrom(topicPath);
}
void IN::wireFrom(OUT* out) {
  wireFrom(out->path());
}
void IN::wireFrom(System_Base* other) {
  OUT* out = other ? other->defaultOutput() : nullptr;
  if (out) {
    wireFrom(out);
  } else {
    Serial.print(F("Cannot wire ")); Serial.print(topicTwig); Serial.println(F(" - source has no default output"));
  }
}
String IN::setPath() {
  return frugal_iot.messages->setPath(topicTwig.c_str());
}
void OUT::wireTo(String topicPath) {
  IO::wireTo(topicPath);
}
void OUT::wireTo(IN* in) {
  wireTo(in->setPath());
}
void OUT::wireTo(System_Base* other) {
  IN* in = other ? other->defaultInput() : nullptr;
  if (in) {
    wireTo(in);
  } else {
    Serial.print(F("Cannot wire ")); Serial.print(topicTwig); Serial.println(F(" - destination has no default input"));
  }
}
String IO::path() {
  return frugal_iot.messages->path(topicTwig);
}
void IO::wireTo(IO* io) {
  wireTo(frugal_iot.messages->path(io->topicTwig)); // Subscribe to the twig of the IO
}
void IO::send(const System_Priority priority) { // priority defaults to PRIORITY_URGENT
  frugal_iot.messages->send(path(), StringValue(), MQTT_RETAIN, MQTT_QOS_ATLEAST1, priority);
  sent = true;
}
/* See io.h. The filesystem test is the point of this: a value that is only in RAM looks exactly
 * like one that will come back after a reboot, and on a node in a field that difference is most
 * of what you want to know.
 */
// maybeWriteToFS() appends /value for the IO's own value, and uses the bare leaf for a parameter.
// configPath(), as the writes use - this built the pre-flat "/sht/temperature/value" path, so after
// the flat layout (c63f5676) nothing was ever marked; caught by test/suites/test_hysteresis.
bool IO::persisted(const char* param) {
  return frugal_iot.fs_LittleFS
      && frugal_iot.fs_LittleFS->exists(frugal_iot.fs_LittleFS->configPath(sensorId, String(id) + "/" + (param ? param : "value")));
}

void IO::statusLine(Print* out, const char* param, const String& value, bool isPersisted, const String& defaultValue) {
  const String twig = param ? (topicTwig + "/" + param) : topicTwig;
  out->print(twig);
  out->print(' ');
  out->print(value);
  if (defaultValue.length()) {
    out->print(" (");
    out->print(defaultValue);
    out->print(')');
  }
  if (isPersisted) {
    out->print(" *");
  }
  out->print('\n');
}

/* Short form shows a parameter only when it differs from its default - the same test discover()
 * makes. A parameter persisted at its default value is a no-op: it changes nothing at setup, so
 * saying so is noise. The * still marks the ones that are shown and are held on the filesystem.
 */
void IO::statusLines(Print* out, bool full) {
  statusLine(out, nullptr, StringValue(), persisted(nullptr));
  // An unwired IO says enough by saying nothing, and most IOs on a node are unwired
  if (full || wiredPath.length()) {
    statusLine(out, "wired", wiredPath, persisted("wired"));
  }
  // Same test discover() makes - see the note there on why it is strcmp
  if (full || (color && default_color && strcmp(color, default_color))) {
    statusLine(out, "color", String(color), persisted("color"), full ? String(default_color) : String());
  }
}

void IO::discover() { // Descriptions go behind any reading - rule 10
  /* Send the value only if nothing has since boot. It used to be sent unconditionally, so on LoRa
   * every reading went out twice - once from the read, once from here. It is still needed when:
   * - a reading equals the initial value (e.g. rain 0.0), so set() sent nothing;
   * - the server holds a retained value from before the restart;
   * - an IN (threshold, setting) - nothing else ever sends those.
   * "sent" means queued, not delivered, so this no longer backs up a message the queue dropped.
   */
  if (!sent) {
    send(PRIORITY_BACKGROUND);
  }
  if (wireable) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "wired"), wiredPath, MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  /* strcmp, not "color != default_color", which compared the two pointers.
   *
   * Both are initialised from the same constructor argument, so for almost every IO that was a
   * pointer compared with itself: always equal, so the colour was never sent no matter how far
   * the code had drifted from the schema. The exceptions were the sensors that call
   * setDefaultColor() - Sensor_Soil, Sensor_LoadCell - where the two pointers differ and the
   * colour was sent even when the strings were identical.
   *
   * setDefaultColor() is what shows the intent: those sensors take a colour from the sketch and
   * record the schema's value as the default, so the question being asked is "did the sketch
   * override it" - which is about the values, not about where they are stored.
   */
  if (color && default_color && strcmp(color, default_color)) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "color"), String(color), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
}

// TO_ADD_INxxx 
float IN::floatValue() {
  shouldBeDefined();
  return 0.0; 
}
bool IN::boolValue() {
  shouldBeDefined();
  return false; 
}
// Base: types with no NaN cannot express "no reading", so they are always valid. INfloat overrides.
bool IN::isValid() {
  return true;
}
float INuint16::floatValue() {
  return value;
}
bool INuint16::boolValue() {
  return value;
}
String INuint16::StringValue() {
  return String(value);
}

float INfloat::floatValue() {
  return value;
}
bool INfloat::boolValue() {
  return value;
}
bool INfloat::isValid() {
  return !std::isnan(value);
}
// TODO do we really need all these interconversions, it might be for something we never do 
String INfloat::StringValue() {
  // Canonical, not String(NAN, width) - see IO_PAYLOAD_INVALID in misc.h for why that pads
  return std::isnan(value) ? String(F(IO_PAYLOAD_INVALID)) : StringFloat(value, width);
}

// See the note on IN::convertAndSet in io.h for when an IN has a setter at all
void INfloat::set(const float newvalue) {
  if (changed(newvalue, value)) {
    value = newvalue;
    send(); // No sendWired() - an IN subscribes to its wiredPath, it does not publish to it
  }
}

void INuint16::set(const uint16_t newvalue) {
  if (changed(newvalue, value)) {
    value = newvalue;
    send();
  }
}

float INbool::floatValue() {
  return value;
}
void INbool::set(const bool newvalue) {
  if (changed(newvalue, value)) {
    value = newvalue;
    send();
  }
}
bool INbool::boolValue() {
  return value;
}
String INbool::StringValue() {
  return String(value ? "1" : "0");
}
float INcolor::floatValue() {
  return 0;
}
bool INcolor::boolValue() {
  return 0;
}
String INcolor::StringValue() {
  // #RRGGBB
  // Check that always has r, g, b as two digits
  return StringF("#%02x%02x%02x",r,g,b);
}
float INtext::floatValue() {
  return value.toFloat();
}
bool INtext::boolValue() {
  return value == "true" || value.toInt(); // TODO-136 convert
}
String INtext::StringValue() { // Note this isn't a copy, but I think it will get copied if neces
  return value;
}
// TO_ADD_OUTxxx
float OUTfloat::floatValue() {
  return value;
}
bool OUTfloat::boolValue() {
  return value;
}
String OUTfloat::StringValue() {
  // This is what goes on the wire, so the invalid form has to be exactly IO_PAYLOAD_INVALID and
  // not whatever dtostrf pads it to - see misc.h.
  return std::isnan(value) ? String(F(IO_PAYLOAD_INVALID)) : StringFloat(value, width);
}
float OUTuint16::floatValue() {
  return value;
}
bool OUTuint16::boolValue() {
  return value;
}
String OUTuint16::StringValue() {
  return String(value);
}
float OUTbool::floatValue() {
  return value;
}
bool OUTbool::boolValue() {
  return value;
}
String OUTbool::StringValue() {
  return String(value ? "1" : "0");
  // Not sure why was returning strings like true or false 
  // Since INbool::convert only does toInt it needs to be "1' and "0"
  //return String(value ? "true" : "false");
}
/*float OUTtext::floatValue() {
  return value;
}
bool OUTtext::boolValue() {
  return value;
}
*/
String OUTtext::StringValue() {
  return value;
}

void IO::setup() {
    // Note topicTwig subscribed to by IN, not by OUT
}

void IN::setup() {
  IO::setup();
  // No longer subscribes since subscribe to node/set/<sensor>/leaf
}

// Options eg: sht/temp set/sht/temp/wired set/sht/temp set/sht/temp/max
// maybe rewrite as dispatchParm and override where required
// This is called, looping over all IN by 
bool IN::dispatch(System_Message &msg) {
  if (msg.module() == sensorId) {
    if (msg.isSet()) { // e.g : set/sht/temp/wired Note subclass handles set/sht/temp set/sht/temp/max etc
      if (msg.leaf().startsWith(id) && msg.leaf().endsWith("/wired")) { // Note: this is the "id" of the leaf, not of the sensor
        if (!(msg.payload == wiredPath)) { // if empty, or different
          wireFrom(msg.payload);
          msg.maybeWriteToFSandEcho();
          // Does not trigger a changed return
        }
      }
      // Also recognize leaf/value which is how will be written to disk or get problems with directories vs files
      if (msg.leaf() == id || (msg.leaf().startsWith(id) && msg.leaf().endsWith("/value"))) {
        // isSet usually comes from messages and needs echo as (!set) topic
        // !isSet usually comes from FS but also need to send
        const bool changed = convertAndSet(msg.payload); // Virtual - depends on type of INxxx
        if (changed) { 
          msg.maybeWriteToFSandEcho(true); 
        } // Append "/value"
        return changed;
      }
    }
  }
  // Check if topic matches what we are wired to
  if (msg.topicPath == wiredPath) {
    return convertAndSet(msg.payload);
  }
  return false; // Should not rerun calculations just because wiredPath changes - but will if/when receive new value
}

bool OUT::dispatch(System_Message &msg) {
  if (msg.module() == sensorId) {
    if (msg.isSet()) { // e.g : set/sht/temp/wired set/sht/temp set/sht/temp/max
      if (msg.leaf().startsWith(id) && msg.leaf().endsWith("/wired")) { // We are changing the path, not sending a value
        if (!(msg.payload == wiredPath)) {
          wiredPath = msg.payload;
          sendWired(); // Destination changed, send current value
          msg.maybeWriteToFSandEcho();
        }
      }
    }
    // Note intentionally can't set output values directly with e.g. set/sht/temp or sht/temp
    return false; // Should not rerun calculations just because wiredPath changes - but will if/when receive new value
  } else {
    return false;
  }
}

bool INfloat::dispatch(System_Message &msg) {
  if ( msg.module() == sensorId) { // check for this node 
    if (msg.isSet() && msg.leaf().startsWith(id)) { // Check set for this IO
      bool dispatched = false;
      float v = msg.payload.toFloat();
      if (msg.leaf().endsWith("/max")) {
        max = v;
        dispatched = true;
      } else if (msg.leaf().endsWith("/min")) {
        min = v;
        dispatched = true;
      }
      if (dispatched) {
        msg.maybeWriteToFSandEcho();
        return false; // value didnt change
      }
      // else drop through and dispatch to superclass
    }
  }
  // Catch generic case like color and incoming wired or (what this is wired to (even if !set))
  return IN::dispatch(msg);
}
bool OUTfloat::dispatch(System_Message &msg) {
  if (msg.module() == sensorId) {
    bool dispatched = false;
    if (msg.isSet() && msg.leaf().startsWith(id)) {
      float v = msg.payload.toFloat();
      if (msg.leaf().endsWith("/max")) {
        max = v;
        dispatched = true;
      } else if (msg.leaf().endsWith("/min")) {
        min = v;
        dispatched = true;
      }
      if (dispatched) {
        msg.maybeWriteToFSandEcho();
        return false; // value didnt change
      }
      // else drop through and dispatch to superclass
    }
  }
    // Catch generic case like color
  return OUT::dispatch(msg);
}
bool INuint16::dispatch(System_Message &msg) {
  if (msg.module() == sensorId) {
    bool dispatched = false;
    if (msg.isSet() && msg.leaf().startsWith(id)) {
      uint16_t v = msg.payload.toInt();
      if (msg.leaf().endsWith("/max")) {
        max = v;
        dispatched = true;
      } else if (msg.leaf().endsWith("/min")) {
        min = v;
        dispatched = true;
      } else if (msg.leaf().endsWith("/cycle")) { //TODO-210 this looks wrong structure though its skipping hte maybeWriteToFSandEcho correctly 
        int16_t newvalue = (int16_t)value + (int16_t)v;
        if (newvalue > (int16_t)max) { newvalue = (int16_t)min; }
        if (newvalue < (int16_t)min) { newvalue = (int16_t)max; }
        value = (uint16_t)newvalue; // TODO should this be set(newvalue) ? 
        return true; // value changed 
      }
      if (dispatched) {
        msg.maybeWriteToFSandEcho();
        return false; // value didnt change (just parameter)
      }
      // else drop through and dispatch to superclass
    }
  }
  // Catch generic case like color
  return IN::dispatch(msg);
}
bool OUTbool::dispatch(System_Message &msg) {
  if (msg.module() == sensorId) {
    bool dispatched = false;
    bool changed = false;
    if (msg.leaf().startsWith(id)) {
      if (msg.leaf().endsWith("/cycle")) {
        set(!value); // will send and sendWired if changed (which it has)
        dispatched = true;
        changed = true;
      }
      if (dispatched) {
        //msg.maybeWriteToFS(false); // Dont echo or write to FS since only /cycle and set will do the necessary sends
        return changed;
      }
      // else drop through and dispatch to superclass
    }
  }
  // Catch generic case - currently just /wired  (specifically I don't think it handles /value)
  return OUT::dispatch(msg);
}
bool OUTuint16::dispatch(System_Message &msg) {
  if (msg.module() == sensorId) {
    bool dispatched = false;
    bool needEcho = false;
    if (msg.isSet() && msg.leaf().startsWith(id)) {
      uint16_t v = msg.payload.toInt();
      if (msg.leaf().endsWith("/max")) {
        max = v;
        dispatched = true;
        needEcho = true;
      } else if (msg.leaf().endsWith("/min")) {
        min = v;
        dispatched = true;
        needEcho = true;
      } else if (msg.leaf().endsWith("/cycle")) { //TODO move to a function of OUTuint16
        // Complexity here is because this is a uint16 and cycling below min may go negative
        int16_t newvalue = value + (int16_t)v;
        if (newvalue > max) { newvalue = min; }
        if (newvalue < min) { newvalue = max; }
        set((uint16_t)newvalue); // Will do its own message sending if appropriate
      }
      if (needEcho) {
        msg.maybeWriteToFSandEcho();
      }
      if (dispatched) {
        return false; // value didnt change (just parameter)
      }
      // else drop through and dispatch to superclass
    }
  }
  // Catch generic case - currently just /wired (specifically I don't think it handles /value)
  return OUT::dispatch(msg);
}
// OUTtext::dispatch -> OUT::dispatch
/*
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
void IO::set(const float newvalue) {  
#pragma GCC diagnostic pop
  #ifdef CONTROL_DEBUG
    shouldBeDefined();
  #endif
}
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
void IO::set(const bool newvalue) {  
#pragma GCC diagnostic pop
  #ifdef CONTROL_DEBUG
    shouldBeDefined();
  #endif
}
*/
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
bool IO::dispatch(System_Message &msg) {
#pragma GCC diagnostic pop
  shouldBeDefined();
  return false;
}

#ifdef CONTROL_DEBUG
void IO::debug(const char* const where) {
  // Note subclass needs to provide terminating println (usually after a type-dependent value)
    Serial.print(where); 
    Serial.print(F(" topicTwig=")); Serial.print(topicTwig ? topicTwig : "NULL"); 
    Serial.print(F(" wireable")); Serial.print(wireable);
    if (wireable) {
      Serial.print(F(" wiredPath=")); Serial.print(wiredPath); 
    }
}
// TO_ADD_INxxx
void INfloat::debug(const char* const where) {
    IO::debug(where);
    Serial.print(F(" value=")); Serial.println(value); 
}
void INuint16::debug(const char* const where) {
  IO::debug(where);
  Serial.print(F(" value=")); Serial.println(value); 
}
void INcolor::debug(const char* const where) {
  IO::debug(where);
  // TODO-131 should be xx not x for "0" 
  Serial.print(F("r=")); Serial.print(r, HEX); 
  Serial.print(F("g=")); Serial.print(g, HEX); 
  Serial.print(F("b=")); Serial.print(b, HEX); 
}
void INtext::debug(const char* const where) {
  IO::debug(where);
  Serial.print(F(" value=")); Serial.println(value); 
}
void INbool::debug(const char* const where) {
  IO::debug(where);
  Serial.print(F(" value=")); Serial.println(value); 
}
// TO_ADD_OUTxxx
void OUTfloat::debug(const char* const where) {
    IO::debug(where);
    Serial.print(F(" value=")); Serial.println(value); 
}
void OUTbool::debug(const char* const where) {
    IO::debug(where);
    Serial.print(F(" value=")); Serial.println(value); 
}
void OUTuint16::debug(const char* const where) {
  IO::debug(where);
  Serial.print(F(" value=")); Serial.println(value); 
}
void OUTtext::debug(const char* const where) {
  IO::debug(where);
  Serial.print(F(" value=")); Serial.println(value); 
}
#endif

// ========== IN for some topic we are monitoring and the most recent value ===== 

// INfloat::INfloat() {}
// TO_ADD_INxxx
INfloat::INfloat(const char * const sensorId, const char * const id, const String name, float v, uint8_t width, float mn, float mx, float default_min, float default_max, char const * const c, const bool w)
  :   IN(sensorId, id, name, c, w), width(width), value(v), min(mn), max(mx), default_min(default_min), default_max(default_max) {
}
INfloat::INfloat(const char * const sensorId, const char * const id, const String name, float v, uint8_t width, float mn, float mx, char const * const c, const bool w)
  :   INfloat(sensorId, id, name, v, width, mn, mx, mn, mx, c, w) {
}

INfloat::INfloat(const INfloat &other)
: IN(other.sensorId, other.id, other.name, other.color, other.wireable), 
  width(other.width),
  value(other.value),
  min(other.min), max(other.max), default_min(other.default_min), default_max(other.default_max)
{ }
INuint16::INuint16(const char * const sensorId, const char * const id, const String name, uint16_t v, uint16_t mn, uint16_t mx, uint16_t default_min, uint16_t default_max, char const * const c, const bool w)
  :   IN(sensorId, id, name, c, w), value(v), min(mn), max(mx), default_min(default_min), default_max(default_max) {
}
INuint16::INuint16(const char * const sensorId, const char * const id, const String name, uint16_t v, uint16_t mn, uint16_t mx, char const * const c, const bool w)
  : INuint16(sensorId, id, name, v, mn, mx, mn, mx, c, w) {
}
INuint16::INuint16(const INuint16 &other) 
: IN(other.sensorId, other.id, other.name, other.color, other.wireable), value(other.value), min(other.min), max(other.max), default_min(other.default_min), default_max(other.default_max) {
}

INbool::INbool(const char * const sensorId, const char * const id, const String name, bool value, char const * const color, const bool wireable)
  :   IN(sensorId, id, name, color, wireable), value(value) {
}

INbool::INbool(const INuint16 &other) 
: IN(other.sensorId, other.id, other.name, other.color, other.wireable) {
  value = other.value;
}
INcolor::INcolor(const char * const sensorId, const char * const id, const String name, uint8_t r, uint8_t g, uint8_t b, const bool w)
  :   IN(sensorId, id, name, nullptr, w), r(r), g(g), b(b) {
    //TODO-130 this will fail as IN needs color set for discovery. 
}
INcolor::INcolor(const char * const sensorId, const char * const id, const String name, const char* const color, const bool w)
  :   IN(sensorId, id, name, color, w) {
    convertAndSet(color);
}

INcolor::INcolor(const INcolor &other) 
: IN(other.sensorId, other.id, other.name, other.color, other.wireable) {
  r = other.r;
  g = other.g;
  b = other.b;
}
INtext::INtext(const char * const sensorId, const char * const id, const String name, String value, char const * const color, const bool wireable)
  :   IN(sensorId, id, name, color, wireable), value(value) {
}

INtext::INtext(const INtext &other) : 
  IN(other.sensorId, other.id, other.name, other.color, other.wireable),
  value(other.value) {
}

// TO_ADD_INxxx
bool INfloat::convertAndSet(const String &p) {
  // Explicit rather than relying on toFloat()/atof() to parse "nan" - it does on newlib, but the
  // wire contract should not depend on the C library's spelling of it.
  const float v = (p == IO_PAYLOAD_INVALID) ? NAN : p.toFloat();
  if (changed(v, value)) {
    value = v;
    return true; // Need to rerun calcs
  }
  return false; // nothing changed
}
bool INuint16::convertAndSet(const String &p) {
  uint16_t v = p.toInt();
  if (changed(v, value)) {
    value = v;
    return true; // Need to rerun calcs
  }
  return false; // nothing changed
}
bool INbool::convertAndSet(const String &payload) {
  const bool v = payload.toInt();
  //Serial.print("XXX "); Serial.print(id); Serial.print(F(" converted ")); Serial.print(payload); Serial.print(F(" to ")); Serial.println(v);
  if (changed(v, value)) {
    value = v;
    return true; // Need to rerun calcs
  }
  return false; // nothing changed
}
bool INcolor::convertAndSet(const String &p) {
  return convertAndSet(p.c_str());
}
// #RRGGBB (also works on 0xRRGGBB)
bool INcolor::convertAndSet(const char* p1) {
  if (p1[0] == '#') {
    p1 += 1; // Skip # in #x030a1
  } else if (p1[0] == '0' && p1[1] == 'x') {
    p1 += 2; // Skip 0x
  }
  uint32_t rgb = strtoul(p1, nullptr, 16);
  uint8_t r = (rgb >> 16) & 0xFF;
  uint8_t g = (rgb >> 8) & 0xFF;
  uint8_t b = rgb & 0xFF;
  if (changed(r, this->r) || changed(g, this->g) || changed(b, this->b)) {
    this->r = r;
    this->g = g;
    this->b = b;
    return true; // Need to rerun calcs
  }
  return false; // nothing changed
}
bool INtext::convertAndSet(const String &payload) {
  if (changed(payload, value)) {
    value = payload; 
    return true; // Need to rerun calcs
  }
  return false; // nothing changed
}

// TO_ADD_INxxx

void INfloat::discover() {
  if (min != default_min) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "min"), StringFloat(min, width), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  if (max != default_max) { // Was "min != default_max" - compared the wrong field
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "max"), StringFloat(max, width), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  IN::discover();
}
void INuint16::discover() {
  if (min != default_min) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "min"), String(min), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  if (max != default_max) { // Was "min != default_max" - compared the wrong field
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "max"), String(max), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  IN::discover();
}
/* Using base class's which calls class's StringValue
  void INcolor::discover() {
    IN::discover();
  }
*/
// INbool and INtext, INcolor are fine witb the superclass (just sending color)

// ========== OUT for some topic we are potentially sending to ===== 

//OUTfloat::OUTfloat() {};
//OUTbool::OUTbool() {};
// TO_ADD_OUTxxx
OUTbool::OUTbool(const char * const sensorId, const char* const id, const String name, bool v, char const * const color, const bool w)
  :   OUT(sensorId, id, name, color, w), value(v)  {
}
OUTfloat::OUTfloat(const char * const sensorId, const char* const id, const String name,  float v, uint8_t width, float mn, float mx, float default_min, float default_max, char const * const color, const bool w)
  :   OUT(sensorId, id, name, color, w), width(width), min(mn), max(mx), default_min(default_min), default_max(default_max), value(v) {
}
OUTfloat::OUTfloat(const char * const sensorId, const char* const id, const String name,  float v, uint8_t width, float mn, float mx, char const * const color, const bool w)
  :   OUTfloat(sensorId, id, name, v, width, mn, mx, mn, mx, color, w) { 
}
OUTuint16::OUTuint16(const char * const sensorId, const char* const id, const String name,  uint16_t v, uint16_t mn, uint16_t mx, char const * const color, const bool w)
  :   OUT(sensorId, id, name, color, w), value(v), min(mn), max(mx), default_min(mn), default_max(mx) {
}
OUTtext::OUTtext(const char * const sensorId, const char* const id, const String name,  const String v, char const * const color, const bool w)
  :   OUT(sensorId, id, name, color, w), value(v) {
}

// OUT::setup() - note OUT does not subscribe to the topic, it only sends on the topic

// TO_ADD_OUTxxx
OUTbool::OUTbool(const OUTbool &other) 
: OUT(other.sensorId, other.id, other.name, other.color, other.wireable) {
  value = other.value;
}
OUTfloat::OUTfloat(const OUTfloat &other) 
: OUT(other.sensorId, other.id, other.name, other.color, other.wireable) {
  value = other.value;
  width = other.width;
  min = other.min;
  max = other.max;
}
OUTuint16::OUTuint16(const OUTuint16 &other) 
: OUT(other.sensorId, other.id, other.name, other.color, other.wireable), 
  value(other.value),
  min(other.min), max(other.max), 
  default_min(other.default_min), default_max(other.default_max)
  {}

// TO_ADD_OUTxxx
// Called when either value, or wiredPath changes
/* wiredPath is normally a set/ path on another node (or this one), so this is a command: QoS 1, so the
 * broker holds it for a node that is asleep, and not retained, since the receiving IN writes the value
 * to its own flash and a retained command would be replayed at its every fresh subscribe. The same
 * rule the client follows for set/ - see MqttTopic's constructor in frugal-iot-client.
 */
void OUT::sendWired(bool retain, uint8_t qos) { // defaults to not retained, MQTT_QOS_ATLEAST1
  if (wiredPath.length()) {
    // Three possibilities = normal = send+loop qos=2 & local = loopback; qos=2 & remote = sendRemote
    if (qos == MQTT_QOS_EXACTLY1) {
      // Either loopback or send, but not both
      if (wiredPath.startsWith(frugal_iot.messages->topicPrefix)) {
        frugal_iot.messages->queueLoopback(wiredPath, StringValue()); // Wired path out, but its to this node
      } else {
        frugal_iot.messages->sendRemote(wiredPath, StringValue(), retain, qos, 0x00);
      }
    } else {
      frugal_iot.messages->send(wiredPath, StringValue(), retain, qos); // TODO note defaulting to 1DP which may or may not be appropriate
    }
  }
}
// TO-ADD-OUTxxx
void OUTfloat::set(const float newvalue) {
  // changed() not != : NAN != NAN is true, so a sensor stuck invalid would otherwise resend
  // IO_PAYLOAD_INVALID every single read and re-run every wired control with it.
  if (changed(newvalue, value)) {
    value = newvalue;
    send();
    sendWired();
  }
}
void OUTuint16::set(const uint16_t newvalue) {
  if (changed(newvalue, value)) {
    value = newvalue;
    send();
    sendWired();
  }
}
void OUTtext::set(const String newvalue) {
  if (changed(newvalue, value)) {
    value = newvalue;
    send();
    sendWired();
  }
}
void OUTbool::send(const System_Priority priority) { // priority defaults to PRIORITY_URGENT
  // String(value) will send 0 or 1, while StringValue() would send "true" or "false"
  frugal_iot.messages->send(path(), String(value), MQTT_RETAIN, MQTT_QOS_ATLEAST1, priority);
  sent = true;
}
void OUTbool::set(const bool newvalue) {
  if (changed(newvalue, value)) {
    value = newvalue;
    send();
    sendWired();
  }
}
// Base is a no-op - see the declaration in io.h. A uint16, bool or text output has no value it
// could publish that does not also look like a legitimate reading, so it stays as it was.
void OUT::setInvalid() { }
void OUTfloat::setInvalid() {
  set(NAN); // changed() in set() means this publishes once on the transition, not every read
}

// TO-ADD-OUTxxx - min/max lines, on the four types that have them. Short form shows one only
// when it differs from the default, matching what discover() bothers to send.
void INfloat::statusLines(Print* out, bool full) {
  IN::statusLines(out, full);
  if (full || (min != default_min)) {
    statusLine(out, "min", StringFloat(min, width), persisted("min"), full ? StringFloat(default_min, width) : String());
  }
  if (full || (max != default_max)) {
    statusLine(out, "max", StringFloat(max, width), persisted("max"), full ? StringFloat(default_max, width) : String());
  }
}
void INuint16::statusLines(Print* out, bool full) {
  IN::statusLines(out, full);
  if (full || (min != default_min)) {
    statusLine(out, "min", String(min), persisted("min"), full ? String(default_min) : String());
  }
  if (full || (max != default_max)) {
    statusLine(out, "max", String(max), persisted("max"), full ? String(default_max) : String());
  }
}
void OUTfloat::statusLines(Print* out, bool full) {
  OUT::statusLines(out, full);
  if (full || (min != default_min)) {
    statusLine(out, "min", StringFloat(min, width), persisted("min"), full ? StringFloat(default_min, width) : String());
  }
  if (full || (max != default_max)) {
    statusLine(out, "max", StringFloat(max, width), persisted("max"), full ? StringFloat(default_max, width) : String());
  }
}
void OUTuint16::statusLines(Print* out, bool full) {
  OUT::statusLines(out, full);
  if (full || (min != default_min)) {
    statusLine(out, "min", String(min), persisted("min"), full ? String(default_min) : String());
  }
  if (full || (max != default_max)) {
    statusLine(out, "max", String(max), persisted("max"), full ? String(default_max) : String());
  }
}

void OUTfloat::discover() {
  if (min != default_min) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "min"), StringFloat(min, width), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  if (max != default_max) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "max"), StringFloat(max, width), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  OUT::discover();
}
void OUTuint16::discover() {
  if (min != default_min) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "min"), String(min), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  if (max != default_max) {
    frugal_iot.messages->send(frugal_iot.messages->path(sensorId, id, "max"), String(max), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
  }
  OUT::discover();
}
// OUTtext::discover -> OUT::discover

// These are mostly to stop the compiler complaining about missing vtables
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
float IO::floatValue() { shouldBeDefined(); return 0.0; }
float OUT::floatValue() { shouldBeDefined(); return 0.0; }
bool OUT::boolValue() { shouldBeDefined(); return false; }
String IO::StringValue() { shouldBeDefined(); return String(); }
bool IN::convertAndSet(const String &payload) { shouldBeDefined(); return false;}
#pragma GCC diagnostic pop
