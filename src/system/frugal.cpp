/* Frugal-Iot main controller class 
 * 
 * One class to rule them all .... 
 * You should be able to get to any data structure from here.
 * 
 * DRAFT: This is a first-cut, it will be incrementally added to while (hopefully) maintaining 
 * working code, though potentially at the risk of inconsistency 
 * i.e. some things will be handled the OLD way, and some the new - through here.
 * 
 * See https://github.com/mitra42/frugal-iot/issues/141 for discussion and task list
 * 
 * QUICK TODOs - remove as done
 * 
 * Incremental tasks
 *  Move material from main.cpp::setup to System_Frugal::setup
 */

 // Defines because cannot pass parameters to constructor
#ifndef SYSTEM_FRUGAL_PROJECT
  #define SYSTEM_FRUGAL_PROJECT "developers"
#endif

#include "_settings.h" // Note - ideally shouldnt be dependent on anything here

#ifdef ESP32
#include <mbedtls/platform.h>
#include <esp_heap_caps.h>

/*
 * Give mbedTLS the PSRAM.
 *
 * A board with 2MB of PSRAM was failing a TLS handshake for want of 33KB, because mbedTLS never
 * looks at PSRAM. Ordinary malloc does - CONFIG_SPIRAM_USE_MALLOC is set and anything over
 * CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL (4096) goes external - but ESP-IDF deliberately opts mbedTLS
 * out of that, in esp_config.h:
 *
 *   #define MBEDTLS_PLATFORM_MEMORY
 *   #define MBEDTLS_PLATFORM_STD_CALLOC   esp_mbedtls_mem_calloc
 *
 * and with CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC set, that function demands MALLOC_CAP_INTERNAL. So a
 * node can have two megabytes free and still fail to allocate a 16KB record buffer.
 *
 * STD_CALLOC rather than CALLOC_MACRO is what makes this fixable here: it is the initial value of a
 * function pointer, so replacing it at runtime works and needs no rebuilt framework. Changing it
 * through sdkconfig would mean custom_sdkconfig, which recompiles the whole IDF.
 *
 * The fallback to internal matters. Hardware AES, GCM, SHA and MPI are all enabled and those
 * peripherals use DMA; ESP-IDF bounces external-RAM buffers through internal memory for them, but
 * that is the part of this least travelled, and an allocation that PSRAM cannot serve should get
 * internal RAM rather than fail.
 */
static void* frugal_mbedtls_calloc(size_t n, size_t size) {
  void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return p;
}
// heap_caps_free takes either kind of pointer, so this is safe for anything the previous allocator
// handed out before the swap below.
static void frugal_mbedtls_free(void* p) { heap_caps_free(p); }
#endif // ESP32

// The check that an ESP8266 Arduino IDE build has its <sketch>.ino.globals.h is in Frugal-IoT.h
#include "system/frugal.h"
#include "misc.h"
#ifdef ESP32
  #include <ESPmDNS.h>
#endif
#ifndef SYSTEM_SERVER_PRODUCTION
  #define SYSTEM_SERVER_PRODUCTION "https://frugaliot.naturalinnovation.org"
#endif
#ifndef SYSTEM_SERVER_LOCAL
  #define SYSTEM_SERVER_LOCAL "http://frugaliot.local:8080"
#endif
#include "system/group.h"
#include "system/interface.h"

void System_Frugal::dispatch(System_Message &msg) {
  // Handle messages at top level - check for own, and if not loop through all other modules
// e.g. topicSensorId: "sht"  topicTwig: "temperature" or "temperature/max"  payload="23.0" 
  if (msg.isSet() && (msg.module() == id)) {
    bool dispatched = false;
    bool needrestart = false;
    bool changed = false;
    if (msg.leaf() == "org") {
      // Same rule as project: blank is ignored, and the credential belongs to the old org
      if (msg.payload.length() && (msg.payload != org)) {
        org = msg.payload;
        if (mqtt) { mqtt->forgetCredential(); }
        needrestart = true;
        changed = true;
      }
      dispatched = true;
    } else if (msg.leaf() == "project") { 
      // Unclear we should be changing project on a device live
      // A blank project would leave the node publishing under org//node and unable to enrol, so ignore it.
      if (msg.payload.length() && ((msg.payload) != project)) {
        // Serial.print("XXX Project change from "); Serial.print(project); Serial.print(" to "); Serial.println(payload);
        project = String(msg.payload); // Note weirdness, it really needs to copy 
        // TODO needs to restart if the value changes - so 
        // TODO - needs to redo stuff that uses "project"
        // A credential only lets a node publish under its own org/project/node, so the old one
        // would connect and then have everything it sends dropped. Enrol afresh in the new project.
        if (mqtt) { mqtt->forgetCredential(); }
        needrestart = true;
        changed = true;
      // } else {  Serial.println("XXX project matches");
      }
      dispatched = true;
    // Handled by System_Base
    //} else if (topicLeaf == "name") {
    //  name = String(payload); // Note weirdness, it really needs to copy
    //  dispatched = true;
    } else if (msg.leaf() == "description") {
      if ((msg.payload) != description) {
        description = msg.payload;
        changed = true;
      }
      dispatched = true;
    } else if (msg.leaf() == "server") {
      // Not over MQTT or a mesh: see server in frugal.h. Not echoed, as a set/ back would be refused.
      if (msg.isFromFS()) {
        server = normalizeServer(msg.payload); // mqtt/hostname was saved with it
      } else if (msg.isFromSerial() || msg.isFromCaptive()) {
        const String s = normalizeServer(msg.payload);
        if (!s.length() || s.startsWith("http://") || s.startsWith("https://")) {
          if (s != server) { setServer(s); }
        } else {
          Serial.print(F("server must start http:// or https:// - ignored: ")); Serial.println(s);
        }
      }
      dispatched = true;
    } else if (msg.leaf() == "location") {
      // Unlike org and project, blank is accepted: it is how a location is cleared
      if ((msg.payload) != location) {
        location = msg.payload;
        changed = true;
      }
      dispatched = true;
    }
    if (changed) {
      msg.maybeWriteToFSandEcho(); // Save for next time (echo though not logged, so saved on MQTT server)
    } 
    if (!dispatched) {
      System_Base::dispatch(msg);
    }
    if (needrestart) {
      if (msg.isFromSerial()) {
        restartPending = true;
      } else {
        ESP.restart();
      }
    }
  } 
  // Loop over all other actuators, sensors, controls etc -
  // need to do even if dispatched because some modules might have a wired path to this.
  System_Group::dispatch(msg);
}

// No port means the box's own server for http, and a proxy in front for https - LOCAL_OTA_PLAN.md O-3
String System_Frugal::normalizeServer(String s) {
  s.trim();
  while (s.endsWith("/")) { s.remove(s.length() - 1); }
  if (s.startsWith("http://")) {
    int end = s.indexOf('/', 7);
    if (end < 0) { end = s.length(); }
    if (s.substring(7, end).indexOf(':') < 0) { s = s.substring(0, end) + ":8080" + s.substring(end); }
  }
  return s;
}
static String serverHost(const String& s) {
  const int start = s.indexOf("://") + 3;
  int end = start;
  while (end < (int)s.length() && s[end] != ':' && s[end] != '/') { end++; }
  return s.substring(start, end);
}
// The broker follows: the server's host, or the compiled one again for Auto
void System_Frugal::setServer(const String& s) {
  server = s;
  writeConfigToFS("server", s);
  if (mqtt) { mqtt->setHostname(s.length() ? serverHost(s) : String(mqtt->defaultHostname)); }
}
void System_Frugal::autoServer() {
  #if defined(ESP32) && !defined(SYSTEM_MDNS_WANT)
    MDNS.begin(nodeid.c_str()); // Resolving a .local name needs the responder; System_MDNS starts it otherwise
  #endif
  // ESP8266 needs no responder: its lwIP is built with LWIP_DNS_SUPPORT_MDNS_QUERIES, so .local goes out as mDNS
  IPAddress ip;
  if (WiFi.hostByName("frugaliot.local", ip) && ip != IPAddress((uint32_t)0)) {
    Serial.print(F("Server: frugaliot.local is ")); Serial.println(ip);
    setServer(SYSTEM_SERVER_LOCAL);
  } else {
    Serial.println(F("Server: no frugaliot.local, using the compiled URLs"));
  }
}
// A choice rather than a URL to type, as nearly every node is production or a box on its own LAN
void System_Frugal::serverChoice(AsyncResponseStream* response) {
  const bool prod = (server == SYSTEM_SERVER_PRODUCTION);
  const bool local = (server == SYSTEM_SERVER_LOCAL);
  const bool other = server.length() && !prod && !local;
  response->print(String(F("<p><label>")) + T->Server + F(":<br><select onchange=\"var i=this.nextElementSibling;"
    "if(this.value=='o'){i.style.display='';i.focus()}else{i.style.display='none';i.value=this.value;s(i.name,this.value)}\">"));
  response->print(String(F("<option value=''")) + (server.length() ? "" : " selected") + ">" + T->Auto + F("</option>"));
  response->print(String(F("<option value='" SYSTEM_SERVER_PRODUCTION "'")) + (prod ? " selected" : "") + ">" + T->Production + F("</option>"));
  response->print(String(F("<option value='" SYSTEM_SERVER_LOCAL "'")) + (local ? " selected" : "") + F(">frugaliot.local</option>"));
  response->print(String(F("<option value='o'")) + (other ? " selected" : "") + ">" + T->Other + F("</option></select>"));
  response->print(String(F("<input name='")) + id + F("/server' value='") + server + F("' maxlength=100")
    + (other ? "" : " style='display:none'")
    + F(" placeholder='http://192.168.8.1' autocapitalize=none autocorrect=off spellcheck=false onchange=\"s(this.name,this.value)\"></label></p>"));
}

void System_Frugal::discover() {
  if (!discoveredSelf) {
    messages->send(leaf2path("name"), name, MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
    messages->send(leaf2path("description"), description, MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
    // A node that has never been given a location publishes nothing for it
    if (location.length()) {
      messages->send(leaf2path("location"), location, MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
    }
    discoveredSelf = true;
  }
  // Commented out because already sending ota_key which contains it.
  //messages->send(leaf2path("board"), SYSTEM_OTA_SUFFIX, MQTT_RETAIN, MQTT_QOS_ATLEAST1);
  System_Group::discover(); // Sets our own 'discovered' when every member is done
}

/* A header saying which node this came from and when, then every module.
 *
 * The header matters because these get pasted into bug reports: without it a dump is just a list
 * of numbers that could have come from anywhere.
 */
void System_Frugal::statusLines(Print* out, bool full) {
  out->print(nodeid); out->print(' '); out->print(org); out->print('/'); out->println(project);
  out->print(name); out->print(" - "); out->println(description);
  // Uptime is millis(), which deep sleep resets - so on a sleeping node this is time since the
  // last wake, not since power on. Said plainly rather than quietly reported as uptime.
  out->print(F("awake ")); out->print(millis() / 1000); out->println(F("s"));
  if (time && time->isTimeSet()) {
    out->print(F("time ")); out->println(time->dateTime());
  } else {
    // Distinguishes "no clock" from "clock says 1970", which look the same in a bare timestamp
    out->println(F("time not set"));
  }
  // How this node reaches the broker - the first question about a node on ESP-NOW or LoRa
  out->print(F("uplink ")); out->print(messages->ownUplink());
  if (messages->activeUplink()) {
    out->print(F(" cost ")); out->print(messages->ownCost());
    out->print(F(" hops ")); out->print(messages->ownHops());
  }
  out->println();
  if (server.length()) { out->print(F("server ")); out->println(server); }
  out->println();
  System_Group::statusLines(out, full);
}

void System_Frugal::captiveLines(AsyncResponseStream* response) {
  captive->addString(response, id, "project", project, T->Project, 2, 15);
  captive->addString(response, id, "name", name, T->DeviceName, 3, 15);
  captive->addString(response, id, "description", description, T->Description, 3, 40);
  serverChoice(response);
  System_Group::captiveLines(response);
}

// Note this constructor is running BEFORE Serial is enabledd
System_Frugal::System_Frugal(const char* org, const char* project, const char* name, const char* description)
: System_Group("frugal_iot", name),
  org(org),
  project(project),
  description(description),
    // Use the unique id of the ESP32 or ESP8266 - has to be before anything calls messages.path
  #ifdef ESP32
    nodeid(String(F("esp32-")) + (Sprintf("%06" PRIx64, ESP.getEfuseMac() >> 24))),
  #elif defined(ESP8266)
    nodeid(String(F("esp8266-")) + (Sprintf("%06" PRIx32, ESP.getChipId()))),
  #else
    #error nodeid Only defined for ESP32 and ESP8266
  #endif
  actuators(new System_Group("actuators", "Actuators")),
  sensors(new System_Group("sensors", "Sensors")),
  controls(new System_Group("controls", "Controls")),
  system(new System_Group("system", "System")),
  buttons(new System_Buttons("buttons", "Buttons")),
  captive(new System_Captive()),
  powercontroller(new System_Power()), // Must be before Discovery and OTA
  discovery(new System_Discovery()),  // Must be after Power (for timers)
  #ifdef SYSTEM_LORA_WANT
    lora(new System_LoRa()),
  #endif
  #ifdef SYSTEM_LORAMESHER_WANT
    loramesher(new System_LoraMesher()),
  #endif
  #ifdef SYSTEM_ESPNOW_WANT
    espnow(new System_ESPNow()),
  #endif
  #ifdef SYSTEM_MDNS_WANT
    mdns(new System_MDNS()),
  #endif
    messages(new System_Messages()),
  // mqtt is added in main.cpp > configure_mqtt(host,user,password)
  #ifdef ACTUATOR_OLED_WANT // Set in _settings.h on applicable boards or can be added by main.cpp
    #ifdef OLED_WIRE
      oled(new Actuator_OLED(&OLED_WIRE)),
    #else // An SPI panel has no I2C bus to name - the constructor defaults the unused argument
      oled(new Actuator_OLED()),
    #endif
  #endif // ACTUATOR_OLED_WANT
  #if defined(SYSTEM_OTA_PREFIX) && defined(SYSTEM_OTA_SUFFIX)
    ota(new System_OTA()), // Must be after Power (for timers)
  #endif
  fs_LittleFS(new System_LittleFS()),
  time(nullptr), // time is optional and setup by main.cpp if needed
  wifi(new System_WiFi())
{
  // Note order that things are added is significant - this is the order they will be run in each call that goes thru groups.
  #ifdef LED_BUILTIN // defined by board or _settings.h
    actuators->add(led = new Actuator_Ledbuiltin(LED_BUILTIN)); // Default LED builtin actuator at default brightness and white
  #endif
  #ifdef ACTUATOR_OLED_WANT // Set in _settings.h on applicable boards or can be added by main.cpp
    actuators->add(oled);
  #endif
  sensors->add(new Sensor_Health("health", "System"));
  add(actuators);
  add(sensors);
  add(controls);
  add(buttons); 
  system->add(fs_LittleFS);
  system->add(messages);
  system->add(wifi);
  system->add(powercontroller);
  system->add(discovery);
  system->add(new System_Watchdog());
  #if defined(SYSTEM_OTA_PREFIX) && defined(SYSTEM_OTA_SUFFIX)
    system->add(ota);
  #endif
  #ifdef SYSTEM_LORA_WANT
    system->add(lora);
  #endif // SYSTEM_LORA_WANT
  #ifdef SYSTEM_LORAMESHER_WANT
    system->add(loramesher);
    messages->addUplink(loramesher->uplink); // Behind MQTT's - see System_Messages::addUplink
  #endif // SYSTEM_LORAMESHER_WANT
  system->add(captive); // Must come before mdns — captive starts the server
  #ifdef SYSTEM_ESPNOW_WANT
    system->add(espnow);  // After wifi and captive, which start the radio it needs
    messages->addUplink(espnow->uplink);
  #endif // SYSTEM_ESPNOW_WANT
  #ifdef SYSTEM_SERIALCONFIG_WANT
    system->add(new System_SerialConfig());
  #endif
  #ifdef SYSTEM_MDNS_WANT
    system->add(mdns);  // setup() adds its STA route to captive's server
    messages->addUplink(mdns->uplink); // Up through a peer on the same WiFi - see mdns.h
  #endif // SYSTEM_MDNS_WANT
  add(system);
}

void System_Frugal::configure_mqtt(const char* hostname, const char* username, const char* password) {
  system->add(mqtt = new System_MQTT(hostname, username, password));
  messages->addUplink(mqtt->uplink);
}
// No username or password in the image: the node asks the server for its own at first boot, and
// keeps it in LittleFS. The enrolment secret it presents grants only enrolment.
void System_Frugal::configure_mqtt_enrolled(const char* hostname, const char* enrolment_secret) {
  system->add(mqtt = new System_MQTT(hostname, nullptr, nullptr));
  messages->addUplink(mqtt->uplink);
  mqtt->configure_enrolment(enrolment_secret);
}
void System_Frugal::configure_power(System_Power_Type t, unsigned long cycle_ms, unsigned long wake_ms) {
  powercontroller->configure(t, cycle_ms, wake_ms);
}
Sensor_Battery* System_Frugal::configure_battery(const uint8_t pin, float_t voltage_divider, float min, float max) {
  sensors->add(battery = new Sensor_Battery(pin, voltage_divider, min, max));
  return battery;
} 

void System_Frugal::pre_setup() {
  // Early initial stuff - happens BEFORE do System_Message::setup which uses config 
  /* Note powercontroller->pre_setup() BEFORE checkLevel() in both branches: it turns on the
   * board-level rail, and on a board where one pin gates everything that pin may gate the battery
   * divider too, so a reading taken ahead of it would be a reading of nothing. It used to come
   * after both, down beside fs_LittleFS->pre_setup().
   */
  #ifdef SYSTEM_POWER_DEBUG
    // Need serial for debugging
    startSerial(); // Encapsulate setting up and starting serial

    Serial.println("Serial started");
    powercontroller->pre_setup();
    powercontroller->checkLevel(); // Check voltage level
  #else
    // Shut down before enable startSerial to keep power draw minimal
    powercontroller->pre_setup();
    powercontroller->checkLevel();
    startSerial(); // Encapsulate setting up and starting serial
  #endif
  //delay(5000); // Was here from the PSRAM work - on a deep-sleep node it cost 5s of every wake
  /*
   * Before anything can open a TLS connection - enrolment is the first, from setup_after_wifi.
   * Only where there is PSRAM to give it: getPsramSize() is a RUNTIME check on purpose, because
   * BOARD_HAS_PSRAM is set by board definitions for modules that are also sold without the die.
   */
  #ifdef ESP32
    if (ESP.getPsramSize() > 0) {
      if (mbedtls_platform_set_calloc_free(frugal_mbedtls_calloc, frugal_mbedtls_free) == 0) {
        Serial.print(F("TLS allocating from PSRAM, free: ")); Serial.println(ESP.getFreePsram());
      } else {
        Serial.println(F("Could not point TLS at PSRAM - it will use internal RAM"));
      }
    }
  #endif
  /* The language tables, before any module's setup() - T is null until then, and a module may show
   * text in setup(): Control_Menu draws its home screen, which can include T->Back. They used to be
   * built in System_Captive::setup(), but the system group is set up last, after the controls.
   * The language actually chosen is still read later, by System_Captive::setup().
   */
  captive->setupLanguages();
  fs_LittleFS->pre_setup();
  // Project BEFORE it builds the prefix for topics, which will happen when reads first entry in readConfigFromFS()
  String newProject = fs_LittleFS->slurp(fs_LittleFS->configPath(id, "project"), true); // ignores if not found
  if (newProject.length()) {
    project = newProject;
    // After the assignment, not before it - this printed the value it was about to replace, so the
    // one line saying which project the node is in reported the compiled-in default while the node
    // used the one from the filesystem.
    Serial.print(F("Project set to:")); Serial.println(project);
  }
  // Org the same way, and for the same reason: it is part of the topic prefix
  String newOrg = fs_LittleFS->slurp(fs_LittleFS->configPath(id, "org"), true);
  if (newOrg.length()) {
    org = newOrg;
    Serial.print(F("Org set to:")); Serial.println(org);
  }
  // Note this will read project again
  readConfigFromFS(); // Reads config (project, name) and passes to our dispatch - note this just reads frugal_iot/ not other directories which are read in actuator,sensor,control,system_xxx.setup
}
void System_Frugal::setup() {
  /* First: a deep-sleep wake by a wakeOnPin() pin - a rain tip - is handled and, usually, goes
   * straight back to sleep from in here. The modules are constructed by now, so have registered.
   */
  powercontroller->pinWakeFastPath();
  // By the time this is run, mqtt should have been added, and serial started in main.cpp -> pre_setup
  #ifdef SYSTEM_FRUGAL_DEBUG
    Serial.print(F("Setup: "));
  #endif
  #ifdef SYSTEM_GROUP_HEAP_DEBUG
    // Baseline before any module runs, so the per-module lines below can be read as deltas.
    Serial.printf("heap at start of setup: free=%u largest=%u\n",
      (unsigned)ESP.getFreeHeap(),
      #ifdef ESP8266
        (unsigned)ESP.getMaxFreeBlockSize());
      #else
        (unsigned)ESP.getMaxAllocHeap());
      #endif
  #endif
  /* Power up every bus before the devices on them are set up.
   *
   * The sketch has constructed its sensors by now, so the buses exist; each device's own pin is
   * driven by its own setup(), inside System_Group::setup() below. Same ordering as
   * System_Power::recover(), which is the other end of the same lifecycle - see
   * system/interface.h.
   */
  if (System_Interface::powerUpAll()) {
    delay(SYSTEM_POWER_ON_DELAY); // Only paid on a board that actually switches a bus rail
  }
  System_Group::setup(); // includes WiFi
  #if defined(SYSTEM_OTA_PREFIX) && defined(SYSTEM_OTA_SUFFIX)
    ota->setup_after_mqtt_setup(); // just initializes - and not totally sure why do here and not in setup_after_wifi
  #endif
  #ifdef SYSTEM_FRUGAL_DEBUG
     Serial.println();
  #endif
}
// This is called from the loop() when wifi state machine gets to connected
void System_Frugal::setup_after_wifi() {
  static bool setup_after_wifi_done = false;
  if (!setup_after_wifi_done) {
    setup_after_wifi_done = true; 
    if (time) { // If time has been constructed
      time->setup_after_wifi();
    }
    mqtt->setup_after_wifi();
    #if defined(SYSTEM_OTA_PREFIX) && defined(SYSTEM_OTA_SUFFIX)
      ota->setup_after_wifi(); // Check for new software if its time
    #endif
  }
}
void System_Frugal::setup_after_mqtt() {
  #ifdef SYSTEM_LORAMESHER_WANT
    loramesher->checkRole();
  #endif
}

void System_Frugal::infrequently() {
  //heap_print(F("infrequent"));
  System_Group::infrequently();
  //heap_print(F("/infrequent"));
}

// These are things done one time per period - where a period is the time set in powercontroller->cycle_ms
void System_Frugal::periodically() {
  System_Group::periodically();
}

// Main loop() - call this from main.cpp
#ifdef SYSTEM_FRUGAL_LOOP_DEBUG
  #ifndef SYSTEM_FRUGAL_LOOP_REPORT_MS
    #define SYSTEM_FRUGAL_LOOP_REPORT_MS 10000
  #endif
/* Every SYSTEM_FRUGAL_LOOP_REPORT_MS: the longest loop() pass in that time, and the slowest single
 * module call - everything else on the main task, ESP-NOW answers included, waits that long.
 * Excludes the delay(10) at the end of each pass.
 */
static void loopReport(const unsigned long passMs) {
  static unsigned long longestMs = 0;
  static unsigned long passes = 0;
  static unsigned long reportAt = 0;
  passes++;
  if (passMs > longestMs) { longestMs = passMs; }
  if (millisReached(reportAt)) {
    Serial.print(F("loop: longest pass ")); Serial.print(longestMs); Serial.print(F("ms of "));
    Serial.print(passes); Serial.print(F(" passes, slowest call "));
    if (System_Group::slowestFn) {
      Serial.print(System_Group::slowestGroup); Serial.print(F("/")); Serial.print(System_Group::slowestMember);
      Serial.print(F(" ")); Serial.print(System_Group::slowestFn); Serial.print(F("() "));
      Serial.print(System_Group::slowestMs); Serial.println(F("ms"));
    } else {
      Serial.println(F("none"));
    }
    longestMs = 0;
    passes = 0;
    System_Group::slowestMs = 0;
    System_Group::slowestFn = nullptr;
    reportAt = millis() + SYSTEM_FRUGAL_LOOP_REPORT_MS;
  }
}
#endif

void System_Frugal::loop() {
  //Serial.print(F("⏳1"));
  #ifdef SYSTEM_FRUGAL_LOOP_DEBUG
    const unsigned long passStart = millis();
  #endif
  // Held for the whole pass so an external sleep (LoRaMesher) cannot freeze it part way - see
  // "External sleep" in power.cpp. Keep the delay() below OUTSIDE it: that is the only time an
  // external sleeper can get in, and without it every request would be refused.
  powercontroller->lockLoop();
  if (timeForPeriodic) { // Note it is true at first time thru this loop
    //heap_print(F("loop periodic"));
    periodically();  // Do things run once per cycle
    infrequently();  // Do things that keep their own track of time
    timeForPeriodic = false;
    //heap_print(F("/loop periodic"));
  }
  System_Group::loop(); // Do things like MQTT which run frequently with their own clock
  if (powercontroller->maybeSleep()) { // Note this returns true if sleep, OR if period for POWER_MODE_LOOP
    timeForPeriodic = true; // reset after sleep (note deep sleep comes in at top again)
  }
  powercontroller->unlockLoop();
  #ifdef SYSTEM_FRUGAL_LOOP_DEBUG
    loopReport(millis() - passStart);
  #endif
  delay(10); // Slow down and let other things run
}
void System_Frugal::startSerial(uint32_t baud, uint16_t serial_delay) {
  // Encapsulate setting up and starting serial
  #if defined(ANY_DEBUG) || defined(SYSTEM_SERIALCONFIG_WANT)
    Serial.begin(baud);
  #endif
  #ifdef ANY_DEBUG
    /*
    // Don't wait for serial - it will block if there is no USB connected. 
    while (!Serial) { 
      ; // wait for serial port to connect. Needed for Arduino Leonardo only
    }
    */
    if (!System_Power::wokeFromDeepSleep()) { // Nobody is watching a serial monitor on a deep-sleep wake
      delay(serial_delay); // If dont do this on D1 Mini and Arduino IDE then miss next debugging
    }
    Serial.println(F("FrugalIoT Starting"));
  #endif // ANY_DEBUG
}
#ifndef SERIAL_BAUD
  #define SERIAL_BAUD 460800
#endif
  
void System_Frugal::startSerial() {
  // At least on my mac, Arduino has problems at higher speeds like 460800
  #ifdef PLATFORMIO
    startSerial(SERIAL_BAUD, 5000);
  #else
    startSerial(115200, 5000);
  #endif
}

// Called by OTA but checking other modules
bool System_Frugal::canOTA() {
  /* Connected is enough - there is deliberately no extra wait here.
   *
   * There used to be "&& (millis() > (wifi->statusSince + 2000))", from before WIFI_STABILIZING
   * existed: OTA needed a moment after association that MQTT did not. The WiFi state machine now
   * waits those 2000ms itself, in WIFI_STABILIZING, before it moves on to WIFI_CONNECTED.
   *
   * Keeping both was worse than redundant, it was unsatisfiable. setStatus(WIFI_CONNECTED) sets
   * statusSince to the moment stabilizing ENDED, and setup_after_wifi() is called nine lines later
   * in the same pass through the state machine - so the test read millis() > millis() + 2000, which
   * is false on every node, every time. setup_after_wifi() latches after one call, so the boot-time
   * OTA check never ran at all.
   *
   * What kept OTA working anywhere was infrequently(), which needs the node STILL AWAKE two seconds
   * after connecting. A mains node always is. A deep sleeping one whose wake window has gone on
   * discovery and MQTT may never be, and then it never checks for an update again, however long its
   * timer has been expired - the timer itself is sleep-safe and was never the problem.
   */
  return wifi->connected();
}
bool System_Frugal::canMQTT() {
  return mqtt->connected();
}
