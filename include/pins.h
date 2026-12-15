#pragma once
// Final pin choices, all checked against the FireBeetle pinout and working.
// Avoid strapping pins 0, 2, 5, 12, 15.

#define PIN_SDA      21   // MPU-6050 (tested)
#define PIN_SCL      22   // MPU-6050 (tested)
#define PIN_LED      25   // via 220 ohm to GND
#define PIN_BUZZER   26   // optional
#define PIN_BUTTON   27   // to GND, internal pull-up, falling edge = pressed
// Logic-analyser timing pins. A: timer tick, toggles every 5 ms.
// B: one edge per event, at trigger() entry.
#define PIN_SCOPE_A  18
#define PIN_SCOPE_B  19
