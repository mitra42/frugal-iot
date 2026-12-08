// Deep Sleep issues: none. Note the group order: actuators, sensors, controls, then system - so a module's own setup() runs before System_Power::setup() calls recover().
/* Frugal-IoT - system_group 
 * 
 * System_Group is a collection of System_Base (which could include other System_Group) and the 
 * main purpose of this class is to allow easy looping through them.
 *
 */

#ifndef SYSTEM_GROUP_H
#define SYSTEM_GROUP_H

#include "system/base.h"
#include "system/io.h"
#include "system/message.h"

class System_Group : public System_Base {
  public:
    std::vector<System_Base*> group;
    System_Group(const char * const id, const char * const name);
    void setup();
    void setup_after_wifi();
    void setup_after_mqtt();
    System_Base* add(System_Base* fb);
    void dispatch(System_Message &msg) override;
    void discover() override;
    void prepare() override;
    void recover() override;
    bool okToSleep(unsigned long ms, uint16_t how) override;
    #ifdef SYSTEM_POWER_DEBUG
      // id of the innermost module that refused, or nullptr - System_Power clears it, asks, reports
      static const char* refusedBy;
    #endif
    #ifdef SYSTEM_FRUGAL_LOOP_DEBUG
      // The slowest single module call since System_Frugal::loop() last reported - see loopReport()
      static unsigned long slowestMs;
      static const char* slowestFn;
      static const char* slowestGroup;
      static const char* slowestMember;
    #endif
    void loop() override;
    void periodically() override;
    void infrequently() override;
    void captiveLines(AsyncResponseStream* response) override;
    void captiveValues(Captive_Values* values, const String& moduleId) override;
    void statusLines(Print* out, bool full) override;
  private:
    void forEach(const char* fnName, void (System_Base::*fn)());
};

#endif //SYSTEM_GROUP_H
