#pragma once
// Final pin choices. SDA/SCL are tested. The others are proposals:
// check each against the Firebeetle pinout before wiring, then edit here.
// Avoid strapping pins 0, 2, 5, 12, 15.

#define PIN_SDA      21   // MPU-6050 (tested)
#define PIN_SCL      22   // MPU-6050 (tested)
#define PIN_LED      25   // via 220 ohm to GND
#define PIN_BUZZER   26   // optional
#define PIN_BUTTON   27   // to GND, internal pull-up, falling edge = pressed
#define PIN_SCOPE_A  32   // toggled in the timer ISR (optional, needs analyser)
#define PIN_SCOPE_B  33   // toggled at event decision and when LED turns on
