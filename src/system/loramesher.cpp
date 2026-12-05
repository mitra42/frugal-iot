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
#include "misc.h"  // for lprintf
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

// Most messages a gateway holds for nodes it cannot reach yet. Bounded because a node that has gone
// for good (or come back with a new address, see TODO-152A) would otherwise collect them forever.
#ifndef SYSTEM_LORAMESHER_DOWNSTREAM_MAX
  #define SYSTEM_LORAMESHER_DOWNSTREAM_MAX 16
#endif

#ifndef SYSTEM_LORAMESHER_MAXMESSAGESIZE
  #define SYSTEM_LORAMESHER_MAXMESSAGESIZE 128
#endif
#ifndef LORAMESHER_LOG_LEVEL
  #define LORAMESHER_LOG_LEVEL 2 // Warning - set to 1 for Info and 0 for debug
#endif
/* Share of airtime a node may transmit. LoRaMesher's own default is 1%, which with a 100-slot
 * superframe gives a node one TX slot a superframe (~1 minute) - too few for a node's readings. 5% is
 * fine at 915MHz and 433MHz; at 868MHz (Europe) 1% is the legal limit, so the examples' platformio.ini
 * carry a commented-out -D LORA_DUTY_CYCLE=0.01f to uncomment there. It appears to be the network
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
#elif defined(ARDUINO_T_Beam)
  // variants/tbeam/pins_arduino.h defines LORA_SCK/MISO/MOSI/CS/RST/IRQ/IO1; T-Beam uses the SX1276
  #define LORA_RADIO_TYPE loramesher::RadioType::kSx1276
#elif !defined(LORA_CS) || !defined(LORA_IRQ) || !defined(LORA_RADIO_TYPE) || !defined(LORA_IO1) || !defined(LORA_RST) || !defined(LORA_MOSI) || !defined(LORA_MISO)
  #error LORA parameters not defined, but defined SYSTEM_LORAMESHER_WANT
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

#define QOS_DOWNSTREAM 12 // Special value of retain when downstream message (MQTT broker->gateway->LoRa->modules)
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

// =========== MeshSubscription class - only used by LoRaMesher to track subs ====

// TODO-152A Consider timeout of LM subscriptions - since a node may get a different id each time it power cycles, and thus have multiple entries in the gateway's meshsubscription table.
// Resending when the gateway changes or loses them is done - see resubscribeRequested in loramesher.h
MeshSubscription::MeshSubscription(const String topicPath, const uint16_t src) 
: topicPath(topicPath), src(src) {}

// ====== CALLBACKS AND CODE OUTSIDE CLASS =============

#ifdef SYSTEM_LORAMESHER_DEBUG
  // If you want to debug, provide a function in our .ino (or main.cpp) that implements this, 
  // see examples/loramesher/loramesher.ino for an example that writes to OLED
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
loramesher::power::SleepResult OnSleep(const loramesher::power::SleepContext& sc) {
  const bool allow = frugal_iot.powercontroller->externalSleepRequest(sc.sleep_duration_ms);
  #ifdef SYSTEM_POWER_DEBUG
    Serial.printf("LoraMesher sleep rq: ms %" PRIu32 " slot %d messages %d - %s\n",
      sc.sleep_duration_ms, sc.current_slot, sc.has_pending_messages, allow ? "allowed" : "refused");
  #endif
  return loramesher::power::SleepResult{.allow_sleep = allow, .max_sleep_duration_ms = sc.sleep_duration_ms};
}
void OnWakeUp(loramesher::power::PowerState previous_state) {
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
                        LORA_IO1   // DIO1 pin
                        //SCK,MISO,MOSI // Because I dont trust the convolutions in the hal layer of LoRaMesher that I think are going to get the wrong values.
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
              #ifdef SYSTEM_LORAMESHER_SLEEP
                .withPrepareSleepCallback(OnSleep)
                .withWakeUpCallback(OnWakeUp)
              #endif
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
System_LoraMesher::System_LoraMesher()
: System_Base("loramesher", "LoraMesher")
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
#ifndef SYSTEM_LORAMESHER_MQTTWAIT
  #define SYSTEM_LORAMESHER_MQTTWAIT 60000 // Allow it to be down for up to a minute before dropping gateway
#endif

void System_LoraMesher::periodically() {
  const LoraMesherMode role = checkRole(); // Adjust routing tables to reflect if we have a MQTT connection or not
  // Just became a node, or our gateway changed. Either way the gateway may not hold our
  // subscriptions - it is new, or back after going away, or until now we were the gateway ourselves
  // and our subscriptions went straight to MQTT. On first joining after boot this finds none yet
  // sent, as they are still queued, so it does nothing.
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

// The state names the OLED shows. NOT inside SYSTEM_LORAMESHER_DEBUG: control/oled_loramesher.cpp
// uses this for ordinary display, guarded only by ACTUATOR_OLED_WANT && SYSTEM_LORAMESHER_WANT.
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


/*
 * Whether this LoRa address is allowed to have this gateway publish that topic on its behalf.
 *
 * Two questions, both cheap, and neither of which the broker can ask:
 *
 * 1. Is the topic in THIS gateway's own organization and project? Without this, anything in radio
 *    range with the right sync word could have its topics republished anywhere the gateway's own
 *    broker account can reach - which is the whole organization.
 * 2. For a topic in a node's OWN subtree, does the node id match the address that first claimed it?
 *    Node ids come off the air and are self-asserted, so without a binding one transmitter can
 *    publish as another node - forging its readings, or overwriting its retained values.
 *
 * A "set/" topic is exempt from the second check, deliberately: one node commanding another is what
 * a control driving an actuator elsewhere needs, and it is what the broker allows over MQTT too
 * (publishClientSend <org>/+/+/set/#). So this closes forging another node's READINGS and leaves
 * commanding it alone - which is the same line the broker draws.
 *
 * Deliberately NOT checked: that the sender is a node we have heard of. A node's first packet is
 * how we learn it exists, and refusing unknown nodes would mean no node could ever join.
 */
bool System_LoraMesher::relayPermitted(loramesher::AddressType source, const String& topicPath, const String& payload) { // Runs on App_LoRa_Recv
  const String projectTopic = frugal_iot.org + "/" + frugal_iot.project;
  const String prefix = projectTopic + "/";
  String nodeid;
  // The discovery announcement (System_Discovery) is the one topic that is not in a node's subtree:
  // it is org/project itself, with the node id as the payload. It is the same claim as a topic in
  // the subtree, so it goes through the same binding below - with the node id taken from the payload.
  if (topicPath == projectTopic) {
    nodeid = payload;
  } else if (topicPath.startsWith(prefix)) {
    // org/project/nodeid/... - the segment after the prefix
    const String rest = topicPath.substring(prefix.length());
    const int slash = rest.indexOf('/');
    nodeid = (slash < 0) ? rest : rest.substring(0, slash);
    // Commanding another node stays open, as it is over MQTT. Note it does not establish a binding
    // either: a node whose first packet is a "set/" for somebody else must not thereby become them.
    const String afterNode = (slash < 0) ? String() : rest.substring(slash + 1);
    if (afterNode.startsWith("set/")) {
      return true;
    }
  } else {
    Serial.print(F("LoRaMesher refusing to relay outside ")); Serial.print(prefix);
    Serial.print(F(" : ")); Serial.println(topicPath);
    return false;
  }
  if (!nodeid.length()) {
    Serial.print(F("LoRaMesher refusing a topic with no node in it: ")); Serial.println(topicPath);
    return false;
  }
  for (auto &known : meshIdentities) {
    if (known.address == source) {
      if (known.nodeid == nodeid) return true;
      Serial.print(F("LoRaMesher refusing: address ")); Serial.print(source, HEX);
      Serial.print(F(" is ")); Serial.print(known.nodeid);
      Serial.print(F(" but claimed ")); Serial.println(nodeid);
      return false;
    }
    if (known.nodeid == nodeid) {
      // Somebody else already speaks for this node
      Serial.print(F("LoRaMesher refusing: ")); Serial.print(nodeid);
      Serial.print(F(" already belongs to address ")); Serial.println(known.address, HEX);
      return false;
    }
  }
  meshIdentities.push_front({source, nodeid});   // first sight: this address is that node
  Serial.print(F("LoRaMesher: address ")); Serial.print(source, HEX);
  Serial.print(F(" is ")); Serial.println(nodeid);
  return true;
}

// Note that received Packet could be Downstream (from MQTT broker via gateway) 
// or Upstream (from another node)
void System_LoraMesher::processReceivedPacket(loramesher::AddressType source, const std::vector<uint8_t>& data) { // Runs on App_LoRa_Recv
  rcvdPacketCounter++;
  // Three bytes is the shortest packet that can be read at all: qos, retain, and one byte of topic.
  // The old test was (data.size() <= 0), which for an unsigned size only rejects an empty vector -
  // a one-byte packet then read data[1], and a two-byte one took the address of data[2], both past
  // the end. Nothing but the radio decides how long a packet is, so this has to be checked here.
  if ((data.size() > SYSTEM_LORAMESHER_MAXLEGITPACKET) || (data.size() < 3)) {
    Serial.printf("LoRaMesher Received bad packet length=%u\n", (unsigned)data.size());
  } else {
    // Serial.print(F("XXX payloadSize=")); Serial.println(appPacket->payloadSize);
    const uint8_t qos = data[0] - '0';
    const bool downstream = data[0] == ('0'+QOS_DOWNSTREAM);
    const bool retain = data[1] - '0'; // will be 0 or 1
    // buildAndSend writes "%c%c%s:%s" and includes the terminating NUL in what it sends, but these
    // bytes arrived over the air, so nothing guarantees one is present. strchr() and String() both
    // read until they find a NUL, so a packet without one would run off the end of the vector.
    // Copying into a buffer that is terminated here means neither can. The buffer is sized from
    // SYSTEM_LORAMESHER_MAXLEGITPACKET, which the test above has already enforced; it sits on the
    // App_LoRa_Recv task's 4096-byte stack, so raising that setting a long way would need a bigger
    // stack in createReceiveMessages() too.
    char body[SYSTEM_LORAMESHER_MAXLEGITPACKET + 1];
    const size_t bodyLen = data.size() - 2;
    memcpy(body, &data[2], bodyLen);
    body[bodyLen] = '\0';
    String topicPath;
    String payload;

    const char* eq = strchr(body, ':');
    if (eq) {
        topicPath = String(body).substring(0, eq - body);
        payload = eq+1;
    } else { // Shouldnt have this case
        topicPath = body;
        payload = String();
    }
    #ifdef SYSTEM_LORAMESHER_DEBUG
      lastTopicPath = topicPath;
      lastPayload = payload; 
      if (printAppData) printAppData(); // See note above about this being an extern. On App_LoRa_Recv, so draws the OLED off the main task, unlocked
    #endif
    Serial.print(F("LoRaMesher received ")); Serial.print(topicPath); Serial.print(F("=")); Serial.println(payload);

    // How do we tell if this is an message heading upstream (from node to MQTT) or downstream (from MQTT on gateway node or other node via the router)
    // Three cases
    // a: message downstream from Broker: src=gateway dst=thisLeaf 
    // b: message reflected at gateway: src=gateway dst=thisLeaf
    // c: message outgoing to us as gateway: src=anotherLeaf dst=thisLeaf/gateway
    // Cant use src as there may be multiple gateways AND could be message reflected at gateway
    // For now - may change this - use retain=12 (character is '<' on "a" and "b"
    if (topicPath == "subscribe") { // Will always be UPSTREAM
      // The same check as for a publish, on the topic being subscribed to. Without it an off-air
      // "subscribe" makes the gateway read anything its own broker account can reach and relay it
      // back over the radio - the read side of exactly the same hole.
      if (!relayPermitted(source, payload)) {
        return;   // reported by relayPermitted
      }
      Serial.print(F("LoRaMesher forwarding subscription to MQTT ")); Serial.println(payload);
      // Need to remember the subscription before calling subscribe, because there may be retained data returned immediately
      // Nodes resend subscriptions (see resubscribeRequested in loramesher.h), so a repeat is normal,
      // and a second entry would relay every matching message to the node twice.
      {
        std::lock_guard<std::mutex> guard(meshLock); // Released before messages->subscribe, see meshLock
        bool known = false;
        for (auto &sub : meshSubscriptions) {
          if ((sub.src == source) && (sub.topicPath == payload)) {
            known = true;
          }
        }
        if (!known) {
          meshSubscriptions.emplace_front(payload, source);
        }
      }
      frugal_iot.messages->subscribe(payload);  // Should queue for MQTT since we are the gateway
    } else if (downstream) {
      Serial.printf("LoRaMesher downstream received: %s=%s\n", topicPath.c_str(), payload.c_str());
      if (topicPath == "resubscribe") {
        // Only from our own gateway: resending to a different one would not help the one asking
        if (source == gatewayNodeAddress) {
          resubscribeRequested = true; // Acted on in loop(), on the main task
        }
      } else {
        //Serial.print(F("XXX " __FILE__)); Serial.print(F("downstream ")); Serial.println(topicPath);
        frugal_iot.messages->queueIncoming(topicPath, payload, MsgFromLoRaMesher);
      }
    } else { // upstream (not subscribe)
      // This is the one that mattered: without it, anything in radio range could have any topic in
      // the organization republished under the gateway's account - forged readings for any node,
      // commands to any actuator, retained values overwritten.
      if (!relayPermitted(source, topicPath, payload)) {
        return;   // reported by relayPermitted
      }
      Serial.printf("LoRaMesher forwarding to MQTT: %s=%s\n",topicPath.c_str(), payload.c_str());
      frugal_iot.messages->send(topicPath, payload, retain, qos); // Should queue for MQTT since we are the gateway
      // A discovery packet from a node we hold no subscriptions for - so we have lost them, most
      // likely by restarting too briefly for the node to notice. Ask it for them, from loop().
      if (topicPath == frugal_iot.org + "/" + frugal_iot.project) {
        std::lock_guard<std::mutex> guard(meshLock);
        if (!hasMeshSubscription(source)) {
          resubscribePending.push_front(source);
        }
      }
    }
  }
  // Note packet is deleted by the callback that calls this
}

bool System_LoraMesher::hasMeshSubscription(const uint16_t src) { // Runs on App_LoRa_Recv, caller holds meshLock
  bool found = false;
  for (auto &sub : meshSubscriptions) {
    if (sub.src == src) {
      found = true;
    }
  }
  return found;
}

// Act on what the receive task asked for - see resubscribeRequested in loramesher.h
void System_LoraMesher::loop() {
  if (resubscribeRequested.exchange(false)) {
    Serial.println(F("LoRaMesher gateway asked for subscriptions, resending"));
    frugal_iot.messages->reQueueSubscriptions();
  }
  std::forward_list<uint16_t> toAsk;
  {
    std::lock_guard<std::mutex> guard(meshLock);
    toAsk.swap(resubscribePending);
  }
  for (const uint16_t address : toAsk) {
    Serial.print(F("LoRaMesher asking node for subscriptions ")); Serial.println(address, HEX);
    queueDownstream(address, "resubscribe", String());
  }
  sendDownstreamQueued();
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

// Common part to both relayDownstream and publish (which is upstream)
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
  char qos_char = '0' + qos; // 0 1 2 as for MQTT incoming=12
  char retain_char = '0' + retain;
  const uint8_t* stringymessage = lprintf(SYSTEM_LORAMESHER_MAXMESSAGESIZE, "%c%c%s:%s", // Creates new buffer, exolicitly deleted below
    qos_char, retain_char,
    topic.c_str(), payload.c_str());
  size_t msglen = strlen(reinterpret_cast<const char*>(stringymessage))+1; // +1 to include terminating \0
  // Allocate enough memory for the struct + message
  //uint8_t* msg = (uint8_t*) malloc(msglen); // explicitly free-d below
  //DataPacket* dPacket = (DataPacket*) malloc(sizeof(DataPacket) + msglen); // sendPacket wants uint8_t*
  // Copy the string into the message array
  //memcpy(msg, stringymessage, msglen);
  //delete(stringymessage);
  // TODO-189 look at other example for how to send a packet
  // Convert const uint8_t* to std::vector<uint8_t> for mesher->Send()
  // TODO-189 Suggest Jamie overloads Send to take a char* + size as the old one did
  std::vector<uint8_t> messageVector(stringymessage, stringymessage + msglen);
  loramesher::Result send_result = mesher->Send(destn, messageVector); // Will be broadcast if no node
  delete[] stringymessage; // msg is copied into messageVector. delete[]: lprintf allocates with new[]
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
      if (!isGateway()) {
        lostMQTTat = 0;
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

// TODO dispatch (Downstream) currently handles return of false badly (and is only thing that calls this) 
bool System_LoraMesher::relayDownstream(uint16_t destn, const String &topic, const String &payload) {
  return buildAndSend(destn, topic, payload, false, QOS_DOWNSTREAM); // retain=12 gives a ascii character "<"
}

// Catch downstream messages received over WiFi by MQTT and then matching a subscription we know
// Note - this (I think) will catch outgoing messages that also match a subscription. 
void System_LoraMesher::dispatch(System_Message &msg) {
  System_Base::dispatch(msg);
  std::lock_guard<std::mutex> guard(meshLock); // Inside messages' lock - see meshLock for the order
  for (auto &sub : meshSubscriptions) {
    // Find matching subscriptions
    if (match_topic(msg.topicPath, sub.topicPath)) { // Allows for + and # wildcards
      queueDownstream(sub.src, msg.topicPath, msg.payload); // Sent from loop()
    }
  }
}

// Downstream: module => queued. A newer value for a topic still waiting replaces it, as
// System_Messages::sendRemote does upstream, so a slow node gets the latest rather than a backlog.
void System_LoraMesher::queueDownstream(const uint16_t destn, const String &topicPath, const String &payload) {
  bool updated = false;
  for (auto &m : downstream) {
    if ((m.destn == destn) && (m.topicPath == topicPath)) {
      m.payload = payload;
      updated = true;
    }
  }
  if (!updated) {
    if (downstream.size() >= SYSTEM_LORAMESHER_DOWNSTREAM_MAX) {
      Serial.print(F("LoRaMesher downstream queue full, dropping ")); Serial.print(downstream.front().destn, HEX);
      Serial.print(F(" ")); Serial.println(downstream.front().topicPath);
      downstream.pop_front();
    }
    downstream.push_back({destn, topicPath, payload});
  }
}

// Downstream: queued => LoRaMesher. Each gets a turn, so one unreachable node does not hold up the rest.
void System_LoraMesher::sendDownstreamQueued() {
  for (auto it = downstream.begin(); it != downstream.end(); ) {
    if (relayDownstream(it->destn, it->topicPath, it->payload)) {
      it = downstream.erase(it);
    } else {
      ++it;
    }
  }
}

#endif // ESP32
#endif // SYSTEM_LORAMESHER_WANT
