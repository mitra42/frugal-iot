/*
  Base class for Actuators
*/

#include <Arduino.h>
#include "actuator/actuator.h"
#include "system/message.h"
#include "misc.h" // for shouldBeDefined

Actuator::Actuator(const char * const id, const char * const name) 
: System_SensorActuator(id, name) { } 

void Actuator::setup() {
  powerUp(); // Ensure the device is powered during setup, as Sensor::setup() does
  // There was a comment on Actuator_digial.cpp about reading config AFTER setting up inputs,
  // its not clear why the order matters especially since input->setup is currently null for all IN subclasses
  for (auto &input : inputs) {
    input->setup();
  }
  readConfigFromFS(); // Reads config (matching one of the Inputs) and passes to our dispatch - should be after inputs and outputs setup (probably)
}

void Actuator::act() { } // Can be do nothing or overridden

// Every input sees every message, as in Control::dispatch: a wired input's value comes from another
// module, often on another node, so testing msg.module() == id first meant it never arrived.
// IN::dispatch tests the module itself for set/, and the wiredPath for a wired value. Found in hardware
// check 1 (2026-12-07): until that day's System_Message::parse() fix, a topic on another node with a
// nodeid of the same length parsed as this node's, so wiring to the same module elsewhere (LED to LED)
// worked by accident, and wiring to any other module never did.
void Actuator::dispatch(System_Message &msg) {
    bool changed = false;
    for (auto &input : inputs) {
        if (input->dispatch(msg)) {
            changed = true;
        }
    }
    if (msg.module() == id) {
        System_Base::dispatch(msg);
    }
    if (changed) {
        act();
    }
}
void Actuator::statusLines(Print* out, bool full) {
  System_Base::statusLines(out, full); // Module-level settings first, then the IOs
  for (auto &input : inputs) {
    input->statusLines(out, full);
  }
}

void Actuator::discover() {
  for (auto &input : inputs) {
    input->discover();
  }
}
// See the note in actuator.h. Returns Actuator* so it can be chained onto a group add().
Actuator* Actuator::preserveDuringSleep(bool on) {
  preserve_during_sleep = on;
  return this;
}

// See System_Base::wireFrom - these exist only so a chain keeps the Actuator type
IN* Actuator::defaultInput() {
  return (inputs.size() == 1) ? inputs[0] : nullptr;
}
Actuator* Actuator::wireFrom(System_Base* other) {
  System_Base::wireFrom(other);
  return this;
}
Actuator* Actuator::wireFrom(OUT* out) {
  System_Base::wireFrom(out);
  return this;
}
Actuator* Actuator::wireTo(System_Base* other) {
  System_Base::wireTo(other);
  return this;
}
Actuator* Actuator::wireTo(IN* in) {
  System_Base::wireTo(in);
  return this;
}
