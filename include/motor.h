#pragma once
#include <stdint.h>

// MG996R 360 servo: one "step" = 1 ms of turning (MS_PER_STEP in motor.cpp).
// Only used to size the safety limit in main.cpp.
constexpr int STEPS_PER_REV = 4096;

// Set up the servo PWM and the timer.
void motorInit();

// Turn for `steps` ms (negative = the other direction).
// Returns immediately; a timer drives the servo in the background.
void motorMove(int steps);

// Stop the motor as soon as possible.
void motorStop();

// True while the motor is turning.
bool motorBusy();

// millis() when the motor last stopped.
uint32_t motorStoppedAt();

// Servo test bench only: output a raw pulse width in us (0 = signal off).
// Don't call while motorBusy().
void motorWritePulse(int us);

// Calibrated pulse width at which the shaft stands still (STOP_US).
int motorStopUs();
