/* A battery pin with nothing on it - see Sensor_Battery::floating() and its thresholds in battery.h.
 *
 * Unlike the other suites this reads real hardware: run it on a C3 Pico with its battery solder
 * bridge OPEN, so pin 3 floats. With the bridge made, the pin is a real battery and these fail.
 *
 *   pio test -e c3_pico -f test_battery
 */
#include "FrugalTest.h"

System_Frugal frugal_iot("test", "test", "Test", "Frugal-IoT test node");

// readValidateConvertSet() is protected; this is what periodically() does each cycle, on demand
class Battery_Under_Test : public Sensor_Battery {
  public:
    Battery_Under_Test() : Sensor_Battery(3, 2.0) { }
    void read() { readValidateConvertSet(); }
};
Battery_Under_Test* battery;

void setUp() { clearOutgoing(); }
void tearDown() { }

// A floating pin's plain reading wanders between reads, so one pass could pass by luck
#define TRIES 20

void test_floating_pin_reads_as_no_reading() {
  for (int i = 0; i < TRIES; i++) {
    TEST_ASSERT_TRUE(isnan(battery->readValidateConvert()));
    delay(100);
  }
}

void test_floating_pin_publishes_invalid_once() {
  battery->read();
  pump();
  TEST_ASSERT_EQUAL_STRING(IO_PAYLOAD_INVALID, statusValue("battery/battery").c_str());
  clearOutgoing();
  for (int i = 0; i < TRIES; i++) {
    battery->read();
    pump();
  }
  TEST_ASSERT_NULL(published("battery/battery"));
}

// checkLevel() deep sleeps on a low reading - getting past it is the test
void test_check_level_does_not_sleep() {
  for (int i = 0; i < TRIES; i++) {
    frugal_iot.powercontroller->checkLevel();
    delay(100);
  }
  TEST_PASS();
}

void setup() {
  delay(2000); // Let the test runner open the serial port
  UNITY_BEGIN();
  // Before pre_setup(), so its checkLevel() reads this pin as a node's does on every wake
  frugal_iot.sensors->add(frugal_iot.battery = battery = new Battery_Under_Test());
  frugalTestPreSetup();
  frugal_iot.setup();
  pump();

  RUN_TEST(test_floating_pin_reads_as_no_reading);
  RUN_TEST(test_floating_pin_publishes_invalid_once);
  RUN_TEST(test_check_level_does_not_sleep);
  UNITY_END();
}

void loop() {
  frugal_iot.loop(); // Results are in; just keep the node alive, as an idle loop() would trip the watchdog
}
