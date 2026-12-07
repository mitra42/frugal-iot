// Deep Sleep issues: the session is lost and reconnected every wake - seconds, and a re-subscribe. Retained topics survive on the broker.
#ifndef SYSTEM_MQTT_H
#define SYSTEM_MQTT_H

// From MQTT.h copied here so rest of files dont need to include MQTT.h just to subscribe
//typedef void (*MQTTClientCallbackSimple)(String &, String &);
//typedef void (*InputReceivedCallback)(String &);


#include "_settings.h"

#ifndef SYSTEM_MQTT_MS
  #define SYSTEM_MQTT_MS (10) // Every 10 ms
#endif

#if ESP8266 // Note ESP8266 and ESP32 are defined for respective chips - unclear if anything like that for other Arduinos
  #include <ESP8266WiFi.h>  // for WiFiClient
#else
  #include <WiFi.h> // This will be platform dependent, will work on ESP32 but most likely want configurration for other chips/boards
#endif
#include <MQTT.h> // https://github.com/256dpi/arduino-mqtt
// If configred not to use WiFi (or in future BLE) then will just operate locally, sending MQTT between components on this node, but 
// not elsewhere.
// TODO-49 add support for BLE if it makes sense for MQTT
#include <Arduino.h>
#include "system/wifi.h"   // xWiFi
#include "system/discovery.h"
#include <forward_list>
#include "system/base.h"
#include "system/io.h"
#include "system/uplink.h"

class System_MQTT;

// The broker connection, as System_Messages sees it - see system/uplink.h
class System_Uplink_MQTT : public System_Uplink {
  public:
    System_Uplink_MQTT(System_MQTT* mqtt) : mqtt(mqtt) { }
    bool connected() override;
    bool publish(const String& topicPath, const String& payload, bool retain, int qos) override;
    bool subscribe(const String& topicPath) override;
    uint8_t cost() override { return SYSTEM_COST_MQTT; } // GSM, later, will be another MQTT uplink with its own cost
    const char* uplinkName() override { return "MQTT"; }
    String parent() override; // The broker's host name
  protected:
    System_MQTT* mqtt;
};

class System_MQTT : public System_Base {
  public:
    System_MQTT(const char* hostname, const char* username, const char* password);
    System_Uplink_MQTT* uplink; // Registered with System_Messages by System_Frugal::configure_mqtt
    void configure_enrolment(const char* secret) { enrolmentSecret = secret; }
    void setup_after_wifi();
    bool connected(); // Check if connected, dont change status
    void statusLines(Print* out, bool full) override;
    void prepare() override;
    void recover() override;
    bool okToSleep(unsigned long ms, uint16_t how) override;
    // Downstream
    void messageReceived(const String &topicPath, const String &payload); // Used in MqttMessageReceived callbacks 
        // Upstream
    bool subscribe(const String& topicPath);
    bool send(const String &topicPath, const String &payload, const bool retain, const int qos);
    void forgetCredential();         // the next connect falls back to the compiled-in pair, and enrols
    void captiveStatus(Print* out);  // one line for the portal: connected, or why not
    bool enrolled() { return storedUsername.length() && storedPassword.length(); }
    String hostname; // Public for System_Uplink_MQTT::parent()

  protected:
    /* Outcome of the last enrolment and connection attempts, so captiveStatus() can say why there
     * is no connection without a serial cable. Plain ints and a char buffer, not Strings: the portal
     * reads them from the AsyncTCP task while loop() writes them, and a String reassigned under a
     * reader frees the buffer it is reading - a garbled line is the worst this way round.
     */
    int enrolCode = 0;            // 0 = not tried this boot; else HTTP status, or HTTPClient's negative code
    int enrolTlsErr = 0;          // ESP32 mbedTLS error when enrolCode < 0, 0 if none recorded
    char enrolMessage[80] = "";   // the server's "message" from a refusal
    int connectError = 0;         // lwmqtt lastError() of the last failed connect, 0 after a success
    int connectReturnCode = 0;    // and the broker's CONNACK return code // TODO - some of the other methods should probably be protected
    MQTTClient client; //was using (512,128) as discover message was bouncing back, but no longer subscribing to "device" topic.
    WiFiClient net;
    // The credential this node was issued by the server, read from LittleFS at setup and written
    // there by enrol(). Empty until it has enrolled, in which case the compiled-in username and
    // password below are used instead - which is how a sketch using the older
    // configure_mqtt(host, user, password) form keeps working.
    String storedUsername;
    String storedPassword;
    // Set by configure_enrolment(). Grants exactly one thing: "create a node in this organization".
    // No read, no write, no broker access. See SECURITY-REVIEW.md section 6.
    // Set by configure_enrolment(). May be the empty string: that still means "this node enrols",
    // it just has nothing to present, which is a node an administrator can approve from the
    // dashboard. A null pointer means the sketch uses configure_mqtt(host, user, password) and does
    // not enrol at all.
    const char* enrolmentSecret = nullptr;
    // Set over serial or MQTT, kept in LittleFS, and preferred to the compiled-in one so a single image
    // can enrol into any org
    String storedEnrolSecret;
    bool canEnrol() { return enrolmentSecret || storedEnrolSecret.length(); }
    String enrolSecret() { return storedEnrolSecret.length() ? storedEnrolSecret : String(enrolmentSecret); }
    /*
     * When to ask again, rather than once per boot.
     *
     * Once per boot stranded exactly the node this exists for. A node whose secret has been
     * withdrawn, or that is waiting to be approved on the dashboard, gets one refusal and then
     * never asks again - and nobody can reach it to reboot it, which is why it is being approved
     * remotely in the first place. It also meant a server that was simply down when the node
     * booted cost that node its only attempt.
     *
     * Slow on purpose: a node that will never be approved asks twice an hour, and the server rate
     * limits per organization and per node id on top of that.
     */
    unsigned long nextEnrolTime = 0;
    // Consecutive refusals of the stored credential. The broker can legitimately forget a node -
    // an administrator resetting it from the dashboard, or dynsec state restored from an older
    // backup - and a node holding a credential would otherwise never enrol again, because it has
    // one. So a credential the broker keeps rejecting is discarded and a new one asked for.
    uint8_t authFailures = 0;
    bool inReceived = false;
    /* Did the last publish or subscribe to the broker get through? False after one failed, true
     * again after one succeeds or on a fresh connection. See okToSleep() - a broker connection that
     * cannot deliver must not keep the node awake.
     */
    bool lastSendOk = true;
    // millis() of the last sign of incoming traffic - a message, a subscribe, a fresh connection. See okToSleep()
    unsigned long lastInboundMs = 0;
    bool clientBegun = false; // client.begin() has run, so it holds its own copy of hostname - see dispatch()
    unsigned long ms;
    unsigned long nextLoopTime; // Not sleepSafeSecs as frequent.
    bool subscriptionsDone = false; // True when server has reported a session - so dont need to subscribe OR have resubscribed. Also true at start before did subscriptions.
    const char* password;
    const char* username;
    void setup() override;
    void captiveLines(AsyncResponseStream* response) override;
    void loop() override;
    bool connect(); // Connect to MQTT broker and - if necessary - resubscribe to all topics
    // Fetch this node's own broker credential from the server, over HTTPS, if it has none yet.
    // Does nothing if it already has one, or if no enrolment secret was configured.
    void enrolIfNeeded();
    void noteAuthFailure();          // called when the broker rejects our credential
    const char* mqttUsername();     // stored if enrolled, else the compiled-in one
    const char* mqttPassword();
    void dispatch(System_Message &msg) override;
};

#endif // SYSTEM_MQTT_H
