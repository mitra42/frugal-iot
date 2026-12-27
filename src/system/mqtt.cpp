/* MQTT client
* 
* Configuration
* Required: SYSTEM_MQTT_MS
* Optional: ESP8266 SYSTEM_MQTT_DEBUG 
* 
* Note definitions
* topicPath = full path /dev/project/node/sensor/leaf and usually String or String& or String*
* topicPrefix = /dev/project/node/ (note trailng slash)
* topicTwig (or Twig) is the components after the topicPrefix typically sensor/io and usually char*
* topicLeaf (or Leaf) is the last component e.g. "temperature" and usually char* (deprecated in favor of topicTwig) its "id" in any IO
* "topic" is ambiguous and therefore wrong ! 
*
* Incoming flow 
* messageReceived -> dispatch
*/

#include "_settings.h"
#ifdef ESP32
  #include "esp_task_wdt.h" // TODO-125
#endif

#include <MQTT.h>
#include "system/frugal.h" // for frugal_iot
#include "misc.h" // millisReached

// Enrolment talks HTTPS to the server, the same way OTA does - and reuses OTA's pinned root
// certificate, so there is one place that has to be right.
#ifdef ESP8266
  #include <ESP8266HTTPClient.h>
  #include <WiFiClientSecure.h>
#elif defined(ESP32)
  #include <HTTPClient.h>
  #include <WiFiClientSecure.h>
#endif

#include "system/rootca.h"

// The enrolment reply is {"username":"...","password":"..."} and nothing else, so it is read with
// indexOf rather than by adding a JSON parser to every image for this one request. Returns an empty
// String if the field is absent, which the caller treats as a failed enrolment.
static String jsonField(const String& json, const char* field) {
  String key = String("\"") + field + "\"";
  int k = json.indexOf(key);
  if (k < 0) return String();
  int colon = json.indexOf(':', k + key.length());
  if (colon < 0) return String();
  int open = json.indexOf('"', colon + 1);
  if (open < 0) return String();
  int close = json.indexOf('"', open + 1);
  if (close < 0) return String();
  return json.substring(open + 1, close);
}

/*
 * Where to enrol, when the node's frugal_iot/server setting is empty: a whole URL, not a path, set at
 * compile time as SYSTEM_OTA_SERVERPORTPATH is. Otherwise "<server>/enrol" - see frugal.h.
 *
 * It cannot be derived from the MQTT hostname, which is what the first version of this did. On
 * production the broker and the server happen to share a name and the server is HTTPS on 443, so
 * deriving it works by luck; anywhere else it does not. On a Pi the broker is
 * frugaliot.local:1883 and the server is frugaliot.local:8080 over plain HTTP, so a derived
 * "https://<broker host>/enrol" is wrong in the scheme AND the port.
 *
 * An http:// URL is honoured, which is what makes a local Pi testable. It sends the enrolment
 * secret in the clear - no worse than the rest of that link, where MQTT itself is plaintext on
 * 1883, but a deliberate step down from production and worth knowing you have taken it.
 */
#ifndef SYSTEM_MQTT_ENROL_URL
  #define SYSTEM_MQTT_ENROL_URL "https://frugaliot.naturalinnovation.org/enrol"
#endif

// How many consecutive "not authorised" answers before the stored credential is treated as dead.
// More than one, because a broker restarting can refuse a connection in passing; few enough that a
// node reset from the dashboard recovers in a minute or two rather than needing a visit.
#ifndef SYSTEM_MQTT_ENROL_RETRY_AFTER
  #define SYSTEM_MQTT_ENROL_RETRY_AFTER 5
#endif

#ifndef SYSTEM_MQTT_QUIET_MS
  // Hold off sleep until nothing has arrived for this long - see System_MQTT::okToSleep()
  #define SYSTEM_MQTT_QUIET_MS 2000
#endif
#ifndef SYSTEM_MQTT_BACKOFF
  #define SYSTEM_MQTT_BACKOFF 5000 // Reasonable backoff on MQTT conncetion failure - 5 seconds (was 10ms ! )
#endif
#ifndef SYSTEM_MQTT_ENROL_RETRY_MS
  // How long between enrolment attempts. Half an hour: a node waiting to be approved on the
  // dashboard has to keep asking, because being approved is the only way it can come back, but it
  // may be waiting for days and there is nothing to be gained by asking often.
  #define SYSTEM_MQTT_ENROL_RETRY_MS 1800000
#endif
// mqtt client -> System_MQTT callback
// Note intentionally outside class, passed as callback to Mqtt client
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS), called back from client.loop()
void MqttMessageReceived(String &topicPath, String &payload) { // cant be constant as dispatch isnt
  frugal_iot.mqtt->messageReceived(topicPath, payload);
}

// Run every 10ms TODO-25 and TODO-23 this should be MUCH longer ideally
System_MQTT::System_MQTT(const char* hostname, const char* username, const char* password) 
: System_Base("mqtt", "MQTT"), 
  hostname(hostname), // Declared first now it is public - see mqtt.h
  defaultHostname(hostname),
  client(1024,128),
  ms(10),
  nextLoopTime(0), 
  password(password),
  username(username)
{
  uplink = new System_Uplink_MQTT(this);
}

bool System_Uplink_MQTT::connected() { return mqtt->connected(); }
// False if it failed to send, true if it was sent or is unsendable (too big) - see System_MQTT::send
bool System_Uplink_MQTT::publish(const String& topicPath, const String& payload, const bool retain, const int qos) {
  return mqtt->send(topicPath, payload, retain, qos);
}
bool System_Uplink_MQTT::subscribe(const String& topicPath) { return mqtt->subscribe(topicPath); }
uint8_t System_Uplink_MQTT::hops() {
  const unsigned int h = 1 + (unsigned int)mqtt->routeHops();
  return (h < 255) ? h : 255;
}
String System_Uplink_MQTT::parent() {
  const String name = mqtt->routeName();
  return name.length() ? name : mqtt->hostname;
}

#ifdef SYSTEM_MQTT_TASK
  #define LOCK_ROUTE std::lock_guard<std::mutex> routeGuard(routeLock)
#else
  #define LOCK_ROUTE
#endif
String System_MQTT::routeTopicPath() { return frugal_iot.org + "/" + frugal_iot.project + "/route"; }
String System_MQTT::routeName() { LOCK_ROUTE; return brokerRouteName; }
uint8_t System_MQTT::routeHops() { LOCK_ROUTE; return brokerRouteName.length() ? brokerRouteHops : 0; }
// MQTT TASK. Cost is not used: a bridge's state does not move nodes off the Pi (BRIDGE_NETWORK_PLAN.md B-8)
void System_MQTT::setRoute(const String& payload) {
  const int sp1 = payload.indexOf(' ');
  const int sp2 = (sp1 > 0) ? payload.indexOf(' ', sp1 + 1) : -1;
  const long h = (sp2 > 0) ? payload.substring(sp1 + 1, sp2).toInt() : 0;
  LOCK_ROUTE;
  brokerRouteName = (sp2 > 0) ? payload.substring(sp2 + 1) : String(); // An empty payload clears it
  brokerRouteName.trim();
  brokerRouteHops = ((h >= 0) && (h < 255)) ? (uint8_t)h : 255;
}

#ifdef SYSTEM_MQTT_TASK
// The way System_Messages sends up on ESP32: a copy to the MQTT task, confirmed when the broker has it
System_Send System_Uplink_MQTT::send(System_Message& m, uint32_t& id) {
  System_Send result = SEND_NOT_NOW;
  if (mqtt->connected() && room()) {
    id = ++lastId;
    if (mqtt->queueJob(id, m)) {
      result = SEND_IN_FLIGHT;
    }
  }
  return result;
}
uint8_t System_Uplink_MQTT::room() {
  const uint8_t out = mqtt->outstanding;
  return (out < SYSTEM_MQTT_INFLIGHT) ? (SYSTEM_MQTT_INFLIGHT - out) : 0;
}

bool System_MQTT::queueJob(const uint32_t id, System_Message& m) {
  System_MQTT_Job* job = new System_MQTT_Job{id, m.isSubscription(), m.topicPath, m.payload, m.retain, m.qos};
  const bool queued = jobs && (xQueueSend(jobs, &job, 0) == pdTRUE);
  if (queued) {
    outstanding++;
  } else {
    delete job;
  }
  return queued;
}

// MQTT TASK: the task's body
static void mqttTask(void* arg) {
  System_MQTT* const mqtt = (System_MQTT*)arg;
  for (;;) {
    mqtt->taskLoop();
  }
}

// MQTT TASK only. A job if one is waiting (else wait up to SYSTEM_MQTT_MS for one), then what loop() used to do
void System_MQTT::taskLoop() {
  System_MQTT_Job* job = nullptr;
  if (xQueueReceive(jobs, &job, pdMS_TO_TICKS(SYSTEM_MQTT_MS)) == pdTRUE) {
    runJob(job);
  }
  applyRequests();
  service();
  isConnected = client.connected();
}

// MQTT TASK only
void System_MQTT::runJob(System_MQTT_Job* const job) {
  // send() returns true for a message too big to ever go, so it is confirmed and dropped
  const bool ok = job->subscription ? subscribe(job->topicPath) : send(job->topicPath, job->payload, job->retain, job->qos);
  outstanding--;
  frugal_iot.messages->confirmed(uplink, job->id, ok);
  delete job;
}

// MQTT TASK only - applies what dispatch() and prepare() asked for on the main task
void System_MQTT::applyRequests() {
  String host;
  bool changeHost = false;
  bool drop = false;
  {
    std::lock_guard<std::mutex> guard(requestLock);
    if (hostRequested) {
      host = requestedHost;
      changeHost = true;
      hostRequested = false;
    }
    drop = disconnectRequested;
    disconnectRequested = false;
  }
  if (changeHost) {
    connectHost = host;
    client.setHost(host.c_str());
    drop = true; // A new broker is a new session - connect() resubscribes
  }
  if (drop) {
    client.disconnect();
  }
}
#endif // SYSTEM_MQTT_TASK

void System_MQTT::setup() {
  readConfigFromFS(); // Reads config (hostname, and username/password if enrolled) into our dispatch
}

// Which credential to connect with. A stored one means this node has enrolled and has its own
// account; falling back to the compiled-in pair is what keeps a sketch using the older
// configure_mqtt(host, user, password) working, and is also the only thing available on a server
// too old to enrol.
const char* System_MQTT::mqttUsername() {
  return storedUsername.length() ? storedUsername.c_str() : username;
}
const char* System_MQTT::mqttPassword() {
  return storedPassword.length() ? storedPassword.c_str() : password;
}

/*
 * Ask the server for this node's own broker credential.
 *
 * Only if it has none: a credential in LittleFS survives a reboot, and re-enrolling would be
 * refused anyway unless the node proves it holds the current one. With one exception
 * (reenrolForRelay()): a build that can relay, holding a credential issued to one that could not -
 * a node given mDNS or ESP-NOW by OTA. The broker lets that credential publish only the node's own
 * topics, so everything it relays would be dropped, silently. So it enrols again, sending its
 * current password as the proof. The new password replaces the old on the broker before the reply
 * comes back, so a reply lost on the way leaves the node unable to connect or prove itself - it
 * then needs frugal-iot-resetnode. That is why this happens once, when the capability changes, and
 * not on every boot.
 *
 * Retried on a slow timer rather than once per boot, and called from loop() as well as at startup.
 * Three reasons, all of them nodes that could not otherwise come back: the server may simply have
 * been down when this node booted; a withdrawn enrolment secret is refused until an administrator
 * approves this node id on the dashboard, which may be hours later; and nobody can reach a node in
 * a field to restart it. Half an hour between attempts, and the server rate limits per organization
 * and per node id on top of that.
 *
 * The reply is two short strings, so it is read with indexOf rather than by adding a JSON parser to
 * every image for this one request.
 */
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS)
void System_MQTT::enrolIfNeeded() {
  if (!canEnrol()) return;                                 // sketch uses the three-argument form
  const bool reenrol = reenrolForRelay();
  if (enrolled() && !reenrol) return;                      // already has one
  if (!frugal_iot.wifi->connected()) return;               // needs the network
  // Not once per boot: see nextEnrolTime in the header for why that stranded nodes. millisReached,
  // because a node waiting to be approved is exactly the one still waiting when millis() wraps.
  if (nextEnrolTime && !millisReached(nextEnrolTime)) return;
  nextEnrolTime = millis() + SYSTEM_MQTT_ENROL_RETRY_MS;

  const String url = frugal_iot.serverUrl("/enrol", SYSTEM_MQTT_ENROL_URL);
  const bool plainHttp = url.startsWith("http://");

  // One client or the other, chosen by the URL. Declared together rather than in branches because
  // HTTPClient::begin keeps a reference to whichever it is given, so it has to outlive the request.
  WiFiClient plain;
  WiFiClientSecure secure;
  if (!plainHttp) {
    #ifdef ESP32
      secure.setCACert(rootCAForServer());
    #elif defined(ESP8266)
      // Unverified, as OTA is on this chip - see SEC-10, accepted: few or no ESP8266s going
      // forward, and setting a trust anchor here has been observed to crash the ESP8266 TLS stack.
      secure.setInsecure();
    #endif
    secure.setTimeout(20000);
  } else {
    plain.setTimeout(20000);
  }
  // Not "net" - that is the member this class holds for the MQTT connection itself, and shadowing
  // it here would compile while meaning something else entirely.
  WiFiClient& httpNet = plainHttp ? plain : (WiFiClient&)secure;

  String body = String(F("{\"org\":\"")) + frugal_iot.org
              + F("\",\"project\":\"") + frugal_iot.project
              + F("\",\"nodeid\":\"") + frugal_iot.nodeid
              + F("\",\"enrolment_secret\":\"") + enrolSecret()
              // Enrolling again - see reenrolForRelay(). The server issues a new credential to a node
              // already enrolled only if it proves it holds the current one.
              + (reenrol ? (String(F("\",\"current_password\":\"")) + storedPassword) : String())
              #ifdef SYSTEM_MQTT_CAN_RELAY
                // Declared by the BUILD, not by whether it happens to be acting as a gateway: any
                // node that sees WiFi can promote itself at runtime, so the broader publish a
                // gateway needs is granted by capability instead. See SECURITY-REVIEW.md S7.
                // The server calls it "lora", but it means "may relay": an ESP-NOW relay or an mDNS
                // peer publishes the nodes below it under its own account just as a LoRa gateway does
                // ("Enrolment for relays" in docs/MESSAGE_ROUTING.md - to revisit with signing).
                + F("\",\"lora\":true}")
              #else
                + F("\",\"lora\":false}")
              #endif
              ;

  HTTPClient http;
  // The identity as well as the URL. Without it the one line serial prints cannot distinguish the
  // two mistakes that look identical on the server - asking the right server as the wrong
  // organization, and asking the wrong server - and the node id is otherwise only discoverable by
  // being here with a cable.
  Serial.print(F("Enrolling at ")); Serial.print(url);
  Serial.print(F(" as ")); Serial.print(frugal_iot.org); Serial.print('/');
  Serial.print(frugal_iot.project); Serial.print('/'); Serial.println(frugal_iot.nodeid);
  enrolTlsErr = 0;
  enrolMessage[0] = '\0';
  if (!http.begin(httpNet, url)) {
    Serial.println(F("Enrol: could not start the request"));
    // -1, as a refused connection would be - captiveStatus() calls it unreachable. A literal, as the
    // name differs: ESP32 has only _REFUSED, ESP8266 deprecates it in favour of _FAILED.
    enrolCode = -1;
    return;
  }
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  String reply = (code > 0) ? http.getString() : String();
  http.end();
  enrolCode = code;
  if (code > 0 && code != 200) {
    // The server's {"error":..,"message":..} - the message is what tells two 403s apart
    strncpy(enrolMessage, jsonField(reply, "message").c_str(), sizeof(enrolMessage) - 1);
    enrolMessage[sizeof(enrolMessage) - 1] = '\0';
  }

  if (code != 200) {
    // 409 means the server already has this node and wants proof we cannot give - which happens
    // when the filesystem has been erased. Say what to do about it rather than only the number.
    Serial.print(F("Enrol failed, HTTP ")); Serial.println(code);
    if (code < 0) {
      /*
       * A negative code is HTTPClient's own, not the server's: nothing was sent, so nothing will
       * appear in the server's log or on its dashboard. Worth saying outright, because the obvious
       * next move is to go and look there, and looking there proves nothing either way.
       *
       * -1 covers DNS, a refused connection, and every way a TLS handshake can fail, which are
       * quite different problems wearing one number. So ASK, rather than guess: on ESP32
       * WiFiClientSecure keeps the underlying mbedTLS error, and that names which one it was.
       * Free heap too, since a handshake wants tens of kilobytes and a node that has just woken
       * from deep sleep with its sensors up may not have them.
       */
      Serial.println(F("  Nothing reached the server - do not look for this attempt in its log"));
      /*
       * Largest block as well as the total. A handshake allocates two 16KB record buffers
       * (CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN, with no asymmetric setting) plus the peer chain, and
       * it needs them CONTIGUOUS - so a node with plenty of free heap in small pieces fails exactly
       * like one with none. And an allocation that fails inside the chain walk is reported as
       * verification failure, not as a memory error, so -9984 does not by itself mean the
       * certificate is at fault.
       */
      Serial.print(F("  free heap: ")); Serial.print(ESP.getFreeHeap());
      #ifdef ESP32
        Serial.print(F(", largest block: ")); Serial.print(ESP.getMaxAllocHeap());
        /*
         * PSRAM too, because on a board that has it this failure should be impossible: the
         * framework is built with CONFIG_SPIRAM_USE_MALLOC and MALLOC_ALWAYSINTERNAL=4096, so the
         * two 16KB record buffers would be served from PSRAM and never touch the internal heap.
         * Nought here on a board that is supposed to have some means PSRAM did not initialise,
         * which is a different problem from the node being short of memory - and the numbers above
         * look identical in both cases.
         */
        Serial.print(F(", psram: ")); Serial.println(ESP.getPsramSize());
      #else
        Serial.print(F(", largest block: ")); Serial.println(ESP.getMaxFreeBlockSize());
      #endif
      #ifdef ESP32
        if (!plainHttp) {
          char err[128] = "";
          int tlsErr = secure.lastError(err, sizeof(err));
          enrolTlsErr = tlsErr;
          if (tlsErr) {
            Serial.print(F("  TLS error ")); Serial.print(tlsErr);
            Serial.print(F(": ")); Serial.println(err);
          } else {
            // Nothing from mbedTLS means the failure was before the handshake - name resolution or
            // the TCP connection itself.
            Serial.println(F("  no TLS error recorded - so DNS or the TCP connection, not the certificate"));
          }
        }
      #endif
    } else if (code == 409) {
      Serial.print(F("  This node is already enrolled. On the server run: frugal-iot-resetnode "));
      Serial.print(frugal_iot.org); Serial.print(F(" ")); Serial.print(frugal_iot.project);
      Serial.print(F(" ")); Serial.println(frugal_iot.nodeid);
    } else if (code == 403) {
      Serial.println(F("  The enrolment secret was refused - check configure_mqtt_enrolled()"));
    } else if (code > 0) {
      Serial.print(F("  ")); Serial.println(reply);
    }
    return;
  }

  String u = jsonField(reply, "username");
  String pw = jsonField(reply, "password");
  if (!u.length() || !pw.length()) {
    Serial.println(F("Enrol: the reply had no credential in it"));
    strcpy(enrolMessage, "the reply had no credential in it");
    return;
  }
  storedUsername = u;
  storedPassword = pw;
  // Written with no echo, ever. Everything else here echoes a change back to the broker so the UX
  // can see it; a credential echoed to a retained topic would be published to the broker and would
  // outlive the mistake, and clearing it needs frugal-iot-clearretained.
  writeConfigToFS("username", u);
  writeConfigToFS("password", pw);
  #ifdef SYSTEM_MQTT_CAN_RELAY
    enrolledRelay = true;
    writeConfigToFS("relay", "1");
  #else
    enrolledRelay = false;
    writeConfigToFS("relay", "0");
  #endif
  Serial.print(reenrol ? F("Enrolled again, as a relay, as ") : F("Enrolled as ")); Serial.println(u);
}

// Setup MQTT, connect and subscribe - note if WiFi is connected, this will block till MQTT times out 
/* hostname is what dispatch() handles and keeps. The rest is only in the full form: it is not
 * settings but state, and state is what you want when the question is "why is nothing arriving".
 * This is the shape for the other system modules - add a line here when debugging something.
 */
void System_MQTT::statusLines(Print* out, bool full) {
  System_Base::statusLines(out, full);
  statusLine(out, "hostname", hostname);
  if (full) {
    statusLine(out, "connected", String(connected() ? 1 : 0));
    statusLine(out, "route", routeName().length() ? (routeName() + " hops " + String(routeHops())) : String(F("none")));
    #ifdef SYSTEM_MQTT_TASK
      statusLine(out, "inflight", String((int)outstanding)); // Handed to the MQTT task, not yet confirmed
    #endif
  }
}

void System_MQTT::setup_after_wifi() {
  // Before client.begin() takes the broker, which Auto may change. Only before a first enrolment - LOCAL_OTA_PLAN.md O-3
  if (canEnrol() && !enrolled() && !frugal_iot.server.length()) { frugal_iot.autoServer(); }
  #ifndef SYSTEM_MQTT_TASK // On ESP32 the task enrols, from service(), before its first connect
    // Before the first connection: without a credential there is nothing to connect with.
    enrolIfNeeded();
  #endif
  // Note: Local domain names (e.g. "Computer.local" on OSX) are not supported
  // by Arduino. You need to set the IP address directly.
  client.begin(hostname.c_str(), net);
  clientBegun = true;
  /* A clean session only after a real reset - a new firmware may subscribe to different things,
   * and the broker would otherwise keep the old subscriptions. After a deep-sleep wake keep the
   * session, so the broker hands over the QoS 1 messages it held while we slept -
   * set/ commands from the dashboard or another node. If the broker has no session anyway (expired,
   * or restarted without persistence) connect() sees sessionPresent() false and resubscribes; and
   * every boot queues its subscriptions in setup() regardless, which also brings each retained value.
   */
  client.setCleanSession(!System_Power::wokeFromDeepSleep());
  // client.setClockSource(XXX); // TODO-23 See https://github.com/256dpi/arduino-mqtt will need for power management
  client.onMessage(MqttMessageReceived);  // Called back from client.loop - this is a naked function that just calls into the instance
  #ifdef SYSTEM_MQTT_TIMEOUT_MS
    client.setTimeout(SYSTEM_MQTT_TIMEOUT_MS); // See mqtt.h
  #endif
  #ifdef SYSTEM_MQTT_TASK
    // From here on only the task touches the client. Same priority as loop(); unpinned
    connectHost = hostname;
    jobs = xQueueCreate(SYSTEM_MQTT_INFLIGHT, sizeof(System_MQTT_Job*));
    xTaskCreate(mqttTask, "mqtt", SYSTEM_MQTT_TASK_STACK, this, 1, &task);
  #else
    connect(); // Note if WiFi is connected, this will block till MQTT times out
  #endif
}
/* The portal's line under the WiFi one, shown only while WiFi is up - without it there is nothing to
 * say. Mostly for the failure that is otherwise invisible without a serial cable: enrolment being
 * refused, where the node sits on WiFi doing nothing and the server's log is the only other clue.
 * English only, like /status - it quotes HTTP codes and the server's own messages, which are not
 * translated either. Runs on the AsyncTCP task, hence only reading members loop() keeps current.
 */
void System_MQTT::captiveStatus(Print* out) {
  out->print(F("<p class=i>MQTT: "));
  out->print(html_entities(hostname));
  if (connected()) {
    out->print(F(" &#x2714;"));
  } else if (enrolmentSecret && !storedUsername.length()) {
    // No credential yet, so the connection cannot be the problem - enrolment is
    out->print(F("<br>Not enrolled: "));
    if (enrolCode == 0) {
      out->print(F("enrolling&hellip;"));
    } else if (enrolCode < 0) {
      out->print(F("could not reach "));
      out->print(html_entities(frugal_iot.serverUrl("/enrol", SYSTEM_MQTT_ENROL_URL)));
      if (enrolTlsErr) {
        out->print(F(" (TLS error ")); out->print(enrolTlsErr); out->print(F(")"));
      } else {
        out->print(F(" (error ")); out->print(enrolCode); out->print(F(")"));
      }
    } else if (enrolCode == 409) {
      out->print(F("server already has this node - enable "));
      out->print(html_entities(frugal_iot.nodeid));
      out->print(F(" in the node list on the project's settings page"));
    } else {
      out->print(F("HTTP ")); out->print(enrolCode);
      if (enrolMessage[0]) { out->print(F(" - ")); out->print(html_entities(String(enrolMessage))); }
    }
    if (enrolCode != 0) {
      if (millisReached(nextEnrolTime)) { // Due, but loop() has not got to it yet
        out->print(F("<br>Trying again shortly"));
      } else {
        out->print(F("<br>Next attempt in ")); out->print(((nextEnrolTime - millis()) / 60000) + 1); out->print(F(" min"));
      }
    }
  } else if (connectError == 0) {
    out->print(F(" &hellip;"));
  } else if ((connectReturnCode == 5) || (connectError == -10)) {
    out->print(F("<br>Login refused by the broker"));
    if (enrolmentSecret) { out->print(F(" - will enrol again after a few more refusals")); }
  } else if (connectError == -3) {
    out->print(F("<br>Cannot reach the broker"));
  } else {
    out->print(F("<br>Cannot connect, error ")); out->print(connectError);
    out->print(F("/")); out->print(connectReturnCode);
  }
  out->print(F("</p>"));
}

void System_MQTT::loop() {
  #ifdef SYSTEM_MQTT_TASK
    // The task connected afresh: the rest of the node reacts here, on the main task
    if (freshConnection) {
      freshConnection = false;
      frugal_iot.setup_after_mqtt(); // Main thing is to set LoRaMesher gateway
    }
  #else
    service();
  #endif
}
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS)
void System_MQTT::service() {
  if (millisReached(nextLoopTime)) {
    // A node with no credential asks again from here, not only at boot: WiFi can be up while the
    // server is down, an administrator may approve it hours later, and nobody can reach it to
    // restart it. enrolIfNeeded returns at once unless it is both needed and due.
    enrolIfNeeded();
    // Automatically reconnect
    if (connect()) { ; // If Wifi is connected, this is blocking till timeout
      if (!client.loop()) {
        #ifdef SYSTEM_MQTT_DEBUG
          // https://github.com/256dpi/lwmqtt/blob/master/include/lwmqtt.h#L15
          // TODO-125 unclear which error this reports  it might client.returnCode()
          Serial.print(F("MQTT client loop failed ")); Serial.println(client.lastError()); // lwmqtt_err
        #endif // SYSTEM_MQTT_DEBUG
      }; // Do this at end of loop so some time before checks if connected
      nextLoopTime = millis() + SYSTEM_MQTT_MS; // Not sleepSafeSecs as this is frequent
    } else {
      nextLoopTime = (millis() + SYSTEM_MQTT_BACKOFF);
    }
  }
}
// ========== HELPERS ======================
bool System_MQTT::connected() {
  #ifdef SYSTEM_MQTT_TASK
    return isConnected; // Any task. The client itself is the MQTT task's alone
  #else
    return client.connected();
  #endif
}
/* Connect to MQTT broker and - if necessary - resubscribe to all topics */
// Note this is blocking if not connected, and Wifi is connected // TODO-153 flag in callers.
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS)
bool System_MQTT::connect() {
  if (!frugal_iot.wifi->connected()) {
    //Serial.print(F("MQTT waiting for WiFi"));
    return false; // State machine should be reconnecting
  }
  if (!client.connected()) {
    // TODO-153 make this non blocking
    /* Not connected */
    #ifdef SYSTEM_MQTT_TASK
      Serial.print(F("MQTT: connecting: to ")); Serial.println(connectHost); // hostname is the main task's
    #else
      Serial.print(F("MQTT: connecting: to ")); Serial.println(hostname);
    #endif
    // The call to client.connect is blocking 
    // Theoretically "skip=true" should be good, dont close if connected, but leads to error code=6
    if (!client.connect(frugal_iot.nodeid.c_str(), mqttUsername(), mqttPassword())) {
      /* Still not connected */
      // No F() here. F() yields a __FlashStringHelper* on BOTH cores, but only ESP32's Print has
      // a printf() overload taking one - ESP8266 has printf(const char*) and printf_P(PGM_P)
      // only, so F() there is a compile error. printf_P is not portable either (ESP32 has no
      // such method), so a plain literal is the only form that works on both.
      // Serial.print(F(...))/println(F(...)) ARE fine everywhere - both cores have those.
      Serial.printf("MQTT: Connect Fail %d %d\n", client.lastError(), client.returnCode());
      connectError = client.lastError();
      connectReturnCode = client.returnCode();
      /* https://github.com/256dpi/lwmqtt/blob/master/include/lwmqtt.h */
      // -3 is LWMQTT_NETWORK_FAILED_CONNECT -10 is userid/password fail
      // 6 is LWMQTT_UNKNOWN_RETURN_CODE 
      // https://github.com/256dpi/lwmqtt/blob/master/include/lwmqtt.h#L116
      // Return code 5 is "not authorized" in MQTT 3.1.1, and lastError -10 is the library's own
      // way of saying the same thing. Only those count: a network failure is not the broker
      // telling us our credential is wrong, and discarding a good credential because the WiFi
      // dropped would be worse than the problem being solved.
      if ((client.returnCode() == 5) || (client.lastError() == -10)) {
        noteAuthFailure();
      }
      return false;
    } else { 
      /* Fresh connection */
      Serial.println(F("MQTT: Connected "));
      authFailures = 0;   // the credential works; earlier refusals were not about it
      connectError = 0;
      connectReturnCode = 0;
      lastSendOk = true;  // A new connection deserves a chance to deliver the queue
      lastInboundMs = millis(); // and the broker a chance to send what it holds for us
      if (!client.sessionPresent()) {
        subscriptionsDone = false; // No session so will need to redo subscriptions 
        setRoute(String());        // Perhaps a different broker - its route, if any, comes with the subscription
      } else {
        Serial.println(F("MQTT: Session present "));
      }
      // Straight to the client, not through System_Messages, so it never goes up another uplink to
      // someone else's broker. Every connection, as a retained value comes only with a subscribe and
      // a deep-sleep wake has kept the session but lost what it was told.
      subscribe(routeTopicPath());
      #ifdef SYSTEM_MQTT_TASK
        freshConnection = true; // loop() calls setup_after_mqtt() on the main task
      #else
        frugal_iot.setup_after_mqtt(); // Main thing is to set LoRaMesher gateway
      #endif
    }
  }
  /* Have a connection - new or old */
  if (!subscriptionsDone) { // Client has reported non-existence of a session
    /* State connected but broker doesnt know subscriptions */
    #ifdef SYSTEM_MQTT_TASK
      // Back on the outgoing queue, to come here as jobs: subscribing from this task under the lists'
      // lock would hold loop() up for the whole round trip of every one
      frugal_iot.messages->reQueueSubscriptions();
      subscriptionsDone = true;
    #else
      if (frugal_iot.messages->reSubscribeAll()) {  //TODO-189 check redoing LoRa subscriptions
        subscriptionsDone = true;
      } else {
        return false; // Something failed - probably connection dropped.
      }
    #endif
  }
  /* Connected and Subscriptions done */
  client.setCleanSession(false);  // Next time use the session created
  return true;
}
/*
 * The broker has refused our credential. If it keeps doing so, throw it away and enrol again.
 *
 * This is what makes "reset this node" work from the dashboard for a node that is alive and well:
 * the server forgets it and deletes its broker account, the node's next few connections are
 * refused, and it then asks for a new credential. Without this a reset would strand exactly the
 * nodes that were working - they hold a credential, so they would never enrol - and someone would
 * have to go and erase the flash by hand.
 *
 * Only reached on an authorisation refusal, never on a network failure.
 */
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS)
void System_MQTT::noteAuthFailure() {
  if (!canEnrol()) return;                 // nothing to enrol with; the credential is all we have
  if (++authFailures < SYSTEM_MQTT_ENROL_RETRY_AFTER) return;
  // No "already has nothing stored, so give up" here, deliberately. That guard stranded exactly
  // the node this is for: one that has just discarded a refused credential holds nothing, and
  // would then never ask to enrol again until it was rebooted.
  if (!storedUsername.length()) {
    authFailures = 0;
    enrolIfNeeded();                       // nothing to discard; just ask again when due
    return;
  }
  Serial.print(F("MQTT: credential refused ")); Serial.print(authFailures);
  Serial.println(F(" times - discarding it and enrolling again"));
  forgetCredential();
  authFailures = 0;
  nextEnrolTime = 0;                       // ask now rather than waiting for the next window
  enrolIfNeeded();
}
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS)
void System_MQTT::forgetCredential() {
  storedUsername = String();
  storedPassword = String();
  frugal_iot.fs_LittleFS->spurt(frugal_iot.fs_LittleFS->configPath(id, "username"), String());
  frugal_iot.fs_LittleFS->spurt(frugal_iot.fs_LittleFS->configPath(id, "password"), String());
}

void System_MQTT::setHostname(const String& h) {
  /* The client keeps its own copy, taken by client.begin(), so changing ours alone did nothing
   * until a reboot - while the "connecting to" message already showed the new name. Hand it over
   * and drop the connection, so the next connect() goes to the new broker; that is a new session
   * there, so connect() resubscribes. Before begin() - reading it from LittleFS at startup -
   * begin() picks it up itself.
   */
  if (clientBegun && !(h == hostname)) {
    #ifdef SYSTEM_MQTT_TASK
      std::lock_guard<std::mutex> guard(requestLock); // The task applies it - applyRequests()
      requestedHost = h;
      hostRequested = true;
    #else
      client.setHost(h.c_str());
      client.disconnect();
    #endif
  }
  hostname = h;
  writeConfigToFS("hostname", h);
}
// This is for MQTT messages addressed at the mqtt module e.g. dev/org/node/set/mqtt/hostname
void System_MQTT::dispatch(System_Message &msg) {
  // TODO-206 no need to resend, but *do* need to test changing via SPIFFS
  if (msg.isSet() && (msg.module() == id)) {
    if (msg.leaf() == "hostname") {
      setHostname(msg.payload);
      // Could echo here but dont need to
    } else if (msg.leaf() == "enrol_secret") {
      // Never echoed, like the credential below: a retained echo would publish it to the broker.
      // And only from disk or the cable - a secret sent through the broker would be on the broker.
      if (msg.isFromFS() || msg.isFromSerial()) {
        storedEnrolSecret = msg.payload;
        if (!msg.isFromFS()) { writeConfigToFS(msg.leaf(), msg.payload); }
        nextEnrolTime = 0; // a new secret is worth trying now rather than at the next window
      }
    } else if (msg.leaf() == "username" || msg.leaf() == "password") {
      // This node's own broker credential, normally arriving from LittleFS at startup via
      // readConfigFromFS. Deliberately NOT echoed and not written back: an echo would publish the
      // credential to the broker as a retained message, where it would outlive the mistake.
      //
      // It is also reachable over MQTT, mDNS or LoRa, like any other "set" - so somebody who can
      // already publish to this node's set/ topics could point it at a credential of their choosing.
      // That is no worse than what they could already do (they can drive its actuators directly),
      // and the same is true of set/mqtt/hostname above.
      if (msg.leaf() == "username") { storedUsername = msg.payload; } else { storedPassword = msg.payload; }
      msg.maybeWriteToFS();   // writes unless it came FROM the filesystem; never echoes
    } else if (msg.leaf() == "relay") {
      // Which kind of build the stored credential was issued to - see enrolledRelay in mqtt.h
      enrolledRelay = (msg.payload == "1");
      msg.maybeWriteToFS();
    } else {
      System_Base::dispatch(msg);
    }
  }
}
void System_MQTT::prepare() {
  //Note this is intentionally not called
  #ifdef SYSTEM_MQTT_TASK
    std::lock_guard<std::mutex> guard(requestLock);
    disconnectRequested = true;
  #else
    frugal_iot.mqtt->client.disconnect();
  #endif
}
void System_MQTT::recover() {
  #ifndef SYSTEM_MQTT_TASK // The task reconnects by itself, from service()
    connect(); // TODO-23 Note this is blocking if WiFi is connected, which it typically won't be.
  #endif
}
/* Not while traffic with the broker is still flowing - only matters if the sleep takes the network
 * or the CPU away. Two directions:
 *  - Outgoing: messages still queued would wait out the sleep, or with Power_Deep be lost.
 *  - Incoming: the broker sends retained messages, and any it held while we slept, when we
 *    (re)subscribe - but MQTT has no marker for "that was all of them", and they arrive whenever
 *    the client next reads the socket: during a subscribe, during a QoS 1 publish, or in loop().
 *    So wait until nothing has arrived for SYSTEM_MQTT_QUIET_MS since the last message, subscribe
 *    or connection.
 *
 * Only while the link is actually working: connected AND the last send got through. A node that
 * cannot connect (bad credentials, broker down) is not connected; one whose connection has gone bad
 * underneath it - client.connected() can be true on a dead socket - fails its sends. Either way
 * waiting would not help, and the queue survives a light sleep, or LoRaMesher carries it.
 */
bool System_MQTT::okToSleep(const unsigned long ms, const uint16_t how) {
  bool ok = true;
  if ((how & (PauseWiFiBit | PauseMQTTBit | LightSleepBit | DeepSleepBit)) && connected() && lastSendOk) {
    const bool sending = (frugal_iot.messages->outgoingCount() > 0);
    const bool receiving = ((millis() - lastInboundMs) < SYSTEM_MQTT_QUIET_MS);
    ok = !(sending || receiving);
  }
  return ok;
}

// UPSTREAM module -> queue -> (loRaMesher -> queue ) -> MQTT -> Broker

// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS). Hence the client's own connected(), not connected()
bool System_MQTT::subscribe(const String& topicPath) {
  if (client.connected()) {
      #ifdef SYSTEM_MQTT_DEBUG
        Serial.print(F("MQTT Subscribe ")); Serial.print(topicPath);
      #endif
    // Uses QOS=1 as usually incoming volume is low (except for controls), lets see if causes problem, symptom probably memory use at server or long list of incoming after sleep
    lastSendOk = client.subscribe(topicPath, 1);
    if (lastSendOk) { 
      lastInboundMs = millis(); // Its retained message, if any, is on its way
      #ifdef SYSTEM_MQTT_DEBUG
        Serial.println();
      #endif
      return true; 
    } else {
      // Note at this point we don't have a fallback if happen to subscribe when MQTT fails
      #ifdef SYSTEM_MQTT_DEBUG
        Serial.print(F(" Failed"));
        // https://github.com/256dpi/lwmqtt/blob/master/include/lwmqtt.h#L15
        Serial.println(client.lastError());
      #endif // SYSTEM_MQTT_DEBUG
      // Drop thru to return false
    }
  }
  return false;
}
// If retain is set, then the broker will keep a copy 
// TODO implement qos on broker in this library
// qos: 0 = send at most once; 1 = send at least once; 2 = send exactly once
// These are intentionally required parameters rather than defaulting so the coder thinks about the desired behavior
// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS)
bool System_MQTT::send(const String &topicPath, const String &payload, const bool retain, const int qos) {
  if (client.connected()) { // As subscribe()
    #ifdef SYSTEM_MQTT_DEBUG
      Serial.print(topicPath); Serial.print(F("=")); Serial.print(payload); 
      // Serial.print(F(" qos=")); Serial.print(qos);
    #endif
    if (client.publish(topicPath, payload, retain, qos)) {
      lastSendOk = true;
      #ifdef SYSTEM_MQTT_DEBUG
        Serial.println();
      #endif
      return true;
    } else {
      #ifdef SYSTEM_MQTT_DEBUG
        Serial.print(F("Failed to publish: ")); 
      #endif
      // https://github.com/256dpi/lwmqtt/blob/master/include/lwmqtt.h#L15
        
      switch (client.lastError()) {
        case -1:
          #ifdef SYSTEM_MQTT_DEBUG
            Serial.print(F(" MQTT Buffer too small, message length~")); Serial.println(topicPath.length() + payload.length());
          #endif
          return true; // It failed, but won't succeed later so delete
          //break;
        case -9:
          #ifdef SYSTEM_MQTT_DEBUG
            Serial.println(F(" Missing or Wrong packet"));
          #endif
          lastSendOk = false;
          break;
        default: 
          #ifdef SYSTEM_MQTT_DEBUG
            Serial.print(F(" err=")); Serial.println(client.lastError());
          #endif
          lastSendOk = false;
          ;
        }
      return false;
    };
  } else { 
    return false; // Not connected to MQTT so leave on queue
  }
}

// ========== DOWNSTREAM: Broker -> Mqtt -> (LoRaMesher) -> Modules


// MQTT TASK: runs in the MQTT task on ESP32 (from loop() on ESP8266 or with SYSTEM_MQTT_SYNCHRONOUS), via MqttMessageReceived
void System_MQTT::messageReceived(const String &topicPath, const String &payload) { // cant be constant as dispatch isnt
  #ifdef SYSTEM_MQTT_DEBUG
    Serial.print(F("MQTT incoming: ")); Serial.print(topicPath); Serial.print(F("=")); Serial.println(payload);
  #endif
  inReceived = true;
  lastInboundMs = millis();
  if (topicPath == routeTopicPath()) { // For the uplink, not the modules - see routeName()
    setRoute(payload);
    inReceived = false;
    return;
  }
  // Note: Do not use the client in the callback to publish, subscribe or
  // unsubscribe as it may cause deadlocks when other things arrive while
  // sending and receiving acknowledgments. Instead, change a global variable,
  // or push to a queue and handle it in the loop after calling `client.loop()`.
  frugal_iot.messages->queueIncoming(topicPath, payload, MsgFromMQTT);
  inReceived = false;
}




