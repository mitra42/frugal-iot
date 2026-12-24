// Deep Sleep issues: none in itself. prepare()/recover() are the sleep hooks; recover() IS reached after a deep sleep, from System_Power::setup() when wokeFromDeepSleep() says it was one - but only AFTER the actuators and sensors have run their own setup().
#ifndef SYSTEM_BASE_H
#define SYSTEM_BASE_H

//TODO which of these are needed, and if so is there a better place for them?
#include "_settings.h" // For PIN_NONE
#include <Arduino.h>
//TODO-010 Maybe needed on ESP8266
//#include <FS.h>    // ~/Documents/Arduino/hardware/esp8266com/esp8266/cores/esp8266/FS.h
// On ESP8266, ESPAsyncWebServer.h's own inline send_P() calls its own deprecated beginResponse_P(),
// warning once per file that includes it. Not ours to fix, so silence it here - other files get the
// header via this one so the suppression lives in one place.
#ifdef ESP8266
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#include "ESPAsyncWebServer.h" // for AsyncResponseStream"
#ifdef ESP8266
  #pragma GCC diagnostic pop
#endif

class System_Message; // Forward declaration to avoid circular include with system_message.h
class System_Interface; // system/interface.h - a shared bus, and the power feeding it
class Captive_Values; // system/captive.h - the JSON body of a /values/<id> reply
class IN; // system/io.h - forward declared as io.h includes message.h, which needs System_Base
class OUT;

class System_Base {
  public:
    // Most of System_Base has to be public - I think (but am not sure) because while accessed from System_Frugal on a subclass of System_Base its not the class acting on itself?
    System_Base(const char * const id, const String name);
    String name; // Name of actuator, sensor or control - public as captive.cpp builds the AP SSID from frugal_iot.name
    void setupFailed(); // Called from overrides of setup() on failure.
    const char* id = nullptr; // Name of actuator, sensor or control 
    bool connected = false; 
    /* Has this module finished describing itself to the server?
     *
     * This is discovery's resume position. It is per-INSTANCE rather than an index into a group
     * because System_Group::discover() is recursive: a nested group can itself stop partway, and
     * an index in the parent cannot express that. See the comment on System_Group::discover().
     *
     * A leaf module never sets this itself - its parent group marks it, because a leaf always
     * finishes in one call. Only System_Group overrides that.
     */
    bool discovered = false;
    virtual void setup();
    virtual void dispatch(System_Message &msg);
    virtual void discover();
    void writeConfigToFS(const String& topicTwig, const String& payload);
    virtual void loop();
    virtual void periodically();
    virtual void captiveLines(AsyncResponseStream* response) { };
    /* Live values in the captive portal.
     *
     * captiveRefreshMs() is how often the portal page should ask for this module's values; 0, the
     * default, means never. When it is not 0, System_Group::captiveLines() wraps this module's
     * lines in a <div data-m=id data-r=ms>, and the page fetches /values/<id> on that period.
     *
     * captiveValues() answers that fetch, adding "topicTwig":"value" for each element in its
     * captiveLines() that carries a matching data-t - see System_Captive::valueSpan(). Like
     * dispatch(), it is called on every module and each one tests moduleId against its own id.
     */
    virtual unsigned long captiveRefreshMs() { return 0; }
    virtual void captiveValues(Captive_Values* values, const String& moduleId) { }
    /* Plain-text lines for the status page, and for dumping to Serial.
     *
     * The default is nothing, because most System_Base subclasses have no IO to report. The
     * classes that do - Sensor, Actuator, Control and System_Buttons - override it to walk their
     * IOs, and System_Group to walk its members. Any class wanting to say something else about
     * itself overrides it too.
     *
     * Print* rather than the web response, so the same dump can go to Serial when a node will not
     * join WiFi and the portal cannot be reached at all.
     */
    virtual void statusLines(Print* out, bool full);
    virtual void infrequently();
    virtual void prepare() { }   // Optional - prepare before sleep (overridden in subclasses)
    virtual void recover() { }   // Optional - recover after sleep (overridden in subclasses)
    /* May the node sleep? Return false to veto - e.g. MQTT with an outgoing queue still to send.
     *
     * ms is how long the sleep would last. how is the System_Power_Type bits that would actually be
     * applied, so a module can tell "WiFi is going away" (PauseWiFiBit) from "the CPU will freeze"
     * (LightSleepBit, DeepSleepBit) and only object to what affects it.
     *
     * Asked through frugal_iot.okToSleep(), which is System_Group's AND over every module and stops
     * at the first false. So this MUST be a pure question with no side effects - a module later in
     * the tree may never be asked. A veto just means "not this time": System_Power asks again on
     * the next loop(), and periodically() still runs every cycle while sleep is being refused.
     */
    virtual bool okToSleep(unsigned long ms, uint16_t how) { return true; }
    /* A pin this module registered with System_Power::wakeOnPin() woke the node from sleep.
     *
     * Do whatever the wake is for - count a rain tip - and return true to go back to sleep for the
     * rest of the cycle, or false to stay awake and start a normal cycle (a button, say).
     *
     * After a DEEP sleep this is called early in System_Frugal::setup(), BEFORE this module's
     * setup() has run - only its constructor has. So use nothing that setup() initialises.
     */
    virtual bool wokeByPin(uint8_t pin) { (void)pin; return true; }
    /* For a module registered with System_Power::wakeOnPin(): attach its ISR now. Called on every
     * boot from System_Power::pinWakeFastPath(), at the start of System_Frugal::setup() - after
     * any wokeByPin(), before any module's setup(), so a pulse during the rest of the boot is not
     * missed. As for wokeByPin(), only the constructor has run.
     */
    virtual void wakePinSetup(uint8_t pin) { (void)pin; }
    /* Switched power belongs to System_SensorActuator, not here - a Control or a System_MQTT is
     * not a piece of hardware and has no rail to switch. This is only the chaining stub, so that
     * powerPins() can be written straight onto a System_Group::add(), which returns System_Base*.
     * It does nothing on anything that is not a sensor or an actuator.
     */
    virtual System_Base* powerPins(const uint8_t power3v3, const uint8_t power0v);
    /* Should this output keep its state through a deep sleep? See Actuator::preserveDuringSleep.
     *
     * Here for the same reason powerPins is - so it can be chained onto a System_Group::add(),
     * which returns a System_Base*. Does nothing on anything that is not an actuator.
     */
    virtual System_Base* preserveDuringSleep(bool on = true) { (void)on; return this; }
    /* Wiring one module to another without naming topics, e.g.
     *
     *   Control_Hysteresis* ch = new Control_Hysteresis(...);
     *   ch->wireFrom(sht->temperature)->wireTo(frugal_iot.led); // sht's temperature -> ch -> the LED's default input
     *   cos->wireFrom(soil);                                     // soil's only output -> cos's default input
     *
     * defaultInput()/defaultOutput() say which IO a module-to-module wire attaches to, and are
     * nullptr wherever there is no obvious one. Sensor, Actuator and Control return the IO only
     * when there is exactly one (sht: temperature or humidity? - neither). A class whose main IO
     * is obvious among several overrides them: Control_Hysteresis (now, out), Actuator_Ledbuiltin
     * (on), Sensor_ms5803 (pressure), and the sensors with exactly one IN (DissolvedOxygen,
     * HCSR04). Where there is no default, name the IO: ens->humidity->wireFrom(aht->humidity).
     *
     * wireFrom/wireTo return this, so they chain. Sensor, Actuator and Control override them only
     * to return their own type. A path stored on LittleFS or set in the UX still wins, since
     * readConfigFromFS() runs later, in setup().
     */
    virtual IN* defaultInput() { return nullptr; }
    virtual OUT* defaultOutput() { return nullptr; }
    virtual System_Base* wireFrom(System_Base* other); // this->defaultInput() <- other->defaultOutput()
    virtual System_Base* wireFrom(OUT* out);           // this->defaultInput() <- out
    virtual System_Base* wireTo(System_Base* other);   // this->defaultOutput() -> other->defaultInput()
    virtual System_Base* wireTo(IN* in);               // this->defaultOutput() -> in
    void readConfigFromFS(); // Public for test_hysteresis, which replays a saved value as a boot does
  protected:
    /* One line "<id>/<leaf> <value>[ *]" for a module-level setting that is not an IO - the
     * things a system module handles in dispatch() and keeps in a member, such as mqtt/hostname.
     * The * means the filesystem holds it, tested against the path writeConfigToFS() uses.
     */
    void statusLine(Print* out, const char* leaf, const String& value);
    String leaf2path(const char* leaf);  // eg. sht/temperature or sht/temperature/max -> dev/lotus/esp123/sht/temperature ...
    String leaf2path(const String& leaf); 
}; // Class System_Base

/* A module that IS a piece of hardware - a Sensor or an Actuator - and so may have a pin that
 * switches its power.
 *
 * Not everything in sensor/ or actuator/ is under here even now: Actuator_OLED and Sensor_Button
 * both extend System_Base directly, so neither can take power pins. The OLED is the one of those
 * two worth fixing - blanking a display is exactly what a battery node wants - but it is a
 * bigger change than this, since Actuator_OLED is not an Actuator either.
 */
class System_SensorActuator : public System_Base {
  public:
    System_SensorActuator(const char * const id, const String name);
    /* Claim the pins that switch power to this device.
     *
     * On a device that talks over a SHARED bus the pins are handed to that bus instead of being
     * kept here - see powerInterface() below, and system/interface.h for why. The sketch writes
     * the same line either way.
     */
    System_SensorActuator* powerPins(const uint8_t power3v3, const uint8_t power0v) override;
    /* The shared bus this device talks over, when it has one - null otherwise.
     *
     * Overridden as a one-liner by everything with a `System_I2C interface`, a System_OneWire or
     * a System_Modbus, returning that bus. Null here because a device on a pin of its own - an
     * analog probe, a DHT, a GPS on its own UART - owns its power outright.
     */
    virtual System_Interface* powerInterface() { return nullptr; }
  protected:
    uint8_t power3v3_ = PIN_NONE;
    uint8_t power0v_ = PIN_NONE;
    // Both no-ops unless powerPins() was called AND kept the pins - see powerPins() above.
    // Override in a derived class that has something to do to the chip itself first; the pattern
    // is Sensor_INA219, which writes its power-down register before the supply goes.
    virtual void powerUp();
    virtual void powerDown();
}; // Class System_SensorActuator


#endif // SYSTEM_BASE_H