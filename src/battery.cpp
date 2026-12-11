#include "battery.h"
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_INA219.h>

#define INA_SDA 9
#define INA_SCL 14

// On our board the battery is wired to VIN- (current reads negative while
// discharging). Set to false if VIN+ goes to the battery instead.
static const bool  BATTERY_ON_VIN_MINUS = true;

// TOTAL series resistance between the cell and the INA219 reading point:
// cell + DW01/FS8205A MOSFETs + slide switch + wires/joints. It is much more
// than the cell alone. Measure it (see README/notes): R = (Vidle - Vload) / (Iload - Iidle).
// This is only the starting value: it is refined automatically each time the
// servo runs (voltage dip / current rise), see batteryRead().
static const float INTERNAL_OHMS = 0.40f;
static float ohms = INTERNAL_OHMS;
static const float SMOOTH        = 0.3f;   // voltage smoothing between reads

// Calibration for OUR battery: voltage when full, with the charger unplugged
// (the "rest" value in the Serial Monitor).
// Old LP5467100: 3.86 V. New LP434778: a fully charged cell rests at ~4.15-4.20 V.
// Re-measure: charge until the green/blue LED, unplug the charger, wait ~1 min,
// read "rest" in the Serial Monitor and put it here.
static const float BATTERY_FULL_V  = 4.15f;
static const float BATTERY_EMPTY_V = 3.30f;

// A plugged-in charger pushes the voltage above what the battery alone
// reaches. Above FULL + ON: charger detected; below FULL + OFF: unplugged.
// If the charging icon misbehaves with a new battery, set CHARGER_DETECT to false.
// A TP4056 charges only up to 4.20 V, so with a full-voltage of ~4.15 V the
// "charger plugged in" voltage threshold can't work. We charge with the switch
// off anyway, so detection is disabled.
static const bool  CHARGER_DETECT   = false;
static const float CHARGER_ON_V     = 0.10f;
static const float CHARGER_OFF_V    = 0.05f;

static Adafruit_INA219 ina;   // default I2C address 0x40
static bool  found = false;
static float smoothV = 0;       // voltage, only from readings without motor load
static float idleMA = 0;        // current at those readings
static bool  charging = false;
static int   shownPercent = -1; // what we report
static uint32_t upSince = 0;    // when the estimate first stayed above the shown value
static const uint32_t WARMUP_MS    = 15000; // after boot the shown value follows the estimate freely
static const uint32_t RISE_EVERY_MS = 30000; // afterwards it may rise 1% per this time

// Typical single-cell LiPo curve at rest (voltage -> %), for a new cell
// that charges to 4.20 V. It is stretched to fit BATTERY_FULL_V.
static const float CURVE_V[] = {3.30f, 3.50f, 3.60f, 3.65f, 3.70f, 3.75f, 3.80f, 3.90f, 4.00f, 4.10f, 4.20f};
static const int   CURVE_P[] = {0,     4,     10,    18,    28,    38,    48,    63,    78,    90,    100};
static const int   CURVE_N   = sizeof(CURVE_V) / sizeof(CURVE_V[0]);

static int percentFromVolts(float v) {
  // Map our battery's empty..full range onto the typical 3.30..4.20 V curve.
  v = CURVE_V[0] + (v - BATTERY_EMPTY_V) * (CURVE_V[CURVE_N - 1] - CURVE_V[0]) /
                                           (BATTERY_FULL_V - BATTERY_EMPTY_V);
  if (v <= CURVE_V[0]) return 0;
  if (v >= CURVE_V[CURVE_N - 1]) return 100;
  for (int i = 1; i < CURVE_N; i++) {
    if (v < CURVE_V[i]) {
      float t = (v - CURVE_V[i - 1]) / (CURVE_V[i] - CURVE_V[i - 1]);
      return (int)(CURVE_P[i - 1] + t * (CURVE_P[i] - CURVE_P[i - 1]) + 0.5f);
    }
  }
  return 100;
}

bool batteryInit() {
  Wire.setPins(INA_SDA, INA_SCL);
  found = ina.begin(&Wire);
  if (found) ina.setCalibration_32V_1A();   // up to ~1.3 A, 0.04 mA resolution
  Serial.println(found ? "INA219 found" : "INA219 not found - battery info disabled");
  return found;
}

bool batteryRead(BatteryInfo& out, bool underLoad) {
  if (!found) return false;
  float bus   = ina.getBusVoltage_V();               // voltage at VIN-
  float shunt = ina.getShuntVoltage_mV() / 1000.0f;  // VIN+ minus VIN-
  float mA    = ina.getCurrent_mA();

  float v;
  if (BATTERY_ON_VIN_MINUS) { v = bus;         mA = -mA; }
  else                      { v = bus + shunt;           }

  // The motor makes the voltage dip for a while; keep the last calm value.
  if (smoothV == 0)    { smoothV = v; idleMA = mA; }
  else if (!underLoad) { smoothV += SMOOTH * (v - smoothV); idleMA = mA; }

  // Learn the real series resistance from the servo: during a turn the current
  // jumps and the voltage dips; R = dV / dI against the calm values.
  if (underLoad && smoothV > 0 && !charging) {
    float dI = (fabsf(mA) - fabsf(idleMA)) / 1000.0f;
    if (dI > 0.3f) {
      float r = (smoothV - v) / dI;
      if (r > 0.1f && r < 1.5f) ohms += 0.2f * (r - ohms);
    }
  }

  if (CHARGER_DETECT) {
    if (v > BATTERY_FULL_V + CHARGER_ON_V)             charging = true;   // raw v: react at once
    else if (smoothV < BATTERY_FULL_V + CHARGER_OFF_V) charging = false;
  }

  // The steady load (board + display + DC-DC) still sags the voltage;
  // adding |I|*R gives roughly the voltage at rest. fabsf: works whichever way
  // the INA219 is wired.
  float rest = smoothV + (fabsf(idleMA) / 1000.0f) * ohms;
  int   p    = percentFromVolts(rest);

  // The first seconds after power-on are unreliable (DC-DC start-up, display,
  // smoothing not settled), so just follow the estimate then. After that the
  // value falls at once, but rises only slowly: a real battery doesn't get
  // fuller, a rise is voltage recovering after load. This also corrects a bad
  // first reading instead of latching it forever.
  if (charging || shownPercent < 0 || millis() < WARMUP_MS) {
    shownPercent = p;
    upSince = 0;
  } else if (p < shownPercent) {
    shownPercent = p;
    upSince = 0;
  } else if (p > shownPercent && !underLoad) {
    if (upSince == 0) upSince = millis();
    else if (millis() - upSince >= RISE_EVERY_MS) { shownPercent++; upSince = millis(); }
  } else {
    upSince = 0;
  }

  out.volts     = smoothV;
  out.mA        = mA;
  out.onBattery = smoothV > 2.5f;
  out.charging  = charging;
  out.restVolts = rest;
  out.percent   = shownPercent;
  return true;
}
