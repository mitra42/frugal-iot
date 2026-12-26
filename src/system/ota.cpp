/* OTA client
* 
* Please see https://github.com/mitra42/frugal-iot/blob/main/docs/ota.md and 
* and https://github.com/mitra42/frugal-iot/issues/37
*
* Configuration

* Required: SYSTEM_OTA_PREFIX short string for different apps e.g. sht
* Required: SYSTEM_OTA_SUFFIX short string for boards e.g. d1_mini
* Optional: SYSTEM_OTA_DEBUG SYSTEM_OTA_S SYSTEM_OTA_SERVERPORTPATH
* 
* OTA was a pain to implement - had to move server to https, then it wouldn't connect and most of the published 
* examples didn't work - thanks to Jonathan Semple for a working solution, now incorporated here. 
*/

#include "_settings.h"
#if defined(SYSTEM_OTA_PREFIX) && defined(SYSTEM_OTA_SUFFIX)

#include <Arduino.h>
#include "system/discovery.h"
#include "system/wifi.h"
#include "system/ota.h"
#include "system/frugal.h"
#include "actuator/ledbuiltin.h" // for correct LED_BUILTIN
#include "system/rootca.h"

// Note that OTA will fail (no space) on devices where the code is >50% of space - currently this includes SONOFFs
#ifdef ESP8266
  #include <ESP8266httpUpdate.h> // defines ESPhttpUpdate
  #include <ESP8266WiFi.h>  // for WiFiClient
  #define HTTPUPDATE ESPhttpUpdate
#elif defined(ESP32)
  #include <WiFi.h> // This will be platform dependent, will work on ESP32 but most likely want configurration for other chips/boards
  #include <HTTPClient.h> // espressif / Arduino-ESP32 library
  #include <HTTPUpdate.h> // espressif / Arduino-ESP32 library
  #include <WiFiClientSecure.h>
  #define HTTPUPDATE httpUpdate
  #define SYSTEM_OTA_USECERT
#else
    #error OTA only defined so far for ESP8266 and ESP32 
#endif

#include "system/frugal.h"

#ifndef SYSTEM_OTA_VERSION
  #define SYSTEM_OTA_VERSION "0.0.0" // We dont use versions, we are using MD5
#endif

#ifndef SYSTEM_OTA_SERVERPORTPATH
  #define SYSTEM_OTA_SERVERPORTPATH "https://frugaliot.naturalinnovation.org/ota_update/" // Note trailing slash
#endif

#ifdef SYSTEM_OTA_USECERT

  // The certificate now lives in system/rootca.cpp - see rootca.h for why.
#endif

System_OTA::System_OTA() 
: System_Base("ota", "OTA"), 
  timer_index(frugal_iot.powercontroller->timer_next()) 
{ }

System_OTA::~System_OTA() { }

void System_OTA::init(const String otaServerAddress, const String softwareVersion, const char* caCert) {
  _otaServerAddress = otaServerAddress;
  _softwareVersion = softwareVersion;
  _isOK = true;
  _retryCount = 3;
  #ifdef SYSTEM_OTA_USECERT
    _caCert = caCert;
  #endif
}

void otaStartCB() {
  frugal_iot.ota->_isOK = true;
  Serial.println(F("OTA start"));
}

void otaProgressCB(int done, int size) {
  Serial.print(F("OTA progress: Done ")); Serial.print(done); Serial.print(F(" of ")); Serial.println(size);
}

void otaEndCB() {
  Serial.println(F("OTA end"));
  frugal_iot.ota->_checked = true;
}

void otaErrorCB(int errorCode) {
  Serial.print(F("OTA error ")); Serial.println(errorCode);
  frugal_iot.ota->_isOK = false;
}

void System_OTA::checkForUpdate() {
  if (_otaServerAddress.length() == 0 || ! strchr(_otaServerAddress.c_str(), ':')) {
    Serial.println(F("OTA ServerUrl not set"));
    return;
  }
  // Set this if you want your OTA server to be able to return a redirect to force devices to collect the firmware from e.g. githubraw
  HTTPUPDATE.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS); 

  #ifdef LED_BUILTIN // A board is allowed to have no built-in LED - see actuator/ledbuiltin.h
    HTTPUPDATE.setLedPin(LED_BUILTIN, LOW); // Note that this is subject to usual issues with LED_BUILTIN being wrong on some boards (see actuator_ledbuiltin)
  #endif
  HTTPUPDATE.onStart(otaStartCB);
  HTTPUPDATE.onProgress(otaProgressCB);
  HTTPUPDATE.onEnd(otaEndCB);
  HTTPUPDATE.onError(otaErrorCB);

  // It is possible to send an additional "currentVersion" string that is sent as a header "x-ESP32-version"
  // but that doesn't seem to have any advantages over just using the MD5 that is sent anyway.
  // As it's there I might as well send the user-friendly sw version string such as 1.0.1
  // but the true key to the software is the MD5 hash, which is always sent

  // The URL's scheme chooses the client: production is https, a local box serving its own copy is
  // plain http (LOCAL_OTA_PLAN.md O-1 in frugal-iot-server). Each in its own scope, so the TLS
  // client is never built for an http fetch.
  t_httpUpdate_return ret;
  String tlsError;
  if (_otaServerAddress.startsWith("https:")) {
    WiFiClientSecure client; // Assumes system_wifi has already connected to access point - note this will not run if WiFi fails to connect and goes to portal mode
    #ifdef SYSTEM_OTA_USECERT
      #ifdef ESP32
        client.setCACert(_caCert);
      #elif defined(ESP8266)
        // TODO This crashed when tested but might actually be OK 
        client.setTrustAnchors(new X509List(_caCert));
      #endif
    #else
      client.setInsecure(); // ESP8266: certificate checking did not work there, and this was the accepted fix
    #endif
    client.setTimeout(20000);
    ret = HTTPUPDATE.update(client, _otaServerAddress, _softwareVersion);
    #ifdef ESP32
      if (ret == HTTP_UPDATE_FAILED) {
        char tls[128] = "";
        int tlsErr = client.lastError(tls, sizeof(tls));
        if (tlsErr) { tlsError = String(tlsErr) + ' ' + tls; }
      }
    #endif
  } else {
    WiFiClient client;
    client.setTimeout(20000);
    ret = HTTPUPDATE.update(client, _otaServerAddress, _softwareVersion);
  }

  switch (ret){
    case HTTP_UPDATE_FAILED: {
  	  Serial.print(F("OTA error =")); Serial.print(HTTPUPDATE.getLastError()); Serial.print(F(",")); Serial.println(HTTPUPDATE.getLastErrorString());
      /*
       * The same report enrolment makes, for the same reason - and OTA is the harder case of the
       * two. It runs AFTER MQTT has connected, so it meets a heap that enrolment has already
       * churned: two 16KB TLS record buffers taken and given back, with MQTT's socket landing in
       * the gap. A handshake needs those blocks CONTIGUOUS, so OTA can fail on fragmentation while
       * the total still looks ample - which is why the largest block is printed beside it.
       *
       * -1 here is "connection refused" from HTTPClient, meaning nothing was sent. Do not go
       * looking on the server for a request that was never made.
       */
      int err = HTTPUPDATE.getLastError();
      if (err < 0) {
        Serial.print(F("  free heap: ")); Serial.print(ESP.getFreeHeap());
        #ifdef ESP32
          Serial.print(F(", largest block: ")); Serial.print(ESP.getMaxAllocHeap());
          Serial.print(F(", psram: ")); Serial.print(ESP.getPsramSize());
          if (tlsError.length()) { Serial.print(F(", TLS ")); Serial.print(tlsError); }
        #else
          Serial.print(F(", largest block: ")); Serial.print(ESP.getMaxFreeBlockSize());
        #endif
        Serial.println();
      }
      _isOK = false;
      break;
    }
    
    case HTTP_UPDATE_NO_UPDATES:
	    Serial.println(F("OTA up to date"));
      _checked = true;
      _isOK = true;
      break;
    
    case HTTP_UPDATE_OK:
	    Serial.println(F("OTA end"));
      _checked = true;
      _isOK = true;
      break;
  }
  _retryCount -= 1;
}

const String System_OTA::getOTApath() {
    // Note there is no correlation between the path here, and where its stored on the server which also pays attention to dev/project/node
    return frugal_iot.serverUrl("/ota_update/", SYSTEM_OTA_SERVERPORTPATH) + frugal_iot.messages->topicPrefix + SYSTEM_OTA_PREFIX "_" SYSTEM_OTA_SUFFIX;
}

void System_OTA::setup_after_mqtt_setup() {
  // Nothing to read from disk so not calling readConfigFromFS 
  const String url = getOTApath(); // Needs topicPrefix setup in MQTT::setup
  // Note this must run after WiFi has connected  and ideally before MQTT or Discovery except it needs xDiscovery::topicPrefix
  Serial.print(F("OTA url=")); Serial.println(url);
  #ifdef SYSTEM_OTA_USECERT
    init(url, SYSTEM_OTA_VERSION, rootCAForServer());
  #else
    init(url, SYSTEM_OTA_VERSION, nullptr);
  #endif

  // Note - not doing here as WiFi won't be setup yet
  //checkForUpdate();
}

void System_OTA::maybe_ota() {
  #ifdef SYSTEM_OTA_PAUSE  // can define this in your platformio-local.ini to stop OTA overwriting your tests
    return;
  #endif
  if (frugal_iot.canOTA() && frugal_iot.powercontroller->timer_expired(timer_index)) {
    _otaServerAddress = getOTApath(); // frugal_iot/server may have changed since setup
    Serial.print(F("Check for OTA at ")); Serial.println(_otaServerAddress);
    checkForUpdate();
    frugal_iot.powercontroller->timer_set(timer_index, SYSTEM_OTA_S);
  }
}

void System_OTA::setup_after_wifi() {
  maybe_ota();
}

void System_OTA::infrequently() {
  maybe_ota();
}

void System_OTA::discover() {
  frugal_iot.messages->send(leaf2path("key"), String(SYSTEM_OTA_PREFIX "_" SYSTEM_OTA_SUFFIX ), MQTT_RETAIN, MQTT_QOS_ATLEAST1, PRIORITY_BACKGROUND);
}

#endif // SYSTEM_OTA_PREFIX && SYSTEM_OTA_SUFFIX
