/* Frugal IoT - LoRaMesher wrapper 
 *
 * Based on examples at https://github.com/LoRaMesher/LoRaMesher
 * 
 * Issues: https://github.com/mitra42/frugal-iot/issues/152 (and also 137 (LoRa) a bit)
 * 
 * Notes:
 *    This uses the "radio" library for LoRa rather than Sandeep Mishra's 
 * 
 * Overview:
 *   This library works supports multiple roles for LoRaMesher (LM)
 *     Nodes configure LoRa and create a routing table, 
 *     The Routing includes info about which nodes are connected to the internet (typically via WiFi)
 *     Messages are semantically the same as MQTT messages(topic and payload as for WiFi) preceeded by Retain and QOS
 *     Nodes not connected to WiFi send "Upstream", possibly relayed (inside the LM layer) by other nodes  to a Gateway
 *     Gateways keep track of any that are subscriptions and remember which node the subscription came from 
 *     Gateways queue upstream messages for the MQTT/WiFi to send to the server.
 *     Gateways check incoming messages from MQTT/WiFi using the same "dispatch" mechanism that the rest of FrugalIoT uses
 *     If incoming messages match a subscription they are routed to the destination node. 
 *     There is a side-effect that if an outgoing message matches a subscription it will also be routed to that node (probably both directly and via MQTT/WiFi)
 *
 * Required
 *     TODO-189 this has changed, check after decide which parameters are required/optional to be in platformio.ini
 * 
 * Open issues with LoRaMesher 1.0.0
 * Need to integrate signals from LoRaMesher about when to sleep
 * 
 * Open issues with this code
 * I think that a gateway node coming power cycling after a node is not going to see the subscription while the node thinks it sent it
 * 
 * Troubleshooting - this should really be in the Loramesher library docs!
 * "Failed to start hardware" "Cannot start radio" - most often its not picking up the right SPI pins - MOSI,MISO etc
 */

#include "_settings.h"

// defined in _settings.h if board has LoRa, can also define in platformio.ini if e.g. have a LoRa shield
#ifdef SYSTEM_LORAMESHER_WANT 

// This is currently only defined for ESP32, 
// Certainly fails to compile on ESP8266 but might be fixable - I dont have a ESP8266+LoRa combo to try
#ifdef ESP32

#include "system/loramesher.h"
#include "loramesher.hpp"
#include "system/frugal.h"
#include "system/frame.h"
// These are board specific - check if in board or variant files and if not define in platformio.ini for each board
// TODO-189 Jamie: This is a section, that IMHO should be inside LoraMesher, so it works with all the different boards with 
// inconsistent pins_arduino.h

// Define maximum size of a message packet - this is topic + message + 2, (wired routes are usually the longest messages)
/* How full LoRaMesher's own TX queue may get before buildAndSend refuses. Its queue (10, set by
 * LoRaMesher's message_queue_size) drains only one message per TX slot, so it fills far faster than
 * it empties. Refusing first leaves the message in System_Messages::outgoing, where outgoingCount()
 * sees it and discovery backs off (SYSTEM_DISCOVERY_QUEUE_MAX) - instead of the message leaving that
 * queue as soon as LoRaMesher takes it, and every later one failing inside LoRaMesher. Below 10 to
 * leave room for the gateway's downstream queue, which also feeds this one.
 *
 * Small, because outgoing de-duplicates and LoRaMesher does not: a newer value for a topic replaces
 * the queued one in outgoing (System_Messages::sendRemote), but once handed to LoRaMesher it is sent
 * however stale. With few TX slots - one per superframe at LoRaMesher's default 1% duty cycle - a
 * queue of 8 filled with old readings and stayed full; at 2 most of a backlog waits in outgoing and
 * shrinks itself to one message per topic. Was 8 until 2026-10.
 */
#ifndef SYSTEM_LORAMESHER_TXQUEUE_MAX
  #define SYSTEM_LORAMESHER_TXQUEUE_MAX 2
#endif

/* A node below not heard from for this long is forgotten, with its subscriptions and its node ids
 * (System_Router::expireNodes), so a node that moves to another LoRa relay is not refused for ever.
 * Long, for nodes that sleep an hour or more: one that comes back is asked for its subscriptions,
 * but a set/ sent while it was forgotten is not kept for it. Rule 28.
 */
#ifndef SYSTEM_LORAMESHER_NODE_TIMEOUT_MS
  #define SYSTEM_LORAMESHER_NODE_TIMEOUT_MS 7200000 // 2 hours
#endif

#ifndef SYSTEM_LORAMESHER_MAXMESSAGESIZE
  #define SYSTEM_LORAMESHER_MAXMESSAGESIZE 128
#endif
#ifndef LORAMESHER_LOG_LEVEL
  #define LORAMESHER_LOG_LEVEL 2 // Warning - set to 1 for Info and 0 for debug
#endif
/* Share of airtime a node may transmit. LoRaMesher's own default is 1%, which with a 100-slot
 * superframe gives a node one TX slot a superframe (~1 minute) - too few for a node's readings. 5% is
 * fine at 915MHz (US, Australia) and 866MHz (India). At 868MHz (Europe) and 922MHz (AS923, most of SE
 * Asia) about 1% is the legal limit - Japan is stricter, requiring listen-before-talk, which LoRaMesher
 * does not do - so the examples' platformio.ini carry a commented-out -D LORA_DUTY_CYCLE=0.01f, next to
 * the frequency, to uncomment there. 433MHz in Europe is limited to 10%. It appears to be the network
 * manager's (normally the gateway's) value that shapes the superframe for the whole mesh: raising it
 * on the gateway alone gave the nodes more TX slots.
 */
#ifndef LORA_DUTY_CYCLE
  #define LORA_DUTY_CYCLE 0.05f
#endif

#if defined(ARDUINO_TTGO_LoRa32_v21new) // V2 and V1 dont define LORA_D1 so unsure what they need
  // Defines LORA_RST LORA_IRQ LORA_SCK LORA_MISO LORA_MOSI LORA_CS in pins_arduino.h
  #define LORA_IO1 LORA_D1
  #define LORA_RADIO_TYPE loramesher::RadioType::kSx1276
#elif defined(ARDUINO_LILYGO_T3_S3_V1_X)
  //Defines LORA_RST LORA_IRQ LORA_SCK LORA_MISO LORA_MOSI LORA_CS in pins_arduino.h
  #define LORA_IO1 LORA_DIO1
  #define LORA_RADIO_TYPE loramesher::RadioType::kSx1276
#elif defined(ARDUINO_heltec_wifi_lora_32_V3) || defined(ARDUINO_heltec_wifi_lora_32_V4) // Note V1 and V2 used SX1276 or SX1278 chips depending on region
  // Defines: SCK MISO MOSI SS, which it uses for the SPI to the LoRa which LoRamesher picks up correctly since LORA_SCK etc not defined
 //RECOMMENDATION FROM PERPLEXITY: NSS 8, SCK 9, MOSI 10, MISO 11, RST 12, BUSY 13, and DIO1 14 was wrong
  // LM queued receive example:  Heltec WiFi LoRa:  CS=18, RST=14, IRQ=26, IO1=35 is for ARDUINO_heltec_wifi_lora_32_V2 but untested
  #define LORA_RADIO_TYPE loramesher::RadioType::kSx1262
  #define LORA_RST RST_LoRa
  #define LORA_CS SS            // GPIO8
  #define LORA_IRQ DIO0         // Bizarre swap with Busy - not sure if documentation error or what but heltecs have notoriously faulty docs
  #define LORA_IO1 BUSY_LoRa
  #define LORA_TCXO_VOLTAGE 1.8F
#elif defined(ARDUINO_FIOT03)
  // Frugal-IoT LoRa board V0.3: an Ra-01SH on the same GPIOs as the Heltec V3, so the same mapping
  // (IRQ = the SX1262's DIO1, IO1 = BUSY). The stock esp32s3 variant's SCK/MISO/MOSI are other pins, so
  // the SPI pins go in PinConfig. Plain crystal - no LORA_TCXO_VOLTAGE (DECISIONS.md L6 in the board repo).
  #define LORA_RADIO_TYPE loramesher::RadioType::kSx1262
  #define LORA_CS 8
  #define LORA_RST 12
  #define LORA_IRQ 14
  #define LORA_IO1 13
  #define SYSTEM_LORAMESHER_SCK_PIN 9
  #define SYSTEM_LORAMESHER_MISO_PIN 11
  #define SYSTEM_LORAMESHER_MOSI_PIN 10
#elif defined(ARDUINO_T_Beam)
  // variants/tbeam/pins_arduino.h defines LORA_SCK/MISO/MOSI/CS/RST/IRQ/IO1; T-Beam uses the SX1276
  #define LORA_RADIO_TYPE loramesher::RadioType::kSx1276
#elif !defined(LORA_CS) || !defined(LORA_IRQ) || !defined(LORA_RADIO_TYPE) || !defined(LORA_IO1) || !defined(LORA_RST) || !defined(LORA_MOSI) || !defined(LORA_MISO)
  #error LORA parameters not defined, but defined SYSTEM_LORAMESHER_WANT
#endif
// SPI pins for a board whose variant's SCK/MISO/MOSI are not the radio's; -1 = LoRaMesher's default
#ifndef SYSTEM_LORAMESHER_SCK_PIN
  #define SYSTEM_LORAMESHER_SCK_PIN -1
#endif
#ifndef SYSTEM_LORAMESHER_MISO_PIN
  #define SYSTEM_LORAMESHER_MISO_PIN -1
#endif
#ifndef SYSTEM_LORAMESHER_MOSI_PIN
  #define SYSTEM_LORAMESHER_MOSI_PIN -1
#endif

// This set of variables are specific to the Frugal-IoT mesh network, all devices should have the same.
// TODO-189 wrap each of these in a #ifndef.

#define LORA_ADDRESS 0  // Set 0 for auto-address

// TODO-189 Should be defined in platformio.ini or each wrapped in #ifndef, and replace LORA_ with SYSTEM_LORAMESHER_
// Suggest to Jamie that these (except frequency) are also defaulted in the library
#define LORA_SPREADING_FACTOR 7U
#define LORA_BANDWITH 125.0
#define LORA_CODING_RATE 7U
#define LORA_POWER 6
#define LORA_SYNC_WORD 20U //TODO-189 pick different one for FrugalIoT
#define LORA_CRC true
#define LORA_PREAMBLE_LENGTH 8U
#define LORA_FREQUENCY SYSTEM_LORAMESHER_FREQUENCY // Intentionally defined in platformio.ini as user MUST decide which to use

// QOS_DOWNSTREAM, which marks a downstream frame, is in system/frame.h
#ifndef SYSTEM_LORAMESHER_MAXLEGITPACKET
  #define SYSTEM_LORAMESHER_MAXLEGITPACKET 256 // Seeing some big (1Mb) bad packets from sender
#endif


struct AppMessage {
    loramesher::AddressType source;
    std::vector<uint8_t> data;
};

#include "os/rtos.hpp"
loramesher::os::QueueHandle_t receive_queue = nullptr;
loramesher::os::TaskHandle_t receive_task_handle = nullptr;

// =========== The router half - see System_Router (system/router.h) ====

// TODO-152A Consider timeout of LM subscriptions - since a node may get a different id each time it power cycles, and thus have multiple entries in the gateway's subscription table.
// Resending when the gateway changes or loses them is done - see resubscribeRequested in loramesher.h
System_Router_LoRaMesher::System_Router_LoRaMesher(System_LoraMesher* link)
: System_Router("LoRaMesher"), link(link) {}

// Downstream: gateway => node. TODO dispatch handles a false return by retrying from loop().
bool System_Router_LoRaMesher::sendDown(Node* const node, const String& topicPath, const String& payload) {
  return link->buildAndSend(node->address, topicPath, payload, false, QOS_DOWNSTREAM); // QOS_DOWNSTREAM comes out as "<"
}

// ====== CALLBACKS AND CODE OUTSIDE CLASS =============

#ifdef SYSTEM_LORAMESHER_DEBUG
  // If you want to debug, provide a function in our .ino (or main.cpp) that implements this
  // (control/oled_network.cpp shows the same state on an OLED without one)
  // Weak, so that not providing one is a choice rather than a link error: a sketch that turns
  // SYSTEM_LORAMESHER_DEBUG on without writing a printAppData() gets a null here and the calls
  // below skip it. Declared, never defined - which is what lets the address be null. Do not give
  // it an empty weak *definition* instead: that links, but the compiler may inline the empty body
  // at these call sites and then a sketch that does provide one would silently never be called.
  extern void printAppData() __attribute__((weak));
#endif // SYSTEM_LORAMESHER_DEBUG


/**
 * @brief Application task that processes incoming LoRa messages
 *
 * Receive Task — runs on its own stack, processes messages from queue
 * Blocks on the queue until a message arrives, then processes it on
 * this task's own stack — decoupled from the mesher's internal tasks.
 */
void ReceiveTask(void* /*pvParameters*/) { // Runs on App_LoRa_Recv
  AppMessage* msg = nullptr;
  for (;;) {
      auto result = loramesher::os::RTOS::instance().ReceiveFromQueue(receive_queue, &msg, MAX_DELAY);
      if (result == loramesher::os::QueueResult::kOk && msg != nullptr) {
      //Serial.print(F("LoRaMesher - app received 0x")); Serial.print(msg->data.size()); Serial.print(F(" bytes from 0x")); Serial.println(msg->source, HEX); 
      // application logic
      frugal_iot.loramesher->processReceivedPacket(msg->source, msg->data);
      delete msg; 
    }
  }
}

/* LoRaMesher asks before light-sleeping the CPU between its slots, from its protocol task.
 * System_Power decides, and peripherals are not touched here - see "External sleep" in power.cpp.
 */
/* Serial on the chip's own USB (USB Serial/JTAG - fiot03, C3 Supermini) stops answering the host in
 * light sleep and never recovers on its own: the monitor went silent at the first allowed sleep and
 * stayed silent until a USB reset. System_Power::sleep() handles this for Power_Light by detaching
 * around the sleep; LoRaMesher calls esp_light_sleep_start() itself, so the same is done here.
 * OnSleep comes once per sleep slot but OnWakeUp only after the whole run of them, so USB stays
 * detached for the run - an allowed slot is therefore not printed, and the monitor reconnects
 * once per run. Deep sleep needs none of this: the wake is a restart, which re-attaches.
 */
#if defined(ANY_DEBUG) && ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
  #define LORAMESHER_USB_DETACH
  static bool usbDetached = false; // Only touched from LoRaMesher's protocol task
#endif

loramesher::power::SleepResult OnSleep(const loramesher::power::SleepContext& sc) {
  const bool allow = frugal_iot.powercontroller->externalSleepRequest(sc.sleep_duration_ms);
  #ifdef SYSTEM_POWER_DEBUG
    #ifdef LORAMESHER_USB_DETACH
      if (!usbDetached)
    #endif
    Serial.printf("LoraMesher sleep rq: ms %" PRIu32 " slot %d messages %d - %s\n",
      sc.sleep_duration_ms, sc.current_slot, sc.has_pending_messages, allow ? "allowed" : "refused");
  #endif
  #ifdef LORAMESHER_USB_DETACH
    if (allow && !usbDetached) {
      Serial.flush();
      Serial.end(); // The host sees a clean unplug - see above
      usbDetached = true;
    }
  #endif
  return loramesher::power::SleepResult{.allow_sleep = allow, .max_sleep_duration_ms = sc.sleep_duration_ms};
}
void OnWakeUp(loramesher::power::PowerState previous_state) {
  #ifdef LORAMESHER_USB_DETACH
    if (usbDetached) {
      Serial.begin(); // The host re-enumerates, and PlatformIO's monitor reconnects
      usbDetached = false;
    }
  #endif
  #ifdef SYSTEM_POWER_DEBUG
    Serial.printf("LoraMesher wakeUp type %d\n", (int)previous_state);
  #endif
  frugal_iot.powercontroller->externalWake();
}
// ============ HELPERS =====================
bool System_LoraMesher::initialize() {
  try {
    // Create a queue - needs to be before SetDataCallback
    receive_queue = xQueueCreate(10, sizeof(AppMessage*)); //TODO-189 see if can move into LoraMesher instance
    // Create a task to receive messages
    createReceiveMessages();
    
    loramesher::RadioConfig radioConfig(LORA_RADIO_TYPE, LORA_FREQUENCY,
                            LORA_SPREADING_FACTOR, LORA_BANDWITH,
                            LORA_CODING_RATE, LORA_POWER, LORA_SYNC_WORD,
                            LORA_CRC, LORA_PREAMBLE_LENGTH);                        
    #ifdef LORA_TCXO_VOLTAGE
      radioConfig.setTcxoVoltage(LORA_TCXO_VOLTAGE);
    #endif
    loramesher::PinConfig pinConfig(
                        LORA_CS,   // NSS pin
                        LORA_RST,  // Reset pin
                        LORA_IRQ,  // DIO0 pin
                        LORA_IO1,  // DIO1 pin
                        SYSTEM_LORAMESHER_SCK_PIN, SYSTEM_LORAMESHER_MISO_PIN, SYSTEM_LORAMESHER_MOSI_PIN
    );
    loramesher::LoRaMeshProtocolConfig mesh_config;
    #ifdef LORA_DUTY_CYCLE
      mesh_config.setTargetDutyCycle(LORA_DUTY_CYCLE);
    #endif
    #ifdef LORA_MIN_SLEEP_FRACTION
      mesh_config.setMinSleepFraction(LORA_MIN_SLEEP_FRACTION);
    #endif
    // Workaround form bug identified by jaimi5 23apr2026 will remove when fixed
    Serial.println("LM setting node only");
    mesh_config.setNodeRole(loramesher::NodeRole::NODE_ONLY); // Set all nodes as NODE_ONLY then gateway promotes
    // TODO figure out how to dynamically adjust whether node manager or not - see https://github.com/LoRaMesher/LoRaMesher/discussions/97#discussioncomment-16290643
    // Create LoraMesher with Mesh protocol
      mesher =
          loramesher::LoraMesher::Builder()
              .withRadioConfig(radioConfig)
              .withPinConfig(pinConfig)
              .withLoRaMeshProtocol(mesh_config)  // Use LoRaMesh protocol
              // Always registered. System_Power::externalSleepRequest() refuses outside Power_Lora's
              // dormant period, and System_LoraMesher::okToSleep() on a gateway or a node still
              // joining, so on any other node these just say no. Until 2026-12-13 they needed
              // SYSTEM_LORAMESHER_SLEEP, which no platformio.ini had defined since October - so
              // Power_Lora nodes went dormant but never light-slept the CPU.
              .withPrepareSleepCallback(OnSleep)
              .withWakeUpCallback(OnWakeUp)
              //.withAutoAddressFromHardware(true)  // Enable hardware-based addressing (default)
              .Build();
      //Set up data callback
      mesher->SetDataCallback( // TODO-189 move to own function instead of inline
        [](loramesher::AddressType source, const std::vector<uint8_t>& data) { // Runs on LoRaMesher's own task - only hands off to App_LoRa_Recv
            auto* msg = new AppMessage{source, data};
            auto result = loramesher::os::RTOS::instance().SendToQueue(
              receive_queue, &msg, 0 /* non-blocking */);
            if (result != loramesher::os::QueueResult::kOk) {
              // Queue full — drop and free rather than block the mesher task
              delete msg;
              Serial.println(F("LoRaMesher: Receive queue full, dropping packet"));
            }
        });

      // Start the network
      loramesher::Result result = mesher->Start();
      if (!result) {
        // Report error even if !SYSTEM_LORAMESHER_DEBUG
        Serial.println(F("Failed to start LoraMesher:")); Serial.println(result.GetErrorMessage().c_str());
        return 1; 
      }
      #ifdef SYSTEM_LORAMESHER_DEBUG
        Serial.println(F("LoraMesher started successfully"));
      #endif
      #ifdef SYSTEM_LORAMESHER_DEBUG
        Serial.print("LoRaMesher node address: "); Serial.println(mesher->GetNodeAddress(), HEX);
      #endif

      #ifdef SYSTEM_LORAMESHER_DEBUG
        auto mesh_protocol = mesher->GetLoRaMeshProtocol();
        if (mesh_protocol) {
          // Set up route update callback
          mesh_protocol->SetRouteUpdateCallback(
            [](bool route_updated, loramesher::AddressType destination,
              loramesher::AddressType next_hop, uint8_t hop_count) {
                if (route_updated) {
                  Serial.print(F("Route updated - Destination: ")); Serial.print(destination, HEX); 
                  Serial.print(F(", Next hop: ")); Serial.print(next_hop, HEX); 
                  Serial.print(F(", Hops: ")); Serial.println(hop_count);
                } else {
                    Serial.print(F("Route removed for destination: ")); Serial.println(destination, HEX);
                }
            });
        }
      #endif // SYSTEM_LORAMESHER_DEBUG
      
    } catch (const std::exception& e) {
        LOG_ERROR("Exception: %s", e.what());
        return 1;
    }
    return 0;
}

bool System_LoraMesher::in_network() {
  if (mesher) {
    auto status = mesher->GetNetworkStatus();
    using ProtocolState = loramesher::protocols::lora_mesh::INetworkService::ProtocolState;
    return (status.current_state == ProtocolState::NORMAL_OPERATION ||
                       status.current_state == ProtocolState::NETWORK_MANAGER ||
                       status.current_state == ProtocolState::JOINING);
  }
  return false;
}
bool System_LoraMesher::joined() {
  if (mesher) {
    auto status = mesher->GetNetworkStatus();
    using ProtocolState = loramesher::protocols::lora_mesh::INetworkService::ProtocolState;
    return (status.current_state == ProtocolState::NORMAL_OPERATION ||
            status.current_state == ProtocolState::NETWORK_MANAGER);
  }
  return false;
}
// This is a workaround, for a bug in LM (April 2026) may not be used once that bug is fixed
void System_LoraMesher::PromoteToNetworkManager() {
  //if (!in_network()) {
    //Serial.println("LM setting NETWORK_MANAGER");
    if (!mesher->SetNodeRole(loramesher::NodeRole::NETWORK_MANAGER)) {
      Serial.println("Loramesher error setting Network Manager");
    }
  //}
}
bool System_Uplink_LoRaMesher::connected() { return link->connected(); }
// No gateway, no route. Otherwise each LoRa hop to the gateway, plus whatever the gateway said is behind it.
uint8_t System_Uplink_LoRaMesher::cost() {
  const unsigned int mesh = (unsigned int)SYSTEM_COST_LORAMESHER * link->gatewayMeshHops;
  return link->connected() ? routeCost((mesh < SYSTEM_ROUTE_NONE) ? mesh : SYSTEM_ROUTE_NONE, link->gatewayCost) : SYSTEM_ROUTE_NONE;
}
uint8_t System_Uplink_LoRaMesher::hops() {
  const unsigned int h = (unsigned int)link->gatewayHops + link->gatewayMeshHops;
  return (h < 255) ? h : 255;
}
String System_Uplink_LoRaMesher::parent() {
  std::lock_guard<std::mutex> guard(link->gatewayLock);
  return link->gatewayNodeid;
}
bool System_Uplink_LoRaMesher::publish(const String& topicPath, const String& payload, const bool retain, const int qos) {
  return link->publish(topicPath, payload, retain, qos);
}
// A subscription goes to the gateway as a "subscribe" control frame - see System_Router::subscribeFrom
bool System_Uplink_LoRaMesher::subscribe(const String& topicPath) {
  return link->publish("subscribe", topicPath, 0, 1);
}

System_LoraMesher::System_LoraMesher()
: System_Base("loramesher", "LoraMesher"),
  router(new System_Router_LoRaMesher(this)),
  uplink(new System_Uplink_LoRaMesher(this))
{
  // TODO-189
    // Loramesher will initialize SPI on LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS (if config.spi is unset)
    // if need to override then best to set those values, else can override here on a per-board basis 
    //SPI.begin(SCK, MISO, MOSI, LORA_CS); //TODO-176 check and recheck if/why needed -
    //config.spi = &SPI;
}


// setup points radio at receiveLoRaMessage_Handle which is set to processReceivedPackets in createReceiveMessages()
// Could parameterize this, but working on assumption that this will only ever point to the MQTT handler once its all working
void System_LoraMesher::setup() {
  Serial.println(F("Loramesher setup"));
  // Nothing to read from disk so not calling readConfigFromFS 

  // A debug level is set in LoRaMesher/src/config/system_config.hpp so maybe not needed
  //esp_log_level_set("*", ESP_LOG_VERBOSE);
  //esp_log_level_set(LM_TAG, ESP_LOG_VERBOSE); // To get lots of logging from LoraMesher

  if (initialize()) { // Creates 1, maybe 2 tasks
    Serial.println("LoRaMesher initialize failed - now what !");
  }

  if (!findGatewayNode()) {
      Serial.println(F("Setup did not find a gateway node - expect after receive routing"));
  }
  checkRole(); // Probably wont do anything as MQTT probably not up yet - but will repeat in periodically
  #ifdef SYSTEM_LORAMESHER_DEBUG
    if (printAppData) printAppData();
  #endif
}

// Check and update our role based on whether we have upstream WiFi/MQTT
// Have to be a bit careful with this, MQTT goes on and off frequently, but router tables
// are updated slowly (minute?) so do not want to flap them. Also sleep can switch WiFi off. 
// Best strategy probably to turn on quickly, but be slow to turn off only if MQTT doesn't come back
// "Slow" is now 3 s, not a minute. LoRa nodes take a gateway to be on MQTT, so while one keeps the role
// without MQTT they send to it at a cost it no longer has (rule 30): a LoRa node going to a gateway that
// had lost MQTT, which took that node as its ESP-NOW relay, made a loop until the role went. MQTT
// glitches seen are about 1 s. The tables were
// quicker than feared: nodes lost the gateway the second it dropped the role, and had it back 13 s
// after it took it again; their messages wait in outgoing meanwhile.
#ifndef SYSTEM_LORAMESHER_MQTTWAIT
  #define SYSTEM_LORAMESHER_MQTTWAIT 3000 // Ride out a glitch of MQTT, no more - see above
#endif

void System_LoraMesher::periodically() {
  const LoraMesherMode role = checkRole(); // Adjust routing tables to reflect if we have a MQTT connection or not
  // Just became a node, or our gateway changed. Either way the gateway may not hold our
  // subscriptions - it is new, or back after going away, or until now we were the gateway ourselves
  // and our subscriptions went straight to MQTT. On first joining after boot this finds none yet
  // sent, as they are still queued, so it does nothing.
  if (gatewayNodeAddress != lastGatewayNodeAddress) {
    gatewayCost = SYSTEM_COST_MQTT; // Until the new gateway sends its "route" - see gatewayCost in loramesher.h
    gatewayHops = 1;
    std::lock_guard<std::mutex> guard(gatewayLock);
    gatewayNodeid = String();
  }
  if ((role == LORAMESHER_NODE)
      && ((lastRole != LORAMESHER_NODE) || (gatewayNodeAddress != lastGatewayNodeAddress))) {
    Serial.print(F("LoRaMesher resending subscriptions to gateway ")); Serial.println(gatewayNodeAddress, HEX);
    frugal_iot.messages->reQueueSubscriptions();
  }
  lastRole = role;
  lastGatewayNodeAddress = gatewayNodeAddress;
  #ifdef SYSTEM_LORAMESHER_DEBUG
    if (printAppData) printAppData();
  #endif
}

// The state names the OLED shows. NOT inside SYSTEM_LORAMESHER_DEBUG: control/oled_network.cpp
// uses this for ordinary display, guarded only by ACTUATOR_OLED_WANT and SYSTEM_LORAMESHER_WANT.
// See .pio/libdeps/heltec_wifi_lora_32_V3/LoRaMesher/src/protocols/lora_mesh/interfaces/i_network_service.hpp
const __FlashStringHelper* LMstatus[] = {
  F("Init"),
  F("Disc"),
  F("Join"),
  F("Norm"),
  F("NtMg"),
  F("Fault"),
  F("Elect")
};

#ifdef SYSTEM_LORAMESHER_DEBUG
  // Not currently used
  void System_LoraMesher::printRouteTable() {
      auto routes = mesher->GetRoutingTable();
      Serial.print(F("Routing table size: ")); Serial.println(routes.size());
      for (const auto& route : routes) {
        /* Serial.print(F("  Destination: 0x")); */ Serial.print(route.destination, HEX);
        Serial.print(F(" via: ")); Serial.print(route.next_hop, HEX);
        Serial.print(F(", Hops: "));  Serial.print(route.hop_count);
        Serial.print(F(" Q: ")); Serial.print(route.link_quality);
        Serial.print(F(" Last seen: ")); Serial.print(route.last_seen_ms);
        Serial.print(F("ms ")); Serial.print(route.is_valid ? "valid" : "invalid");
        Serial.print(F(" Capabilities: ")); Serial.print(route.capabilities, HEX);
        if (route.is_network_manager) { Serial.print(F(" MANAGER")); }
        Serial.println();
      }
  }
  
  void System_LoraMesher::printNetworkStatus() {
    auto status = mesher->GetNetworkStatus();
    Serial.print(F("Network status: State: ")); 
    // Serial.print(static_cast<int>(status.current_state)); // Numeric
    Serial.print(LMstatus[static_cast<int>(status.current_state)]);
    Serial.print(F(", Manager: ")); Serial.print(status.network_manager, HEX);
    Serial.print(F(", Slot: ")); Serial.print(status.current_slot);
    Serial.print(F(", Nodes: ")); Serial.print(status.connected_nodes);
    Serial.print(F(" Capabilities: ")); Serial.print(mesher->GetNodeCapabilities(), HEX), Serial.print(F(" ")); Serial.print(checkRoleString());
    Serial.print(F(" Gateway: ")); Serial.println(gatewayNodeAddress, HEX);
  }

#endif // SYSTEM_LORAMESHER_DEBUG
// ========= INCOMING - UP OR DOWNSTEAM =========

void System_LoraMesher::createReceiveMessages() {
  loramesher::os::RTOS::instance().CreateTask(
    ReceiveTask, "App_LoRa_Recv",
    4096,  // Stack size in bytesx
    nullptr,
    2,  // Priority — adjust relative to your other tasks
    &receive_task_handle);
}


// Note that a received packet could be downstream (from the MQTT broker via our gateway) or upstream
// (from a node for which we are the gateway). The upstream half is the router's business.
void System_LoraMesher::processReceivedPacket(loramesher::AddressType source, const std::vector<uint8_t>& data) { // Runs on App_LoRa_Recv
  rcvdPacketCounter++;
  String topicPath;
  String payload;
  bool retain;
  int qos;
  bool downstream;
  if (frameDecode(data, SYSTEM_LORAMESHER_MAXLEGITPACKET, topicPath, payload, retain, qos, downstream)) { // Reports if not
    #ifdef SYSTEM_LORAMESHER_DEBUG
      lastTopicPath = topicPath;
      lastPayload = payload; 
      if (printAppData) printAppData(); // See note above about this being an extern. On App_LoRa_Recv, so draws the OLED off the main task, unlocked
    #endif
    Serial.print(F("LoRaMesher received ")); Serial.print(topicPath); Serial.print(F("=")); Serial.println(payload);

    // How do we tell if this is a message heading upstream (from node to MQTT) or downstream (from MQTT
    // on gateway node or other node via the router)? Three cases
    // a: message downstream from Broker: src=gateway dst=thisLeaf
    // b: message reflected at gateway: src=gateway dst=thisLeaf
    // c: message outgoing to us as gateway: src=anotherLeaf dst=thisLeaf/gateway
    // Cant use src as there may be multiple gateways AND could be message reflected at gateway
    // so the gateway marks downstream frames with QOS_DOWNSTREAM ('<' on "a" and "b")
    if (topicPath == "subscribe") { // Always upstream
      router->subscribeFrom(source, payload);
    } else if (downstream) {
      // Control frames only from our own gateway (MESSAGE_ROUTING.md rule 37): a "route" from any
      // other node would change our cost, and so which uplink we use. Data from anyone - it only goes
      // down, so cannot loop, and is no more than any node could send us anyway (until signing).
      const bool control = (topicPath == "resubscribe") || (topicPath == "route");
      if (control && (source != gatewayNodeAddress)) {
        // Ignored
        #ifdef SYSTEM_ROUTER_DEBUG
          Serial.printf("LoRaMesher ignoring %s from %04X, not our gateway %04X\n",
            topicPath.c_str(), source, gatewayNodeAddress);
        #endif
      } else if (topicPath == "resubscribe") {
        resubscribeRequested = true; // Acted on in loop(), on the main task
      } else if (topicPath == "route") {
        // Our gateway's own cost to the broker, then its hops and nodeid - "<cost> <hops> <nodeid>",
        // see System_Router::loop(). Older firmware sends only the cost.
        const long c = payload.toInt();
        const uint8_t cost = ((c >= 0) && (c < SYSTEM_ROUTE_NONE)) ? (uint8_t)c : SYSTEM_ROUTE_NONE;
        if (cost != gatewayCost) {
          Serial.print(F("LoRaMesher gateway cost ")); Serial.print(gatewayCost); Serial.print(F(" -> ")); Serial.println(cost);
        }
        gatewayCost = cost;
        const int sp1 = payload.indexOf(' ');
        if (sp1 > 0) {
          const int sp2 = payload.indexOf(' ', sp1 + 1);
          const long h = payload.substring(sp1 + 1, (sp2 > 0) ? sp2 : payload.length()).toInt();
          gatewayHops = ((h >= 0) && (h < 255)) ? (uint8_t)h : 255;
          if (sp2 > 0) {
            std::lock_guard<std::mutex> guard(gatewayLock);
            gatewayNodeid = payload.substring(sp2 + 1);
          }
        }
      } else {
        Serial.printf("LoRaMesher downstream received: %s=%s\n", topicPath.c_str(), payload.c_str());
        frugal_iot.messages->queueIncoming(topicPath, payload, MsgFromLoRaMesher);
      }
    } else { // upstream (not subscribe)
      router->upstreamFrom(source, topicPath, payload, retain, qos);
    }
  }
  // Note packet is deleted by the callback that calls this
}

// Act on what the receive task asked for - see resubscribeRequested in loramesher.h - and let the
// router do its own
void System_LoraMesher::loop() {
  if (resubscribeRequested.exchange(false)) {
    Serial.println(F("LoRaMesher gateway asked for subscriptions, resending"));
    frugal_iot.messages->reQueueSubscriptions();
  }
  // A gateway that has lost MQTT drops the role SYSTEM_LORAMESHER_MQTTWAIT later - checked here, not
  // only in periodically(), as a cycle (10 s or more) is far longer than that
  if (isGateway() && !frugal_iot.mqtt->connected()) {
    checkRole();
  }
  router->expireNodes(SYSTEM_LORAMESHER_NODE_TIMEOUT_MS);
  router->loop();
}

// ========= OUTGOING - UP OR DOWNSTEAM =========

// addGatewayRole is called on receiver during setup, once route tables propogate this should start seeing the gateway
bool System_LoraMesher::findGatewayNode() {
  #ifdef SYSTEM_LORAMESHER_DEBUG
    //Serial.println(F("LoRaMesher - findGatewayNode"));
  #endif
  std::optional<loramesher::RouteEntry> gateway;
  gateway = mesher->GetClosestGateway();
  if (gateway.has_value()) {
    auto newGatewayNodeAddress = gateway.value().destination;
    const uint8_t meshHops = gateway.value().hop_count;
    gatewayMeshHops = meshHops ? meshHops : 1;

      #ifdef SYSTEM_LORAMESHER_DEBUG
        if (gatewayNodeAddress != newGatewayNodeAddress) {
          Serial.print(F("LoRaMesher - setting gateway node to ")); Serial.println(newGatewayNodeAddress, HEX);
        }
      #endif
      gatewayNodeAddress = newGatewayNodeAddress;
      return true;
  } else { // Not found so remove if still think we have one
    if (gatewayNodeAddress != loramesher::kBroadcastAddress) {
      #ifdef SYSTEM_LORAMESHER_DEBUG
        Serial.print(F("LoRaMesher - lost gateway node was ")); Serial.println(gatewayNodeAddress, HEX);
      #endif
      gatewayNodeAddress = loramesher::kBroadcastAddress;
    }
    return false;
  }
}

// Do we have a LoRaMNesher connection to a gateway upstream ? 
// This is used by System_Messages to decide whether to use LoRaMesher (or MQTT)
// Side effect of setting/clearing the gateway
bool System_LoraMesher::connected() {
  #ifdef SYSTEM_LORAMESHER_DEBUG
    /* The outgoing queue only offers a message to LoRaMesher while this is true, and otherwise holds
     * it with no report - so say which half is missing, once each time that changes. Both halves are
     * evaluated here (no short-circuit) so the report is complete; the result is the same.
     */
    const bool gw = findGatewayNode();
    const bool net = in_network();
    static int8_t lastReport = -1;
    const int8_t report = (gw ? 1 : 0) + (net ? 2 : 0);
    if (report != lastReport) {
      lastReport = report;
      Serial.print(F("LoRaMesher upstream: "));
      if (gw && net) {
        Serial.print(F("ready via gateway 0x")); Serial.println(gatewayNodeAddress, HEX);
      } else {
        if (!gw) { Serial.print(F("no gateway in routing table ")); }
        if (!net) {
          Serial.print(F("not in network"));
          if (mesher) {
            Serial.print(F(", state ")); Serial.print(LMstatus[static_cast<int>(mesher->GetNetworkStatus().current_state)]);
          }
        }
        Serial.println(F(" - holding messages in outgoing"));
      }
    }
    return (gw && net);
  #else
    return (findGatewayNode() && in_network()); // Note gateway node appears before we LoRa is fully live
  #endif
}

// Common part to both the router's sendDown and publish (which is upstream)
bool System_LoraMesher::buildAndSend(uint16_t destn, const String &topic, const String &payload, bool retain, int qos) {
  loramesher::Result ready = mesher->IsReadyToSend(destn);
  const bool queueFull = ready && (mesher->GetTxQueueSize() >= SYSTEM_LORAMESHER_TXQUEUE_MAX); // See SYSTEM_LORAMESHER_TXQUEUE_MAX
  #ifdef SYSTEM_LORAMESHER_DEBUG
    static bool lastQueueFull = false; // Report only when it fills, not on every refused message
  #endif
  if (!ready || queueFull) {
    #ifdef SYSTEM_LORAMESHER_DEBUG
      static loramesher::LoraMesherErrorCode lasterrcode = loramesher::LoraMesherErrorCode::kSuccess;
      auto errcode = ready.getErrorCode();
      if (errcode != lasterrcode) {
        lasterrcode = errcode;
        if (!ready) {
          Serial.print("Loramesher Not ready to send to "); Serial.print(destn, HEX); Serial.print(F(" ")); Serial.println(ready.GetErrorMessage().c_str());
        }
      }
      if (queueFull && !lastQueueFull) {
        Serial.println(F("LoRaMesher TX queue full, holding messages in outgoing"));
      }
      lastQueueFull = queueFull;
    #endif
    return false;
  }
  #ifdef SYSTEM_LORAMESHER_DEBUG
    lastQueueFull = false;
  #endif
  // TODO it would be nice to use a structure, but LoraMesher doesnt support a structure with two unknown string lengths
  const std::vector<uint8_t> frame = frameEncode(topic, payload, retain, qos, SYSTEM_LORAMESHER_MAXMESSAGESIZE);
  loramesher::Result send_result = mesher->Send(destn, frame); // Will be broadcast if no node
  if (!send_result) {
    Serial.print("LoRaMesher Failed to send:"); Serial.println(send_result.GetErrorMessage().c_str());
    return false; 
  }
  Serial.printf("LoRaMesher Sent %X %s=%s\n", destn, topic.c_str(), payload.c_str());
  sentPacketCounter++;
  return true;
}

// ========= UPSTREAM  ==================

// This is called by System_MQTT::subscribe or System_MQTT::messageSendInner when have no WiFi 
// but do have LoraMesher
bool System_LoraMesher::publish(const String &topic, const String &payload, bool retain, int qos) {
  if (connected()) {  // Have upstream path
    return buildAndSend(frugal_iot.loramesher->gatewayNodeAddress, topic, payload, retain, qos);
  } else {
    return false; // Leave on queue if no gateway node. (shouldnt happen as should only be called when connected)
  }
}

/* Two refusals:
 *  - A gateway is the mesh's route to MQTT, so it must keep WiFi up and stay awake - whatever power
 *    mode it was built with, since whether a node is a gateway is only found out at runtime (it has
 *    MQTT, see checkRole()). It should be on external power. A gateway in Power_Lora therefore just
 *    runs as if in Power_Loop, and drops back to sleeping if it loses the role.
 *  - LoRaMesher's own light sleep (ExternalSleepBit) only once fully joined. While JOINING the node
 *    does not yet share the network's slot timing, so a slot it takes for a SLEEP slot can be one in
 *    which the network is answering its join - and it was seen to stay in "Join" indefinitely.
 */
bool System_LoraMesher::okToSleep(const unsigned long ms, const uint16_t how) {
  const bool gatewayRefuses = (how & (PauseWiFiBit | LightSleepBit | DeepSleepBit)) && isGateway();
  const bool joiningRefuses = (how & ExternalSleepBit) && !joined();
  return !(gatewayRefuses || joiningRefuses);
}
bool System_LoraMesher::isGateway() {
  if (mesher) {
    return (mesher->GetNodeCapabilities() & loramesher::NodeCapabilities::GATEWAY);
  }
  return false;
}
// Check if we can act as an upstream gateway and if changes update routing tables
// TODO-23 consider interaction of this with sleep modes, when come back from sleep won't have 
// TODO-23 MQTT yet, but also unclear if want a gateway role retained during sleep
LoraMesherMode System_LoraMesher::checkRole() {
  if (mesher) {
    #ifdef SYSTEM_LORAMESHER_DEBUG
      if (frugal_iot.mqtt->connected() && !in_network()) {
        Serial.println(F("LoRaMesher: MQTT connected but not yet in a LoRa network - taking gateway role anyway"));
      }
    #endif
    if (frugal_iot.mqtt->connected() /* && in_network()*/) { // Only marks gateway if both connected and Lora Network running
      lostMQTTat = 0; // Also after a glitch shorter than SYSTEM_LORAMESHER_MQTTWAIT, or the next one would drop the role at once
      if (!isGateway()) {
        #ifdef SYSTEM_LORAMESHER_DEBUG
          Serial.println(F("Adding gateway role"));
        #endif
        mesher->SetNodeCapabilities(loramesher::NodeCapabilities::GATEWAY);
        // This is a workaround, for a bug in LM (April 2026) may not be used once thay bug is fixed
        PromoteToNetworkManager(); // only does this if not already in a network
      }
      return LORAMESHER_GATEWAY;
    } else { // Not connected to MQTT
      // Wait a little while before removing gateway role
      if (!lostMQTTat) { lostMQTTat = millis(); } ; // If just lost gateway then flag when
      if (isGateway() && ((millis() - lostMQTTat) > SYSTEM_LORAMESHER_MQTTWAIT)) {
        #ifdef SYSTEM_LORAMESHER_DEBUG
          Serial.println(F("LoRaMesher removing gateway role as lost MQTT"));
        #endif
        mesher->SetNodeCapabilities(loramesher::NodeCapabilities::NONE);
      }
      return connected() ? LORAMESHER_NODE : LORAMESHER_UNCONNECTED;
    }
  }
  return LORAMESHER_UNCONNECTED;
}
const __FlashStringHelper* System_LoraMesher::checkRoleString() {
  switch (checkRole()) {
    case LORAMESHER_GATEWAY: return T->LoraMesher_Gateway;
    case LORAMESHER_NODE: return T->LoraMesher_Node;
    case LORAMESHER_UNCONNECTED: return T->LoraMesher_Unconnected;
  }
  return F("UNKNOWN");
}

// ========= DOWNSTREAM =================

// The nodes below, when this is a gateway with any; with full, the gateway this node goes up through
void System_LoraMesher::statusLines(Print* out, const bool full) {
  System_Base::statusLines(out, full);
  if (full) {
    String gw = String(gatewayNodeAddress, HEX);
    {
      std::lock_guard<std::mutex> guard(gatewayLock);
      if (gatewayNodeid.length()) {
        gw = gatewayNodeid + " " + gw;
      }
    }
    statusLine(out, "gateway", gw + " cost " + String(gatewayCost) + " hops " + String(gatewayHops) + " lora hops " + String(gatewayMeshHops));
  }
  router->statusLines(out, id);
}

// Messages matching a subscription a node below holds go down to it - see System_Router::dispatch
void System_LoraMesher::dispatch(System_Message &msg) {
  System_Base::dispatch(msg);
  router->dispatch(msg);
}

#endif // ESP32
#endif // SYSTEM_LORAMESHER_WANT
