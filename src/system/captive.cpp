/* Frugal IoT - captive portal
 * 
 * This is a trivial captive portal, that allows for configuration etc. 
 * 
 * Its main use is for setting the WiFi settings.
 * 
 * BUT .... this is extensible, at some point we might start doing any or all of the following.
 * - displaying current data
 * - informing about version, configured devices and their parameters
 * - downloading saved data files
 * 
 * Its based on the example that comes with ESPAsyncWebServer 
 * https://github.com/ESP32Async/ESPAsyncWebServer/blob/main/examples/CaptivePortal/CaptivePortal.ino
 * 
 * Acknowledgement to the ESP-WiFiSettings library from which some snippets have been used
 */

#include <DNSServer.h>
#if defined(ESP32) || defined(LIBRETINY)
  #include <AsyncTCP.h>
  #include <WiFi.h>
#elif defined(ESP8266)
  #include <ESP8266WiFi.h>
  #include <ESPAsyncTCP.h>
  // Handle some arbitrary differences between AsyncTCP.h and ESPAsyncTCP.h
  #define wifi_auth_mode_t uint8_t    // wl_enc_type
  #define WIFI_AUTH_OPEN ENC_TYPE_NONE
  constexpr auto WIFI_AUTH_WPA2_ENTERPRISE = -1337; // not available on ESP8266
#elif defined(TARGET_RP2040) || defined(TARGET_RP2350) || defined(PICO_RP2040) || defined(PICO_RP2350)
  // Untested - these just come from the example
  //#include <WiFi.h>
#endif
#ifdef ESP8266
    #define INADDR_NONE IPAddress(0,0,0,0)
#endif
#include "system/base.h" // for ESPAsyncWebServer.h - see comment there
#include "system/captive.h"
#include "system/wifi.h" // for System_WiFi::setTxPower
#include "system/language.h" // for Texts
#include "misc.h" // for Sprintf
#include "system/frugal.h" // for frugal_iot

static DNSServer dnsServer;
static AsyncWebServer server(80);

// AsyncResponseStream buffers the WHOLE page in RAM and grows its cbuf by realloc whenever a
// print() does not fit. The default is 1460 bytes, and this page is several KB built from ~80
// small print() calls, so it reallocates dozens of times, each needing the old and new buffer
// alive at once. On a heap fragmented by WiFi, MQTT and LittleFS that can fail - and when it
// does, write() silently returns short and the client gets a truncated page, or an empty one if
// even the first allocation failed. Ask for a realistic size once instead.
#ifndef SYSTEM_CAPTIVE_ACTIVE_MS
  // How long after a portal user's last request sleep is held off - long enough to fill in a form
  #define SYSTEM_CAPTIVE_ACTIVE_MS 120000
#endif
#ifndef SYSTEM_CAPTIVE_STARTUP_MS
  // How long after a reset sleep is held off, so someone can find the AP and connect to it
  #define SYSTEM_CAPTIVE_STARTUP_MS 180000
#endif
#ifndef SYSTEM_CAPTIVE_PAGE_BUFFER
  #define SYSTEM_CAPTIVE_PAGE_BUFFER 4096
#endif

#ifdef SYSTEM_CAPTIVE_DEBUG
  // ESP.getMaxAllocHeap() is ESP32-only; the ESP8266 spelling of "largest block I could actually
  // allocate" is different. That number matters more than the free total - fragmentation, not
  // exhaustion, is what breaks a multi-KB buffer.
  #ifdef ESP8266
    #define CAPTIVE_LARGEST_BLOCK() ESP.getMaxFreeBlockSize()
  #else
    #define CAPTIVE_LARGEST_BLOCK() ESP.getMaxAllocHeap()
  #endif
#endif
String message; // Not in class, as accessed from Lambda functions
String pendingSSID; // Last SSID set from the portal - selected in the dropdown until we connect to something

String html_entities(const String& raw) {
    String r;
    for (unsigned int i = 0; i < raw.length(); i++) {
        char c = raw.charAt(i);
        if (c < '!' || c == '"' || c == '&' || c == '\'' || c == '<' || c == '>' || c == 0x7f) {
            // ascii control characters, html syntax characters, and space
            r += Sprintf("&#%d;", c);
        } else {
            r += c;
        }
    }
    return r;
}
// A Print that keeps what is printed - so a status line can go into a /values reply as well as the page
class StringPrint : public Print {
  public:
    String s;
    size_t write(uint8_t c) override { s += (char)c; return 1; }
    size_t write(const uint8_t* buf, size_t n) override { s.concat((const char*)buf, n); return n; }
};

// Where the WiFi has got to - the only feedback for "Set WiFi", whose effect comes seconds later
// on the main task, after the page has been sent. The page refreshes it - see captiveValues().
static void statusWiFi(Print* out) {
  String current = WiFi.SSID();
  out->print(F("<p class=i>"));
  out->print(T->WiFiNetwork);
  out->print(F(": "));
  if (frugal_iot.wifi->connected()) {
    out->print(html_entities(current));
    out->print(F(" &#x2714;"));
  } else if (pendingSSID.length()) {
    out->print(html_entities(pendingSSID));
    out->print(F(" &hellip;"));
  } else {
    out->print(T->LoraMesher_Unconnected); // Just "Unconnected" - not LoRa specific
  }
  out->print(F("</p>"));
  if (frugal_iot.wifi->connected() && (current == pendingSSID)) { pendingSSID = ""; } // Done
}
static void statusMQTT(Print* out) {
  // Only once on WiFi - before that, "not connected to MQTT" is just the WiFi line again
  if (frugal_iot.wifi->connected() && frugal_iot.mqtt) {
    frugal_iot.mqtt->captiveStatus(out);
  }
}
// The way to the broker in use - MQTT, or through a relay or gateway - with its cost and hops.
// Nothing while there is none: the WiFi and MQTT lines already say why.
static void statusUplink(Print* out) {
  if (frugal_iot.messages->activeUplink() && frugal_iot.messages->activeUplink()->connected()) {
    out->print(F("<p class=i>"));
    out->print(T->Uplink);
    out->print(F(": "));
    out->print(html_entities(frugal_iot.messages->ownUplink()));
    out->print(F(" (cost "));
    out->print(frugal_iot.messages->ownCost());
    out->print(F(", hops "));
    out->print(frugal_iot.messages->ownHops());
    out->print(F(")</p>"));
  }
}

// A JSON string literal. UTF-8 passes through; only what JSON forbids raw is escaped.
static void printJson(Print* out, const String& s) {
  out->print('"');
  for (unsigned int i = 0; i < s.length(); i++) {
    const char c = s.charAt(i);
    if ((c == '"') || (c == '\\')) {
      out->print('\\');
      out->print(c);
    } else if ((uint8_t)c < 0x20) {
      out->printf("\\u%04x", (uint8_t)c);
    } else {
      out->print(c);
    }
  }
  out->print('"');
}

Captive_Values::Captive_Values(Print* out) : out(out) { out->print('{'); }
void Captive_Values::add(const String& topicTwig, const String& value) {
  if (!first) { out->print(','); }
  first = false;
  printJson(out, topicTwig);
  out->print(':');
  printJson(out, value);
}
void Captive_Values::add(IO* io) { add(io->topicTwig, io->StringValue()); }
void Captive_Values::end() { out->print('}'); }

// For debugging - as hard to view source on mobile
//#define RESPONSEPRINT Serial.print
//#define RESPONSEPRINT response->print
class CaptiveRequestHandler : public AsyncWebHandler {
 public:
  bool canHandle(__unused AsyncWebServerRequest *request) const override {
    return true;
  }

  void handleRequest(AsyncWebServerRequest *request) {
    Serial.println(F("Captive: Handling request with captive portal"));
    #ifdef SYSTEM_CAPTIVE_DEBUG
      // handleRequest() returning is NOT proof the page was delivered - request->send() only
      // queues it, and the bytes leave later from the AsyncTCP task. These three tell the
      // difference between "never built", "built but too big to allocate" and "built, queued,
      // and the client went away before it was sent".
      // heap/largest are INTERNAL RAM only - that is what ESP.getFreeHeap() measures. psram is
      // reported separately because it is NOT interchangeable: WiFi and lwIP need internal.
      Serial.printf("Captive: %s %s host=%s heap=%u largest=%u psram=%u/%u\n",
        request->methodToString(), request->url().c_str(), request->host().c_str(),
        (unsigned)ESP.getFreeHeap(), (unsigned)CAPTIVE_LARGEST_BLOCK(),
        #ifdef ESP8266
          0u, 0u);
        #else
          (unsigned)ESP.getFreePsram(), (unsigned)ESP.getMaxAllocPsram());
        #endif
      request->onDisconnect([](){ Serial.println(F("Captive: client disconnected")); });
    #endif
    //Serial.print(F("XXX Host=")); Serial.println(request->host());
    //Serial.print(F("XXX User-Agent:")); Serial.println(request->getHeader("User-Agent")->value());
    String ip = WiFi.softAPIP().toString();
    //Serial.print(F("XXX IP=")); Serial.println(ip);
    if (request->host() != ip) {
      // iPhone doesn't deal well with redirects to http://hostname/ and
      // will wait 40 to 60 seconds before succesful retry. Works flawlessly
      // with http://ip/ though.
      //Serial.println(F("XXX Not Matching host and ip - i.e. its not accessing by IP address"));  
      // Anecdotally (according to WiFiSettings library), some devices require a non-empty response body
      AsyncWebServerResponse *response = request->beginResponse(302, "text/plain", ip);
      response->addHeader("Location", "http://" + ip + "/");
      request->send(response);
    #ifdef SYSTEM_CAPTIVE_MINIMAL
    } else {
      // Bisect build: answer with the smallest possible page, skipping the scan list, the CSS and
      // every module's captiveLines(). If THIS renders on the phone, the transport is fine and the
      // fault is in the size or the content of the real page. If it does not, the fault is below
      // HTTP - association, DHCP, or the response never being transmitted at all.
      request->send(200, "text/html", "<html><body><h1>Frugal-IoT</h1></body></html>");
    #else
    } else {
      // BULD THE CAPTIVE PORTAL HERE
      //Serial.println(F("XXX Matching host and ip - i.e. acessed by IP address, not name"));      
      AsyncResponseStream *response = request->beginResponseStream("text/html; charset=utf-8", SYSTEM_CAPTIVE_PAGE_BUFFER);
      response->print(F("<!DOCTYPE html><html><head><title>"));
      response->print(T->CaptivePortal);
      response->print(F("</title></head><body>"));
      response->print(F(
            "<meta name=viewport content='width=device-width,initial-scale=1'>"
            "<style>"
            "*{box-sizing:border-box} "
            "html{background:#444;font:10pt sans-serif}"
            "body{background:#ccc;color:black;max-width:30em;padding:1em;margin:1em auto}"
            "a:link{color:#000} "
            "label{clear:both}"
            "select,input:not([type^=c]){display:block;width:100%;border:1px solid #444;padding:.3ex}"
            "input[type^=s],input[type^=b]{display:inline;width:auto;background:#de1;padding:1ex;border:1px solid #000;border-radius:1ex}"
            "[type^=c]{float:left}"
            ":not([type^=s]):focus{outline:2px solid #d1ed1e}"
            ".w::before{content:'\\26a0\\fe0f'}"
            "p::before{margin-left:-2em;float:left;padding-top:1ex}"
            ".i::before{content:'\\2139\\fe0f'}"
            ".c{display:block;padding-left:2em}"
            ".w,.i{display:block;padding:.5ex .5ex .5ex 3em}"
            ".w,.i{background:#aaa;min-height:3em}"
            ".st{opacity:.4}"
            "</style>"
      ));
      response->print(F("<script>function s(name,value){let fd=new FormData();fd.set(name,value);fetch('/',{method:'POST',body:fd,credentials:'same-origin'}).catch(e=>console.error(e));};"));
      /* Live values. Every <div data-m=id data-r=ms> - see System_Base::captiveRefreshMs() - fetches
       * /values/<id> every ms and puts each value into the [data-t=topicTwig] elements inside it:
       * .value or .checked for an input, innerHTML where data-h, otherwise text. The field being
       * edited is left alone, and so is a data-h block with it inside (contains() includes itself). A failed fetch greys the block (.st) until one succeeds - a sleeping
       * node shows as stale rather than frozen. d.b stops fetches piling up while one hangs, and
       * the starts are staggered so blocks sharing a period do not all hit the server together.
       */
      response->print(F(
        "function r(d){if(!d.b){d.b=1;fetch('/values/'+d.dataset.m).then(x=>x.json()).then(j=>{d.classList.remove('st');"
        "for(let k in j){d.querySelectorAll('[data-t=\"'+k+'\"]').forEach(e=>{if(!e.contains(document.activeElement)){let v=j[k];"
        "if(e.type=='checkbox'){e.checked=(v=='1')}else if(e.tagName=='INPUT'){e.value=v}"
        "else if(e.hasAttribute('data-h')){e.innerHTML=v}else{e.textContent=v}}})}"
        "}).catch(e=>d.classList.add('st')).finally(()=>{d.b=0})}}"
        "addEventListener('DOMContentLoaded',()=>document.querySelectorAll('[data-m]').forEach((d,i)=>"
        "setTimeout(()=>setInterval(()=>{if(!document.hidden){r(d)}},+d.dataset.r),i*300)));"
        "</script>"));
      if (message.length()) { // Not "if (message)" - that is true for an emptied String
        response->print(F("<h4>"));
        response->print(message);
        response->print(F("</h4>"));
        message = "";
      }
      response->print(F("<form action=\"/restart\" method=post><input type=submit value=\""));
      response->print(T->RESTART);
      response->print(F("\"></form>"));
      /* The only way anyone reaches /status. iOS shows this page in the Captive Network Assistant,
       * which has no address bar, so an unlinked path is unreachable there however well it works.
       * Absolute http://<ip>/ so it stays on the device even if the page was reached by some
       * other host name.
       */
      response->print(String(F("<p><a href=\"http://")) + ip + F("/status\">Status</a> &middot; <a href=\"http://") + ip + F("/status?full\">Status (full)</a></p><hr>"));

      // WiFi, MQTT and uplink status, refreshed in place as the connection progresses - innerHTML (data-h),
      // as each is a whole <p>. Wrapped here rather than by System_Group, as it is not in captiveLines()
      frugal_iot.captive->startRefresh(response, frugal_iot.captive->id, SYSTEM_CAPTIVE_STATUS_REFRESH_MS);
      response->print(F("<div data-t=captive/wifi data-h>"));
      statusWiFi(response);
      response->print(F("</div><div data-t=captive/mqtt data-h>"));
      statusMQTT(response);
      response->print(F("</div><div data-t=captive/uplink data-h>"));
      statusUplink(response);
      response->print(F("</div></div>"));
      String selectSSID = pendingSSID.length() ? pendingSSID : WiFi.SSID();
      //Dropdown of SSIDs (see WiFiSettings.cpp ~L310)
      response->print(F("<form method=post action=\"/\"><label>"));
      response->print(T->WiFiNetwork);
      response->print(F("<select name=ssid onchange=\"document.getElementsByName('password')[0].value=''\">"
        "<option hidden>"));
      response->print(T->SelectOne);
      response->print(F("</option>"));

      // NEVER block in here. handleRequest() runs on the AsyncTCP task, which is also the only
      // thing that can transmit the response we are building - so spinning on the scan starves the
      // very connection we are answering, and on a single-core S2 it starves lwIP and the softAP
      // with it. The page then "sends" (every Serial print below is reached) and the phone still
      // sees nothing. The old spin could also never exit at all: WiFi.scanComplete() returns
      // WIFI_SCAN_FAILED (-2), not RUNNING, in the window after rescan()'s scanDelete() and before
      // the next scan has started.
      // Whatever the last completed scan found is good enough for a dropdown - and use its count,
      // not System_WiFi::num_networks, which is written by the state machine on the main task and
      // may describe a scan whose results have since been freed.
      int16_t n_networks = WiFi.scanComplete(); // <0 = running, or none yet - neither is an error here
      if (n_networks < 0) { n_networks = 0; }   // empty list; reloading the page fills it in
      for (int i = 0; i < n_networks; i++) {
        String s = WiFi.SSID(i);
        uint8_t bars =  frugal_iot.wifi->rssi_to_bars(WiFi.RSSI(i));
        wifi_auth_mode_t mode = WiFi.encryptionType(i); //uint8_t on ESP8266
        response->print(F("<option value='"));
        response->print(html_entities(WiFi.SSID(i)));
        response->print(F("'"));
        if (s == selectSSID) { response->print(F(" selected")); }
        response->print(F(">"));
        response->print(WiFi.SSID(i));
        #ifndef ESP8266
          // Something like this probably works in ESP8266 but throws warning and untested
          // WIFI_AUTH_OPEN is 0, so the old "!WIFI_AUTH_OPEN" was a compile-time true and every
          // network got a padlock whether or not it was encrypted.
          if (mode != WIFI_AUTH_OPEN) { response->print(F(" &#x1f512;")); }  // Lock icon
        #endif
        const char* bb[] = {" ", "&#x2804", "&#x2806", "&#x2807", "&#x2847", "&#x283f" };
        for (uint8_t b = 0; b <= bars; b++) {
          response->print(bb[b]); // e.g. .))) if three bars (ugly but saves images on device)
        }
        if (mode == WIFI_AUTH_WPA2_ENTERPRISE) { response->print(F(" unsupported 802.1x")); }
        response->print(F("</option>"));
      }
      response->print(F("</select></label>"));
      response->print(F("<label>"));
      response->print(T->Password);
      response->print(F(":<input name=password value='' autocapitalize=none autocorrect=off spellcheck=false></label>")); // TODO-153 what if have password already - maybe prefill with *** if known and check for this
      response->print(F(
        "<input type=submit value=\""));
      response->print(T->SETWIFI);
      response->print(F("\" style='font-size:100%'></form><hr>"));

      // Each captive line should be of form from addString etc below 
      // <p><label>...:<br><input...></label></p>  
      frugal_iot.captiveLines(response); // Calls back to captive.string etc 
      response->print(F("</body></html>"));
      #ifdef SYSTEM_CAPTIVE_DEBUG
        // available() is the whole page, buffered in RAM. AsyncResponseStream grows its cbuf by
        // realloc on nearly every print() above, so a page of a few KB is dozens of reallocations
        // needing old+new at once - it can come up short on a fragmented heap and then only part
        // of the page is written, with no error visible from here.
        Serial.printf("Captive: page %u bytes, heap=%u largest=%u\n",
          (unsigned)response->available(), (unsigned)ESP.getFreeHeap(), (unsigned)CAPTIVE_LARGEST_BLOCK());
      #endif
      request->send(response);
    #endif // SYSTEM_CAPTIVE_MINIMAL
    }
  }
};


System_Captive::System_Captive()
: System_Base("captive", "Captive") {}

// The AP's SSID is the node's name plus the chip-id part of nodeid, e.g. "Common Ground 12bc34",
// so a phone's network list says which device is which (issue #171). Only the SSID - MQTT, mDNS
// and the DHCP hostname keep nodeid, which other nodes and saved messages depend on.
// An SSID is at most 32 bytes, and phones show anything outside printable ASCII badly, so the name
// is reduced to that; if nothing is left (e.g. a name entirely in Hindi) it falls back to nodeid.
static String apSSID() {
  String clean;
  for (char c : frugal_iot.name) {
    if ((c >= 0x20) && (c < 0x7F) && !((c == ' ') && clean.endsWith(" "))) { // Collapse the gaps left by stripped characters
      clean += c;
    }
  }
  clean.trim();
  String suffix = frugal_iot.nodeid.substring(frugal_iot.nodeid.indexOf('-') + 1);
  clean = clean.substring(0, 32 - 1 - suffix.length()); // Room for the space and the suffix
  clean.trim(); // Truncating may have left a trailing space
  String ssid = clean.length() ? (clean + " " + suffix) : frugal_iot.nodeid;
  return ssid;
}

void System_Captive::setup() {
  Serial.println(F("Configuring access point..."));
  readConfigFromFS(); // Reads config (language_code) and passes to our dispatch (Must come AFTER setting language strings)

  // Unsure what these items choose - copied from example -SOC_WIFI_SUPPORTED seems to be defined for ESP32
  #if SOC_WIFI_SUPPORTED || CONFIG_ESP_WIFI_REMOTE_ENABLED || LT_ARD_HAS_WIFI || defined(ESP8266)
    String ssid = apSSID();
    if (!WiFi.softAP(ssid.c_str())) { //TODO-153 add password as option (see WiFiSettings)
      Serial.println(F("Soft AP creation failed."));
      return;  // Shouldn't happen
    }
    dnsServer.setTTL(0); //grabbed from old WiFiSettings  - unclear if needed or useful
    System_WiFi::setTxPower(); // softAP() may have just started the radio
    dnsServer.start(53, "*", WiFi.softAPIP());
    #ifdef ESP32
      // RFC8910: hand the portal URL to the client in the DHCP lease (option 114) instead of
      // relying on it guessing from an intercepted probe. iOS 14+ and Android 11+ read it and go
      // straight to http://<ip>/ - which matters because probe interception is the part that
      // fails silently: iOS remembers per-SSID that a network has no portal, and then never asks
      // again however correctly we answer. Needs arduino-esp32 >= 3.1 (IDF >= 5.4.2), which
      // platformio.ini pins via common.platform_esp32. No ESP8266 equivalent; logs and returns
      // false if the AP is not up, which is why it is after softAP().
      WiFi.AP.enableDhcpCaptivePortal();
    #endif
  #endif
  String ip = WiFi.softAPIP().toString(); // Note how this is used by redirect 
  Serial.printf("Access point on: %s at %s\n", WiFi.softAPSSID().c_str(), ip.c_str());

  // Note any request from the AP side, whichever handler takes it - see okToSleep(). Except the
  // page's own /values polls, or a page left open on a phone would keep a battery node awake.
  server.addMiddleware([](AsyncWebServerRequest *request, ArMiddlewareNext next) {
    if (ON_AP_FILTER(request) && !request->url().startsWith("/values")) {
      frugal_iot.captive->lastActivityMs = millis();
    }
    next();
  });
  // Order is important - this has to come BEFORE the catch-all default portal.
  // ON_AP_FILTER restricts this handler to clients on the device's own AP;
  // station-interface POSTs (from mDNS peers) are handled by System_MDNS::setup().
  server.on("/", HTTP_POST, [](AsyncWebServerRequest *request){
    Serial.println(F("POST /"));
    bool ssidSet = false;
    int params = request->params();
    for(int i=0;i<params;i++){
      const AsyncWebParameter* p = request->getParam(i);
      #ifdef ASYNCWEBSERVER_NEEDS_FILE_UPLOAD
        if(p->isFile()){ //p->isPost() is also true
          Serial.printf("FILE[%s]: %s, size: %u\n", p->name().c_str(), p->value().c_str(), p->size());
        } else 
      #endif
        if(p->isPost()){
          Serial.printf("POST[%s]: %s\n", p->name().c_str(), p->value().c_str());
          if (p->name() == "ssid") {
            const AsyncWebParameter* password = request->getParam("password", true);
            // Queue even with no password - System_WiFi::dispatch() saves the password (if any) and
            // THEN switches, on the main task. Switching here raced the save: connectOne() reads the
            // password from disk, found none for a new network, and gave up having already disconnected.
            frugal_iot.messages->queueFromCaptive("set/wifi/" + p->value(), password ? password->value() : String());
            pendingSSID = p->value();
            ssidSet = true;
          } else if (p->name() == "password") {
            // Ignore - will be read by "ssid" above
          } else {
            // Special case language as need before resend captive portal in new language, but still queue as cannot write to disk inside request handler.
            if (p->name() == "captive/language_code") {
              frugal_iot.captive->setLanguage(p->value());
            }
            frugal_iot.messages->queueFromCaptive("set/" + p->name(), p->value());
          }
        }
        #ifdef ASYNCWEBSERVER_NEEDS_FILE_GETPARAMETERS
          else {
            Serial.printf("GET[%s]: %s\n", p->name().c_str(), p->value().c_str());
          }
        #endif
    } //for
    // Redisplay main screen
    //request->send(200, "text/plain", "Settings updated");
    String ip = WiFi.softAPIP().toString();
    AsyncWebServerResponse *response = request->beginResponse(302, "text/plain", ip);
    response->addHeader("Location", "http://" + ip + "/");
    // TODO rebuilding new screen before process queued incoming 

    // Before send() - the redirected GET must not be able to render before this is set
    message = T->SettingsUpdated;
    if (ssidSet) { message += ": " + html_entities(pendingSSID); }
    request->send(response);
  }).setFilter(ON_AP_FILTER);

  /* Plain text so it selects and pastes cleanly - the point of this page is to be copied into a
   * message to someone else. text/plain also renders monospace, which lines the values up.
   * Before the catch-all portal handler below, which claims every path.
   * /status for the short form, /status?full for every parameter with its default.
   */
  server.on("/status", HTTP_GET, [](AsyncWebServerRequest *request){
    AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=utf-8");
    frugal_iot.statusLines(response, request->hasParam("full"));
    request->send(response);
  }).setFilter(ON_AP_FILTER);

  /* One module's live values, polled by the portal page - see System_Base::captiveValues().
   * A plain "/values" also matches "/values/<id>": ESPAsyncWebServer matches a plain path and
   * anything below it. Before the catch-all portal handler, like /status.
   */
  server.on("/values", HTTP_GET, [](AsyncWebServerRequest *request){
    const String moduleId = request->url().substring(8); // After "/values/" - "" matches nothing
    AsyncResponseStream *response = request->beginResponseStream("application/json");
    response->addHeader("Cache-Control", "no-store");
    Captive_Values values(response);
    frugal_iot.captiveValues(&values, moduleId);
    values.end();
    request->send(response);
  }).setFilter(ON_AP_FILTER);

  server.on("/restart", HTTP_POST, [](AsyncWebServerRequest *request){
    Serial.println(F("POST /restart"));
    request->send(200, "text/plain",T->RestartingPleaseWait);
    // May need a callback here to do certain things before restarting 
    ESP.restart();
  });
  // more handlers...
  // This should be after the specific ones as it handles anything
  #ifdef ESP8266 // debugging - suggestion by Chat GPT as note that handler called
    server.addHandler(new CaptiveRequestHandler());  // only when requested from AP
  #else // This version works fine on ESP32 and is probably the default
    server.addHandler(new CaptiveRequestHandler()).setFilter(ON_AP_FILTER);  // only when requested from AP
  #endif
  server.onNotFound([](AsyncWebServerRequest *request){
    // Reachable, despite the name. ON_AP_FILTER is "WiFi.localIP() != request->client()->localIP()",
    // and while the STA is not connected WiFi.localIP() is 0.0.0.0 - which is also what
    // AsyncClient::localIP() returns once its pcb has gone. Such a request fails the filter, misses
    // CaptiveRequestHandler and lands here.
    // A handler that returns without calling request->send() leaves the connection open with no
    // reply at all, so the browser sits on a blank page until it times out. Always answer.
    Serial.print(F("Captive: NotFound ")); Serial.println(request->url());
    String ip = WiFi.softAPIP().toString();
    AsyncWebServerResponse *response = request->beginResponse(302, "text/plain", ip);
    response->addHeader("Location", "http://" + ip + "/");
    request->send(response);
  });
  server.begin();
}

// TODO may need to wrap labels etc in html_entities()

// String input
void System_Captive::addString(AsyncResponseStream* response, const char* id, const char* topicTwig, String init, String label, uint8_t min_length, uint8_t max_length) {
  response->print(String(F("<p><label>")) + label + ":<br><input name='" + id + "/" + topicTwig + "' value='" + init + "' minlength=" + min_length + " maxlength=" + max_length + " autocapitalize=none autocorrect=off spellcheck=false onchange=\"s(this.name,this.value)\"></label></p>");  
  // Chat GPT suggested:   + "onkeydown=\"if(event.key==='Enter'||event.keyCode==13){s(this.form);event.preventDefault();return false;}\">"  
}
// Number input
void System_Captive::addNumber(AsyncResponseStream* response, const char* id, const char* topicTwig, String init, String label, long min, long max, IO* refresh) {
  // data-t is the IO's topicTwig, not this field's name - Sensor_Float's field is <id>/output but its output is <id>/<id>
  response->print(String(F("<p><label>")) + label + ":<br><input type=number step=1 name='" + id + "/" + topicTwig + "' value='" + init + "' min=" + min + " max=" + max
    + (refresh ? String(F(" data-t='")) + refresh->topicTwig + "'" : String())
    + " onchange=\"s(this.name,this.value)\"></label></p>");
}
void System_Captive::startRefresh(Print* out, const char* moduleId, unsigned long refresh_ms) {
  out->print(String(F("<div data-m='")) + moduleId + "' data-r=" + refresh_ms + ">");
}
String System_Captive::valueSpan(IO* io) {
  return String(F("<span data-t='")) + io->topicTwig + "'>" + io->StringValue() + "</span>";
}
// Bool input - e.g. LED
void System_Captive::addBool(AsyncResponseStream* response, const char* id, const char* topicTwig, bool init, String label) {
  // weirdness here is because absence of check, means absence of input being sent, so send 0 with optional 1 following
  //response->print(String(F("<input type=hidden name='" ))+ id + "/" + topicTwig + "' value='0'>");  
  //label should be translated, but is typically the local name of the module
  response->print(String(F("<p><label>")) + label + ": <input type=checkbox name='" + id + "/" + topicTwig + "' value='1'" + (init ? " checked" : "") + " onchange=\"s(this.name,this.checked?this.value:'0')\"></label></p>");  
}
void System_Captive::addButton(AsyncResponseStream* response, const char* id, const char* topicTwig, String val, String label) {
  response->print(String(F("<input type=button name='")) + id + "/" + topicTwig + "' value=\"" + label + "\" onclick=\"s(this.name,'" + val +"')\">");
}
/* Example code to add handler

// save callback for particular URL path
auto handler = server.on("/some/path", [](AsyncWebServerRequest *request){
  //do something useful
});
// upload a file to /upload
  server.on("/upload", HTTP_POST, [](AsyncWebServerRequest *request){
    request->send(200);
  }, onUpload);

*/

bool System_Captive::setLanguage(const String& payload) {
  for (auto t : TT) { // Iterate across languages
    if (payload == t->code) { // Found matching language
      language_code = payload;  // save it (won't save if node does not support language)
      T = t; // Language array to use is this one
      return true; // found it 
    }
  }
  return false; // not found
}

void System_Captive::statusLines(Print* out, bool full) {
  System_Base::statusLines(out, full);
  statusLine(out, "language_code", language_code);
}

void System_Captive::dispatch(System_Message &msg) {
  if (msg.isSet() && (msg.module() == id)) {
    if (msg.leaf() == "language_code") {
      if (setLanguage(msg.payload)) { // Code e.g. "EN". true if language supported
        msg.maybeWriteToFSandEcho();
      }
    } else { // e.g. "name"
      System_Base::dispatch(msg);
    }
  }
}

void System_Captive::captiveLines(AsyncResponseStream* response) {
  response->print(F("<form action=\"/\" method=post><p><label>"));
  response->print(T->Language); // Language in the current language
  response->print(F(":<br><select name=captive/language_code onchange=\"this.form.submit()\">")); 
  for (auto& t : TT) {
    response->print(String(F("<option value='")) + t->code + "'" 
    + ((t == T) ? "' selected" : "") + ">" 
    + t->LanguageName + "</option>");  // name in its own language
  }
  response->print(String(F("</select></label></p></form>")));
}

// The WiFi and MQTT status at the top of the page. Those are not in captiveLines(), so
// captiveRefreshMs() stays 0 and the page handler wraps them in their data-m block itself.
void System_Captive::captiveValues(Captive_Values* values, const String& moduleId) {
  if (moduleId == id) {
    StringPrint wifi;
    statusWiFi(&wifi);
    values->add("captive/wifi", wifi.s);
    StringPrint mqtt;
    statusMQTT(&mqtt);
    values->add("captive/mqtt", mqtt.s);
    StringPrint uplink;
    statusUplink(&uplink);
    values->add("captive/uplink", uplink.s);
  }
}

/* Not while the AP is needed - sleep would take it away. Two cases:
 *  - Startup: for SYSTEM_CAPTIVE_STARTUP_MS after a reset (not a deep-sleep wake), so whoever just
 *    powered or reset the node has time to see the SSID broadcast, scan for it and connect. A node
 *    with no WiFi configured yet is exactly the one that needs this, and it would otherwise be
 *    asleep after its first wake_ms.
 *  - In use: a client still associated AND a request within SYSTEM_CAPTIVE_ACTIVE_MS. Both, because
 *    a phone can stay associated long after its owner has wandered off, and that alone should not
 *    keep a battery node awake.
 */
bool System_Captive::okToSleep(const unsigned long ms, const uint16_t how) {
  bool ok = true;
  if (how & (PauseWiFiBit | LightSleepBit | DeepSleepBit)) {
    /* A deep-sleep wake is a reboot too, but not a reset - holding every wake for minutes would undo
     * Power_Deep. millis() wrapping at 49 days reopens this for 3 minutes, which does no harm.
     */
    const bool inStartup = (millis() < SYSTEM_CAPTIVE_STARTUP_MS) && !System_Power::wokeFromDeepSleep();
    const unsigned long last = lastActivityMs; // Read once - the async_tcp task may write it
    const bool inUse = (WiFi.softAPgetStationNum() > 0)
      && last && ((millis() - last) < SYSTEM_CAPTIVE_ACTIVE_MS);
    ok = !(inStartup || inUse);
  }
  return ok;
}

void System_Captive::loop() {
  dnsServer.processNextRequest(); // Apparantly does nothing, and not needed
}

// Register a POST handler visible only on the station WiFi interface.
// Called by System_MDNS::setup() to attach the peer message endpoint.
// ESPAsyncWebServer supports adding handlers after server.begin().
void System_Captive::addSTARoute(const char* uri, ArRequestHandlerFunction handler) {
  server.on(uri, HTTP_POST, handler).setFilter(ON_STA_FILTER);
}
