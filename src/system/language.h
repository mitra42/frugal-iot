// Deep Sleep issues: none.
#ifndef SYSTEM_LANGUAGE_H
#define SYSTEM_LANGUAGE_H

// See other #TO_ADD_LANGUAGE
enum Language_t {  Language_EN, Language_FR, Language_SP, Language_DE, Language_NL, Language_ID, Language_HI, LANGUAGE_COUNT };

// TO_ADD_LOCALIZABLE_STRING add each new localizable string here and in each table in language.cpp
struct Texts {
    const __FlashStringHelper
        *code,
        *LanguageName,
        *Language,
        *Project,
        *DeviceName,
        *Description,
        *MQTThostname,
        *CaptivePortal,
        *RESTART,
        *_selected,
        *ConnectToWiFi,
        *WiFiNetwork,
        *SelectOne,
        *Password,
        *SAVE,
        *RestartingPleaseWait,
        *LoraMesher_Gateway,
        *LoraMesher_Node,
        *LoraMesher_Unconnected,
        *SETWIFI,
        *Tare,
        *Calibrate,
        *SettingsUpdated,
        *SoilMoistureTare,
        *CycleTime,
        *WakeTime,
        *Offset,
        *DeviceTime,
        *SetTimeFromBrowser,
        *TimeNotSet,
        *OneWireProbe,
        *OneWireUnbound,
        *Back, // Control_Menu's implicit last row when nothing is wired to its back input
        *Uplink, // Captive portal: the way this node reaches the broker - MQTT, ESP-NOW, LoRaMesher
        *Scale, // Sensor_Pulse: units per pulse, e.g. mm of rain per tip
        *Server, // Captive portal: where this node enrols and fetches OTA - frugal_iot/server
        *Auto, *Production, *Other // The Server choices
        ;
};

extern Texts* T;  // Will be set to current language so strings accessed as e.g. T->DeviceName
extern Texts* TT[LANGUAGE_COUNT]; // Should only need accessing in system_captive.h

#endif