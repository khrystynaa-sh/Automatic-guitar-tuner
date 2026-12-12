// Motor driver for the MG996R 360 (continuous rotation) servo on GPIO10.
//
// Our unit's stop point is far from the nominal 1500 us and drifts with
// supply voltage, so the servo is never held at a "stop" pulse: when idle the
// signal is off (no pulses), which stops it reliably.
// One "step" of motorMove() = MS_PER_STEP of turning at the chosen speed.
#include "motor.h"
#include <Arduino.h>
#include <driver/ledc.h>
#include <esp_timer.h>

static const int SERVO_PIN = 10;

// Calibrated on our servo. Re-check if the servo is replaced.
static const int STOP_US = 925;    // shaft stands still
static const int CW_US   = 625;    // clockwise, moderate speed
static const int CCW_US  = 1225;   // counter-clockwise, moderate speed

static const int MS_PER_STEP = 1;   // motorMove(100) turns for ~100 ms
static const int RAMP_MS     = 40;  // soft start: avoids the current spike that reset the ESP
static const int TICK_MS     = 5;

static const int      PWM_HZ    = 50;
static const int      PERIOD_US = 1000000 / PWM_HZ;
static const int      PWM_BITS  = 14;
static const ledc_mode_t    PWM_MODE    = LEDC_LOW_SPEED_MODE;
static const ledc_timer_t   PWM_TIMER   = LEDC_TIMER_1;
static const ledc_channel_t PWM_CHANNEL = LEDC_CHANNEL_1;

static esp_timer_handle_t timer;
static volatile int32_t   msLeft = 0;
static volatile int       targetUs = STOP_US;
static volatile int32_t   elapsedMs = 0;
static volatile bool      busy = false;
static volatile uint32_t  stoppedAt = 0;

static void writePulse(int us) {
  uint32_t duty = us > 0 ? ((uint32_t)us * (1u << PWM_BITS) + PERIOD_US / 2) / PERIOD_US : 0;
  ledc_set_duty(PWM_MODE, PWM_CHANNEL, duty);
  ledc_update_duty(PWM_MODE, PWM_CHANNEL);
}

static void onTick(void*) {
  if (msLeft <= 0) {
    esp_timer_stop(timer);
    writePulse(0);
    stoppedAt = millis();
    busy = false;
    return;
  }
  elapsedMs = elapsedMs + TICK_MS;
  int us = targetUs;
  if (elapsedMs < RAMP_MS) us = STOP_US + (targetUs - STOP_US) * elapsedMs / RAMP_MS;
  writePulse(us);
  msLeft = msLeft - TICK_MS;
}

void motorInit() {
  ledc_timer_config_t t = {};
  t.speed_mode      = PWM_MODE;
  t.duty_resolution = (ledc_timer_bit_t)PWM_BITS;
  t.timer_num       = PWM_TIMER;
  t.freq_hz         = PWM_HZ;
  t.clk_cfg         = LEDC_AUTO_CLK;
  ESP_ERROR_CHECK(ledc_timer_config(&t));

  ledc_channel_config_t c = {};
  c.gpio_num   = SERVO_PIN;
  c.speed_mode = PWM_MODE;
  c.channel    = PWM_CHANNEL;
  c.intr_type  = LEDC_INTR_DISABLE;
  c.timer_sel  = PWM_TIMER;
  c.duty       = 0;
  c.hpoint     = 0;
  ESP_ERROR_CHECK(ledc_channel_config(&c));

  esp_timer_create_args_t args = {};
  args.callback = onTick;
  args.name = "servo";
  esp_timer_create(&args, &timer);
}

// Positive steps = clockwise. Flip MOTOR_DIR in main.cpp if that loosens the string.
void motorMove(int steps) {
  if (steps == 0) return;
  if (busy) esp_timer_stop(timer);
  targetUs  = (steps > 0) ? CW_US : CCW_US;
  msLeft    = abs(steps) * MS_PER_STEP;
  elapsedMs = 0;
  busy = true;
  writePulse(STOP_US);
  esp_timer_start_periodic(timer, TICK_MS * 1000);
}

void motorStop() {
  msLeft = 0;   // the next tick turns the signal off
}

bool motorBusy() { return busy; }

uint32_t motorStoppedAt() { return stoppedAt; }

void motorWritePulse(int us) { writePulse(us); }

int motorStopUs() { return STOP_US; }
