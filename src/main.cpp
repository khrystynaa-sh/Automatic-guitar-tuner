#include <Arduino.h>
#include <Preferences.h>
#include "tunings.h"
#include "audio.h"
#include "display.h"
#include "motor.h"
#include "buttons.h"
#include "battery.h"

// ---------- Detection ----------
// Loudness in dBFS: 0 = loudest the mic can record, more negative = quieter.
// The real thresholds are set at startup from the room's noise level.
float thOn  = -55;   // louder than this: a note is playing
float thOff = -65;   // quieter than this: silence
const float NOISE_MARGIN_OFF = 6;    // thOff = noise + 6 dB
const float NOISE_MARGIN_ON  = 14;   // thOn  = noise + 14 dB
const int   CALIBRATE_FRAMES = 25;   // ~1.2 s of silence at startup

// One frame = ~46 ms
const int   CONFIRM_FRAMES = 3;   // same string N frames in a row -> lock it
const int   QUIET_FRAMES   = 6;   // N silent frames -> note has ended
const int   RELOCK_FRAMES  = 5;   // motor off, auto: frames before switching string
const float IN_TUNE_CENTS  = 5;

// ---------- Display ----------
const float    SMOOTH              = 0.35f;
const uint32_t DISPLAY_INTERVAL_MS = 100;

// ---------- Motor tuning loop (calibrate on the real instrument) ----------
const int   MOTOR_DIR          = 1;     // flip to -1 if the motor loosens when it should tighten
const float STEPS_PER_CENT     = 4.0f;  // how far to turn per cent of error
const int   MIN_STEPS          = 16;
const int   MAX_STEPS          = 512;
const int   READINGS_PER_CHECK = 5;     // median of N readings before each correction
const int   IN_TUNE_CHECKS     = 2;     // in tune N checks in a row -> done
const uint32_t SETTLE_MS       = 60;    // extra wait after the motor stops
const int   MAX_ITER           = 30;
const long  MAX_TOTAL_STEPS    = 10L * STEPS_PER_REV;
const float MAX_CORRECT_CENTS  = 700;   // further off than this: don't trust it, don't move
// Other sounds (voice, another string) must not turn the peg. A string under
// the motor only drifts slightly, or shifts by about the last move.
const float JUMP_CENTS         = 30;    // allowed difference from the expected pitch
const int   OTHER_SOUND_FRAMES = 40;    // ~2 s of other sound in a row -> stop
const uint32_t REPLUCK_TIMEOUT_MS = 10000;

// ---------- Battery (INA219) ----------
const uint32_t BATTERY_INTERVAL_MS = 2000;
const uint32_t BATTERY_RECOVER_MS  = 5000;  // ignore voltage for this long after the motor stops
const float    BATT_WARN_V  = 3.60f;   // show the battery line in yellow
const float    BATT_LOW_V   = 3.40f;   // below this the motor is blocked
const float    BATT_OK_V    = 3.50f;   // motor allowed again above this

// ---------- Chromatic mode ----------
// Note "Auto": shows the nearest of the 12 notes, never moves the motor.
// A chosen note (Note + Octave in the menu, < > on the main screen) is tuned
// like a one-string tuning, motor included if it's on.
// Auto search range covers bass E1 (41 Hz) up to about C6.
const float CHROM_MIN_HZ = 35;
const float CHROM_MAX_HZ = 1100;
// Hysteresis: once a note is shown, switch to the neighbour only when the pitch
// is this far from the shown note (not at 50 c), so it doesn't flicker between two.
const float CHROM_SWITCH_CENTS = 60;
const char* const CHROM_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
const int CHROM_OCT_MIN = 1, CHROM_OCT_MAX = 6;   // chosen note: C1 (33 Hz) .. B6 (1976 Hz)
const int CHROM_MIDI_MIN = (CHROM_OCT_MIN + 1) * 12;
const int CHROM_MIDI_MAX = (CHROM_OCT_MAX + 1) * 12 + 11;

const bool DEBUG = true;
const int  DEBUG_EVERY = 4;            // print every Nth frame (~5 lines/s)

// ---------- Settings (saved in flash) ----------
enum Mode : uint8_t { MODE_AUTO, MODE_MANUAL, MODE_CHROMATIC, MODE_COUNT };
const char* const MODE_NAMES[MODE_COUNT] = {"Auto", "Manual", "Chromatic"};
const char* const MODE_TITLES[MODE_COUNT] = {"AUTO", "MANUAL", "CHROMATIC"};

struct Settings {
  uint8_t instr   = 0;
  uint8_t tuning  = 0;
  uint8_t mode    = MODE_AUTO;
  uint8_t motorOn = 1;
  uint8_t string  = 0;   // index into tuning notes, manual mode
  uint8_t chromName = 0; // chromatic target: 0 = Auto, 1..12 = C..B
  uint8_t chromOct  = 3; // chromatic target octave (kept while Note is Auto)
} cfg;

Preferences prefs;

// A chosen chromatic note works as a tuning with a single "string".
Tuning chromTuning = {"Chromatic", 1, {}};

const Instrument& instrument() { return INSTRUMENTS[cfg.instr]; }
const Tuning&     instrTuning(){ return instrument().tunings[cfg.tuning]; }
bool chromatic()               { return cfg.mode == MODE_CHROMATIC; }
bool chromFixed()              { return chromatic() && cfg.chromName > 0; }   // a note is chosen
bool chromAuto()               { return chromatic() && cfg.chromName == 0; }
bool manualMode()              { return cfg.mode == MODE_MANUAL; }
bool fixedTarget()             { return manualMode() || chromFixed(); }      // no string detection
int  fixedIdx()                { return chromFixed() ? 0 : cfg.string; }
bool motorActive()             { return cfg.motorOn && !chromAuto(); }       // never for Auto note
const Tuning&     tuning()     { return chromFixed() ? chromTuning : instrTuning(); }
int  stringNum(int idx)        { return tuning().count - idx; }

int  chromMidi()               { return (cfg.chromOct + 1) * 12 + cfg.chromName - 1; }
int  octaveOf(int midi)        { return midi / 12 - 1; }

void setChromMidi(int midi) {
  midi = constrain(midi, CHROM_MIDI_MIN, CHROM_MIDI_MAX);
  cfg.chromName = midi % 12 + 1;
  cfg.chromOct  = octaveOf(midi);
}

void updateChromTuning() {
  if (cfg.chromName == 0) return;
  int m = chromMidi();
  chromTuning.notes[0] = {CHROM_NAMES[m % 12], (uint8_t)m};
}

void loadSettings() {
  prefs.begin("tuner", false);
  cfg.instr   = prefs.getUChar("instr", 0);
  cfg.tuning  = prefs.getUChar("tuning", 0);
  // "mode" replaced the old "manual" flag (0 = auto, 1 = manual): same values.
  cfg.mode    = prefs.isKey("mode") ? prefs.getUChar("mode", 0) : prefs.getUChar("manual", 0);
  cfg.motorOn = prefs.getUChar("motor", 1);
  cfg.string  = prefs.getUChar("string", 0);
  cfg.chromName = prefs.getUChar("cname", 0);
  cfg.chromOct  = prefs.getUChar("coct", 3);
  if (cfg.instr >= INSTRUMENT_COUNT)       cfg.instr = 0;
  if (cfg.tuning >= instrument().count)    cfg.tuning = 0;
  if (cfg.string >= instrTuning().count)   cfg.string = 0;
  if (cfg.mode >= MODE_COUNT)              cfg.mode = MODE_AUTO;
  if (cfg.chromName > 12)                  cfg.chromName = 0;
  cfg.chromOct = constrain(cfg.chromOct, CHROM_OCT_MIN, CHROM_OCT_MAX);
  cfg.motorOn = cfg.motorOn ? 1 : 0;
}

void saveSettings() {
  prefs.putUChar("instr", cfg.instr);
  prefs.putUChar("tuning", cfg.tuning);
  prefs.putUChar("mode", cfg.mode);
  prefs.putUChar("motor", cfg.motorOn);
  prefs.putUChar("string", cfg.string);
  prefs.putUChar("cname", cfg.chromName);
  prefs.putUChar("coct", cfg.chromOct);
}

void applySettings() {
  updateChromTuning();
  float lo = CHROM_MIN_HZ, hi = CHROM_MAX_HZ;
  if (chromFixed()) {
    // Cover everything the motor may correct (+-MAX_CORRECT_CENTS) plus a margin,
    // so a far-off string isn't read through its harmonic (that would turn the peg the wrong way).
    float f = noteFreq(chromTuning.notes[0]);
    float k = powf(2.0f, MAX_CORRECT_CENTS / 1200.0f);
    lo = f / k * 0.9f;
    hi = f * k * 1.1f;
  } else if (!chromAuto()) {
    lo = 1e9; hi = 0;
    for (int i = 0; i < tuning().count; i++) {
      float f = noteFreq(tuning().notes[i]);
      lo = min(lo, f);
      hi = max(hi, f);
    }
    lo *= 0.8f;
    hi *= 1.4f;
  }
  audioSetRange(lo, hi);
  Serial.printf("Settings: %s / %s / %s / motor %s  (search %.0f-%.0f Hz)\n",
                instrument().name, tuning().name, MODE_TITLES[cfg.mode],
                motorActive() ? "ON" : "OFF", lo, hi);
}

// ---------- Tuning state ----------
enum Phase { IDLE, LOCKED, SETTLE, DONE };
const char* PHASE_NAMES[] = {"IDLE", "LOCKED", "SETTLE", "DONE"};
Phase phase = IDLE;

int   target = -1;                  // locked string index
int   chromNote = -1;               // chromatic mode: MIDI number of the shown note
int   candString = -1, candCount = 0;
int   relockCand = -1, relockCount = 0;
int   quietCount = 0;
uint32_t silentSince = 0;

float smoothCents = 0, smoothF = 0;
bool  haveSmooth = false;
uint32_t lastDraw = 0;

float readings[READINGS_PER_CHECK];
int   nReadings = 0, inTuneChecks = 0, iterations = 0;
long  totalSteps = 0;

float refCents = 0;      // last trusted pitch of the locked string
bool  haveRef = false;
float allowance = 0;     // extra room right after a motor move
int   rejectStreak = 0;  // readings in a row that didn't fit

const char* doneMsg = "";
uint16_t    doneColor = COL_GREEN;

bool inMenu = false;
int  menuItem = 0;

// ---------- Battery ----------
bool     haveBattery = false;
bool     batteryLow  = false;
uint32_t lastBattery = 0;

// Read the INA219 every few seconds and redraw the bottom line.
void updateBattery(bool force) {
  if (!haveBattery) return;
  if (!force && millis() - lastBattery < BATTERY_INTERVAL_MS) return;
  lastBattery = millis();

  // The motor makes the battery voltage dip; it needs a few seconds to recover.
  bool underLoad = motorBusy() || millis() - motorStoppedAt() < BATTERY_RECOVER_MS;
  BatteryInfo b;
  if (!batteryRead(b, underLoad)) return;

  if (!b.onBattery) {
    batteryLow = false;
    displayBattery(-1, COL_GREY, false);
  } else if (b.charging) {
    batteryLow = false;
    displayBattery(100, COL_GREEN, true);
  } else {
    // Voltage sags while the motor runs, so only judge it when idle.
    if (!motorBusy()) {
      if (b.restVolts < BATT_LOW_V)     batteryLow = true;
      else if (b.restVolts > BATT_OK_V) batteryLow = false;
    }
    uint16_t color = COL_GREEN;
    if (batteryLow)                      color = COL_RED;
    else if (b.restVolts < BATT_WARN_V)  color = COL_YELLOW;
    displayBattery(b.percent, color, false);
  }
  if (DEBUG) Serial.printf("Battery: %.3f V (rest %.3f V)  %.1f mA  %d%%%s%s\n",
                           b.volts, b.restVolts, b.mA, b.percent,
                           b.charging ? "  CHARGER" : "", batteryLow ? "  LOW" : "");
}

// ---------- Screens ----------
// Big note name; under it "String N", or the octave for a chosen chromatic note.
void showStringNote(int idx) {
  const Note& n = tuning().notes[idx];
  char sub[16];
  if (chromFixed()) snprintf(sub, sizeof(sub), "Octave %d", octaveOf(n.midi));
  else              snprintf(sub, sizeof(sub), "String %d", stringNum(idx));
  displayNote(n.name, sub);
}

void showIdleScreen() {
  static char buf[24];
  if (chromFixed()) {
    showStringNote(0);
    snprintf(buf, sizeof(buf), "Play %s%d", CHROM_NAMES[chromMidi() % 12], cfg.chromOct);
    displayIdle(buf);
  } else if (manualMode()) {
    showStringNote(cfg.string);
    snprintf(buf, sizeof(buf), "Play string %d", stringNum(cfg.string));
    displayIdle(buf);
  } else {
    displayClearNote();
    displayIdle(chromatic() ? "Play any note" : "Play a string");
  }
}

void drawMainScreen() {
  char title[32], sub[40];
  if (chromFixed()) {
    snprintf(title, sizeof(title), "CHROMATIC  %s%d", CHROM_NAMES[chromMidi() % 12], cfg.chromOct);
    snprintf(sub, sizeof(sub), "%.1f Hz  |  < > note  |  motor %s",
             midiFreq(chromMidi()), cfg.motorOn ? "ON" : "OFF");
  } else if (chromatic()) {
    snprintf(title, sizeof(title), "CHROMATIC");
    snprintf(sub, sizeof(sub), "A4 = 440 Hz  |  motor off");
  } else {
    snprintf(title, sizeof(title), "%s  %s", instrument().name, MODE_TITLES[cfg.mode]);
    snprintf(sub, sizeof(sub), "%s  |  motor %s", tuning().name, cfg.motorOn ? "ON" : "OFF");
  }
  displayClearAll();
  displayHeader(title, sub);
  showIdleScreen();
  updateBattery(true);
}

void resetSession() {
  phase = IDLE;
  target = -1;
  chromNote = -1;
  candString = -1; candCount = 0;
  relockCand = -1; relockCount = 0;
  quietCount = 0; silentSince = 0;
  nReadings = 0; inTuneChecks = 0; iterations = 0; totalSteps = 0;
  haveRef = false; allowance = 0; rejectStreak = 0;
  haveSmooth = false;
  showIdleScreen();
}

void lockTarget(int idx) {
  target = idx;
  phase = LOCKED;
  relockCand = -1; relockCount = 0;
  nReadings = 0; inTuneChecks = 0; iterations = 0; totalSteps = 0;
  haveRef = false; allowance = 0; rejectStreak = 0;
  haveSmooth = false;
  lastDraw = 0;
  const Note& n = tuning().notes[idx];
  Serial.printf("Locked string %d (%s, %.2f Hz), motor %s\n",
                stringNum(idx), n.name, noteFreq(n), cfg.motorOn ? "ON" : "OFF");
}

void finish(const char* msg, uint16_t color) {
  motorStop();
  phase = DONE;
  doneMsg = msg;
  doneColor = color;
  displayStatus(msg, color);
  Serial.printf("Finished: %s after %d moves, %ld steps\n", msg, iterations, totalSteps);
}

// ---------- Menu ----------
const int MENU_ITEMS = 6;
const char* const MENU_LABELS[MENU_ITEMS] = {"Instr", "Tuning", "Mode", "Motor", "Note", "Octave"};

int wrap(int v, int n) { return (v % n + n) % n; }

void drawMenuRows() {
  // Note / Octave only matter in chromatic mode; the motor never runs for an Auto note.
  char oct[4];
  snprintf(oct, sizeof(oct), "%d", cfg.chromOct);
  const char* values[MENU_ITEMS] = {
    instrument().name,
    instrTuning().name,
    MODE_NAMES[cfg.mode],
    chromAuto() ? "- (Auto)" : cfg.motorOn ? "On" : "Off",
    !chromatic() ? "-" : cfg.chromName ? CHROM_NAMES[cfg.chromName - 1] : "Auto",
    chromFixed() ? oct : "-",
  };
  displayMenuRows(menuItem, MENU_LABELS, values, MENU_ITEMS);
}

void changeMenuValue(int delta) {
  switch (menuItem) {
    case 0:
      cfg.instr = wrap(cfg.instr + delta, INSTRUMENT_COUNT);
      cfg.tuning = 0;
      cfg.string = 0;
      break;
    case 1:
      cfg.tuning = wrap(cfg.tuning + delta, instrument().count);
      if (cfg.string >= instrTuning().count) cfg.string = 0;
      break;
    case 2: cfg.mode = wrap(cfg.mode + delta, MODE_COUNT); break;
    case 3: if (!chromAuto()) cfg.motorOn = !cfg.motorOn; break;
    case 4: if (chromatic()) cfg.chromName = wrap(cfg.chromName + delta, 13); break;   // Auto, C..B
    case 5:
      if (chromFixed())
        cfg.chromOct = CHROM_OCT_MIN + wrap(cfg.chromOct - CHROM_OCT_MIN + delta,
                                            CHROM_OCT_MAX - CHROM_OCT_MIN + 1);
      break;
  }
}

void onMenuButton(Button b) {
  switch (b) {
    case BTN_MENU: menuItem = (menuItem + 1) % MENU_ITEMS; drawMenuRows(); break;
    case BTN_PREV: changeMenuValue(-1); drawMenuRows(); break;
    case BTN_NEXT: changeMenuValue(+1); drawMenuRows(); break;
    case BTN_OK:
      motorStop();
      saveSettings();
      applySettings();
      inMenu = false;
      drawMainScreen();
      resetSession();
      break;
    default: break;
  }
}

void onMainButton(Button b) {
  switch (b) {
    case BTN_MENU:
      motorStop();
      inMenu = true;
      menuItem = 0;
      displayMenuOpen();
      drawMenuRows();
      updateBattery(true);
      break;
    case BTN_OK:   // emergency stop
      motorStop();
      if (motorActive() && (phase == LOCKED || phase == SETTLE)) finish("STOPPED", COL_RED);
      break;
    case BTN_PREV:
    case BTN_NEXT: {
      int d = (b == BTN_NEXT) ? 1 : -1;
      if (chromFixed()) {          // one semitone down / up
        motorStop();
        setChromMidi(chromMidi() + d);
        saveSettings();
        applySettings();
        drawMainScreen();
        resetSession();
      } else if (manualMode()) {
        motorStop();
        cfg.string = wrap(cfg.string + d, tuning().count);
        saveSettings();
        resetSession();
      }
      break;
    }
    default: break;
  }
}

void handleButtons() {
  Button b;
  while ((b = buttonsGet()) != BTN_NONE) {
    if (DEBUG) Serial.printf("Button %s\n", buttonName(b));
    if (inMenu) onMenuButton(b);
    else        onMainButton(b);
  }
}

// ---------- Tuning logic ----------
int nearestString(float f) {
  int best = 0;
  float bestC = 1e9;
  for (int i = 0; i < tuning().count; i++) {
    float c = 1200.0f * log2f(f / noteFreq(tuning().notes[i]));
    if (fabsf(c) < fabsf(bestC)) { bestC = c; best = i; }
  }
  return best;
}

float median(const float* v, int n) {
  float t[8];
  for (int i = 0; i < n; i++) t[i] = v[i];
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && t[j - 1] > t[j]; j--) { float s = t[j]; t[j] = t[j - 1]; t[j - 1] = s; }
  return t[n / 2];
}

void showLive(float cents) {
  if (millis() - lastDraw < DISPLAY_INTERVAL_MS) return;
  lastDraw = millis();

  showStringNote(target);
  bool ok = fabsf(smoothCents) < IN_TUNE_CENTS;
  displayReading(smoothF, smoothCents, ok ? COL_GREEN : COL_RED);

  if (phase == DONE)                                        displayStatus(doneMsg, doneColor);
  else if (ok)                                              displayStatus("IN TUNE", COL_GREEN);
  else if (motorActive() && fabsf(cents) > MAX_CORRECT_CENTS) displayStatus("Too far - by hand", COL_RED);
  else if (motorActive())  displayStatus(cents < 0 ? "LOW - tuning up" : "HIGH - tuning dn", COL_RED);
  else                   displayStatus(cents < 0 ? "LOW - tighten" : "HIGH - loosen", COL_RED);
}

// Collect readings; once there are enough, either finish or turn the peg.
void tuningStep(float cents) {
  if (fabsf(cents) > MAX_CORRECT_CENTS) {
    nReadings = 0;
    if (DEBUG) Serial.printf("  %+.0f c is too far for the motor\n", cents);
    return;
  }
  readings[nReadings++] = cents;
  if (nReadings < READINGS_PER_CHECK) return;
  nReadings = 0;

  float m = median(readings, READINGS_PER_CHECK);
  refCents = m;        // trusted pitch for the next readings
  allowance = 0;
  if (fabsf(m) < IN_TUNE_CENTS) {
    if (++inTuneChecks >= IN_TUNE_CHECKS) finish("TUNED!", COL_GREEN);
    return;
  }
  inTuneChecks = 0;

  if (iterations >= MAX_ITER || totalSteps >= MAX_TOTAL_STEPS) {
    finish("LIMIT - stopped", COL_RED);
    return;
  }
  if (batteryLow) {
    finish("Charge battery", COL_RED);
    return;
  }

  int steps = constrain((int)(fabsf(m) * STEPS_PER_CENT), MIN_STEPS, MAX_STEPS);
  int dir = (m < 0 ? 1 : -1) * MOTOR_DIR;   // flat -> tighten, sharp -> loosen
  motorMove(dir * steps);
  // After the move the pitch should shift by about steps / STEPS_PER_CENT.
  // Allow twice that, so STEPS_PER_CENT doesn't have to be exact.
  allowance = 2.0f * steps / STEPS_PER_CENT;
  iterations++;
  totalSteps += steps;
  phase = SETTLE;

  char buf[24];
  snprintf(buf, sizeof(buf), "MOTOR %+d", dir * steps);
  displayStatus(buf, COL_CYAN);
  Serial.printf("  move %d: %+.1f c -> %+d steps\n", iterations, m, dir * steps);
}

// Is this reading the string we are tuning, or some other sound?
bool plausible(float cents) {
  if (!haveRef) {            // first reading after locking is the reference
    refCents = cents;
    haveRef = true;
    return true;
  }
  return fabsf(cents - refCents) <= JUMP_CENTS + allowance;
}

void rejectReading(float f, float cents) {
  if (++rejectStreak == 1) {
    displayStatus("Other sound?", COL_YELLOW);
    Serial.printf("  ignored %.1f Hz (%+.0f c, expected ~%+.0f c)\n", f, cents, refCents);
  }
  if (rejectStreak >= OTHER_SOUND_FRAMES) finish("Other sound", COL_YELLOW);
}

void handleQuiet() {
  if (phase == IDLE) {
    candString = -1; candCount = 0;
    return;
  }
  bool tuningActive = motorActive() && phase == LOCKED;
  if (!tuningActive) {
    if (++quietCount >= QUIET_FRAMES) resetSession();
    return;
  }
  // Note died out before the string was in tune: wait for another pluck.
  if (++quietCount == QUIET_FRAMES) {
    silentSince = millis();
    nReadings = 0;
    displayStatus("Pluck again", COL_YELLOW);
  }
  if (silentSince && millis() - silentSince > REPLUCK_TIMEOUT_MS) resetSession();
}

// ---------- Chromatic mode ----------
void lockChromatic(int midi) {
  chromNote = midi;
  phase = LOCKED;
  relockCand = -1; relockCount = 0;
  haveSmooth = false;
  lastDraw = 0;
}

void showChromatic() {
  if (millis() - lastDraw < DISPLAY_INTERVAL_MS) return;
  lastDraw = millis();

  char sub[16];
  snprintf(sub, sizeof(sub), "Octave %d", chromNote / 12 - 1);
  displayNote(CHROM_NAMES[chromNote % 12], sub);
  bool ok = fabsf(smoothCents) < IN_TUNE_CENTS;
  displayReading(smoothF, smoothCents, ok ? COL_GREEN : COL_RED);
  if (ok) displayStatus("IN TUNE", COL_GREEN);
  else    displayStatus(smoothCents < 0 ? "LOW" : "HIGH", COL_RED);
}

// Show the nearest note of the 12-note scale; never moves the motor.
void processChromatic(float f) {
  quietCount = 0;
  int nearest = (int)lroundf(69 + 12 * log2f(f / 440.0f));

  if (phase == IDLE) {
    if (nearest == candString) candCount++;
    else { candString = nearest; candCount = 1; }
    if (candCount < CONFIRM_FRAMES) return;
    lockChromatic(nearest);
  } else if (nearest != chromNote &&
             fabsf(1200.0f * log2f(f / midiFreq(chromNote))) > CHROM_SWITCH_CENTS) {
    // Another note: switch once it's confirmed for a few frames.
    if (nearest == relockCand) relockCount++;
    else { relockCand = nearest; relockCount = 1; }
    if (relockCount < CONFIRM_FRAMES) return;
    lockChromatic(nearest);
  } else {
    relockCount = 0;
  }

  float cents = 1200.0f * log2f(f / midiFreq(chromNote));
  if (!haveSmooth) { smoothCents = cents; smoothF = f; haveSmooth = true; }
  else {
    smoothCents += SMOOTH * (cents - smoothCents);
    smoothF     += SMOOTH * (f - smoothF);
  }
  showChromatic();
}

void processFrame(const AudioFrame& fr) {
  bool busy = motorBusy();
  if (DEBUG) {
    static int dbg = 0;
    if (++dbg % DEBUG_EVERY == 0)
      Serial.printf("dB:%6.1f  f:%6.1f  clarity:%.2f  phase:%s  target:%d  moves:%d  busy:%d\n",
                    fr.dbfs, fr.freq, fr.clarity, PHASE_NAMES[phase],
                    chromAuto() ? chromNote : target >= 0 ? stringNum(target) : 0, iterations, busy);
  }

  // Ignore audio recorded while the peg was moving: the motor is noisy
  // and the string's pitch was changing.
  if (busy) return;
  if ((int32_t)(fr.t - motorStoppedAt()) < AUDIO_WINDOW_MS + (int32_t)SETTLE_MS) return;

  if (phase == SETTLE) {
    phase = LOCKED;
    nReadings = 0;
    haveSmooth = false;
  }

  // Once a string is locked, keep listening down to the quieter threshold.
  float gate = (phase == IDLE) ? thOn : thOff;
  float f = (fr.dbfs > gate) ? fr.freq : 0;

  if (chromAuto()) {
    if (f > 0)                  processChromatic(f);
    else if (fr.dbfs < thOff)   handleQuiet();
    return;
  }

  if (f > 0) {
    quietCount = 0;
    silentSince = 0;
    int idx = fixedTarget() ? fixedIdx() : nearestString(f);

    if (phase == IDLE) {
      if (idx == candString) candCount++;
      else { candString = idx; candCount = 1; }
      if (candCount < CONFIRM_FRAMES) return;
      lockTarget(idx);
    } else if (!motorActive() && !fixedTarget() && idx != target) {
      // Pure tuner mode: follow the player to another string.
      if (idx == relockCand) relockCount++;
      else { relockCand = idx; relockCount = 1; }
      if (relockCount >= RELOCK_FRAMES) lockTarget(idx);
    } else {
      relockCount = 0;
    }

    float cents = 1200.0f * log2f(f / noteFreq(tuning().notes[target]));

    // While the motor is tuning, a sudden jump is another sound (e.g. a
    // voice), not the string: don't show it and don't turn the peg for it.
    if (motorActive() && phase == LOCKED) {
      if (!plausible(cents)) { rejectReading(f, cents); return; }
      rejectStreak = 0;
    }

    if (!haveSmooth) { smoothCents = cents; smoothF = f; haveSmooth = true; }
    else {
      smoothCents += SMOOTH * (cents - smoothCents);
      smoothF     += SMOOTH * (f - smoothF);
    }
    showLive(cents);

    if (phase == LOCKED && motorActive()) tuningStep(cents);
  } else if (fr.dbfs < thOff) {
    handleQuiet();
  }
}

// Measure the room's background noise and set the thresholds above it.
void calibrateNoise() {
  displayStatus("Quiet please...", COL_YELLOW);
  float db[CALIBRATE_FRAMES];
  int n = 0;
  AudioFrame fr;
  while (n < CALIBRATE_FRAMES) {
    if (audioGetFrame(fr, 200)) db[n++] = fr.dbfs;
  }
  // Sort and take the median, so one bump or click doesn't matter.
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && db[j - 1] > db[j]; j--) { float s = db[j]; db[j] = db[j - 1]; db[j - 1] = s; }
  float noise = db[n / 2];
  thOff = constrain(noise + NOISE_MARGIN_OFF, -75.0f, -45.0f);
  thOn  = constrain(noise + NOISE_MARGIN_ON,  -67.0f, -37.0f);
  Serial.printf("Noise floor %.1f dB -> thresholds: on %.1f, off %.1f\n", noise, thOn, thOff);
}

// ---------- Arduino entry points ----------
void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);   // never stall the program if no one is reading serial
  neopixelWrite(RGB_BUILTIN, 0, 0, 0);   // turn off the onboard RGB LED (GPIO48) and keep its pin driven, so motor noise can't light it
  motorInit();
  displayInit();
  buttonsInit();
  haveBattery = batteryInit();
  loadSettings();
  applySettings();
  drawMainScreen();
  audioInit();
  calibrateNoise();
  resetSession();
  Serial.println("Tuner started");
}

void loop() {
  handleButtons();
  updateBattery(false);

  AudioFrame fr;
  if (!audioGetFrame(fr, 10)) return;   // wait at most 10 ms, then check buttons again
  if (inMenu) return;
  processFrame(fr);
}
