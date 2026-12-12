// Servo test bench for the MG996R 360° (continuous rotation).
// Built only by the "servo-test" PlatformIO environment (instead of main.cpp).
// The servo pin, PWM setup and calibrated stop point come from motor.cpp.
//
// On the 360° version the pulse width sets speed and direction, not an angle:
// at the stop point the shaft stands still, further away from it = faster.
//
// Buttons:  < / >  pulse width down / up by the current step
//           MENU   step size: 1 / 10 / 100 us
//           OK     signal ON / OFF (OFF = no pulses at all, the servo goes limp)
//
// Terminal (115200 baud), on either board connector:
//   "USB"  connector = native USB (Serial)
//   "UART" connector = UART0 through the USB-UART chip (Serial0, GPIO43 TX / GPIO44 RX)
// Type "h" + Enter for the command list.

#include <Arduino.h>
#include <stdarg.h>
#include "motor.h"
#include "display.h"
#include "buttons.h"

const int PERIOD_US = 20000;    // 50 Hz, as set up in motor.cpp
const int US_MIN    = 0;        // no limits: anything from 0 to the whole period (0..100% duty)
const int US_MAX    = PERIOD_US;
const int RAMP_US   = 100;      // bigger jumps are ramped, so the current spike can't reset the ESP
const int RAMP_MAX_STEPS = 10;  // ramp takes at most 10 x 20 ms
const int RAMP_STEP_MS = 20;    // one PWM period per ramp step
const int STEP_MAX  = PERIOD_US;

const int MENU_STEPS[] = {1, 10, 100};
const int MENU_STEP_COUNT = sizeof(MENU_STEPS) / sizeof(MENU_STEPS[0]);

int  stopUs;                    // calibrated stop point from motor.cpp
int  pulseUs;
int  outputUs = 0;              // what is on the pin right now (0 = no signal)
bool outputOn = false;          // start with no signal, so the servo can't move at boot
int  stepUs   = 10;

// ---------- Terminal output (both ports) ----------
void out(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print(buf);
  Serial0.print(buf);
}

void printStatus() {
  out("Servo: %d us (stop %+d us)  step %d us  signal %s\n", pulseUs, pulseUs - stopUs,
      stepUs, outputOn ? "ON" : "OFF");
}

void printHelp() {
  out("\nCommands (press Enter after each):\n"
      "  1100      set pulse width to 1100 us and turn the signal on\n"
      "  + / -     pulse up / down by the step (works without Enter; '+++' = 3 steps)\n"
      "  s 25      set step to 25 us (1..%d)\n"
      "  c         back to the stop point (%d us)\n"
      "  on / off  signal on / off      o = toggle\n"
      "  x         emergency stop: signal off\n"
      "  ?         show status          h = this help\n"
      "Pulse range %d..%d us (0..100%% duty), 0 = no pulses.\n\n", STEP_MAX, stopUs, US_MIN, US_MAX);
}

// ---------- Output ----------
void writeOutput(int us) {
  motorWritePulse(us);
  outputUs = us;
}

// Move the pin to the wanted pulse, in small steps if the change is big.
void applyOutput() {
  int target = outputOn ? pulseUs : 0;
  if (target != 0) {
    int from = outputUs ? outputUs : stopUs;   // turning on: start from standstill
    int n = min(abs(target - from) / RAMP_US, RAMP_MAX_STEPS);
    for (int i = 1; i <= n; i++) {
      writeOutput(from + (target - from) * i / (n + 1));
      delay(RAMP_STEP_MS);
    }
  }
  writeOutput(target);
  printStatus();
}

// ---------- Screen ----------
const int BAR_X = 20, BAR_W = 200, BAR_Y = 146, BAR_H = 22;

// The bar only shows the usual servo range; values outside it stick to the edge.
const int BAR_MIN = 500, BAR_MAX = 2500;
int usToX(int us) { return BAR_X + (constrain(us, BAR_MIN, BAR_MAX) - BAR_MIN) * (BAR_W - 1) / (BAR_MAX - BAR_MIN); }

void drawStatic() {
  displayClearAll();
  displayText("SERVO TEST", 4, 2, COL_YELLOW);
  char buf[32];
  snprintf(buf, sizeof(buf), "MG996R 360  |  stop %d us", stopUs);
  displayText(buf, 22, 1, COL_GREY);
  displayText("< > -/+   MENU step   OK on/off", 232, 1, COL_GREY);
}

void drawValues() {
  char buf[32];
  uint16_t numColor = outputOn ? COL_WHITE : COL_GREY;

  // Pulse width, big
  displayFillRect(0, 40, 240, 44, COL_BLACK);
  snprintf(buf, sizeof(buf), "%dus", pulseUs);
  displayText(buf, 42, 5, numColor);

  // Offset from the stop point and duty cycle
  displayFillRect(0, 92, 240, 46, COL_BLACK);
  int off = pulseUs - stopUs;
  if (off == 0) snprintf(buf, sizeof(buf), "STOP");
  else          snprintf(buf, sizeof(buf), "stop %+d us", off);
  displayText(buf, 94, 2, numColor);
  snprintf(buf, sizeof(buf), "duty %.2f%%   period %d ms", pulseUs * 100.0f / PERIOD_US,
           PERIOD_US / 1000);
  displayText(buf, 118, 1, COL_GREY);

  // Bar: 500..2500 us, ticks every 500 us, green line = stop point,
  // filled from the stop point to the current value.
  displayFillRect(0, BAR_Y - 4, 240, BAR_H + 8, COL_BLACK);
  displayFillRect(BAR_X, BAR_Y, BAR_W, 1, COL_WHITE);
  displayFillRect(BAR_X, BAR_Y + BAR_H - 1, BAR_W, 1, COL_WHITE);
  displayFillRect(BAR_X, BAR_Y, 1, BAR_H, COL_WHITE);
  displayFillRect(BAR_X + BAR_W - 1, BAR_Y, 1, BAR_H, COL_WHITE);
  for (int us = 1000; us < BAR_MAX; us += 500) displayFillRect(usToX(us), BAR_Y - 4, 1, 4, COL_WHITE);
  int x0 = usToX(stopUs), x1 = usToX(pulseUs);
  if (x1 != x0) displayFillRect(min(x0, x1), BAR_Y + 3, abs(x1 - x0), BAR_H - 6,
                                outputOn ? COL_CYAN : COL_GREY);
  displayFillRect(x0, BAR_Y - 4, 1, BAR_H + 8, COL_GREEN);

  // Step size
  displayFillRect(0, 180, 240, 18, COL_BLACK);
  snprintf(buf, sizeof(buf), "step %d us", stepUs);
  displayText(buf, 181, 2, COL_YELLOW);

  displayStatus(outputOn ? "SIGNAL ON" : "SIGNAL OFF", outputOn ? COL_GREEN : COL_RED);
}

void update() {
  applyOutput();
  drawValues();
}

void setPulse(int us) {
  pulseUs = constrain(us, US_MIN, US_MAX);
  update();
}

void setSignal(bool on) {
  outputOn = on;
  update();
}

// ---------- Buttons ----------
void nextMenuStep() {
  int i = 0;
  while (i < MENU_STEP_COUNT && MENU_STEPS[i] <= stepUs) i++;   // next bigger preset, or wrap
  stepUs = MENU_STEPS[i % MENU_STEP_COUNT];
  drawValues();
  printStatus();
}

void handleButtons() {
  Button b;
  while ((b = buttonsGet()) != BTN_NONE) {
    switch (b) {
      case BTN_PREV: setPulse(pulseUs - stepUs); break;
      case BTN_NEXT: setPulse(pulseUs + stepUs); break;
      case BTN_MENU: nextMenuStep(); break;
      case BTN_OK:   setSignal(!outputOn); break;
      default: break;
    }
  }
}

// ---------- Terminal input ----------
void runCommand(char* s) {
  while (*s == ' ') s++;
  for (char* p = s; *p; p++) *p = tolower(*p);

  if (isdigit((unsigned char)s[0])) {
    outputOn = true;
    setPulse(atoi(s));
  } else if (s[0] == '+' || s[0] == '-') {
    int n = 0;
    for (char* p = s; *p == s[0]; p++) n++;
    setPulse(pulseUs + (s[0] == '+' ? n : -n) * stepUs);
  } else if (s[0] == 's') {
    int v = atoi(s + 1);
    if (v < 1 || v > STEP_MAX) { out("Step must be 1..%d, e.g. \"s 25\"\n", STEP_MAX); return; }
    stepUs = v;
    drawValues();
    printStatus();
  } else if (strcmp(s, "c") == 0)                       setPulse(stopUs);
  else if (strcmp(s, "on") == 0)                        setSignal(true);
  else if (strcmp(s, "off") == 0 || strcmp(s, "x") == 0) setSignal(false);
  else if (strcmp(s, "o") == 0)                         setSignal(!outputOn);
  else if (strcmp(s, "?") == 0)                         printStatus();
  else if (strcmp(s, "h") == 0 || strcmp(s, "help") == 0) printHelp();
  else out("Unknown command \"%s\" - type h for help\n", s);
}

// One line buffer per port. '+' / '-' typed at the start of an empty line act
// immediately, so in a terminal that sends each key at once you can just tap them.
struct LineInput {
  Stream& port;
  char    line[24];
  int     len;
};

void handleInput(LineInput& in) {
  while (in.port.available()) {
    char ch = in.port.read();
    if (ch == '\r' || ch == '\n') {
      in.line[in.len] = '\0';
      if (in.len > 0) runCommand(in.line);
      in.len = 0;
    } else if (in.len == 0 && (ch == '+' || ch == '-')) {
      setPulse(pulseUs + (ch == '+' ? stepUs : -stepUs));
    } else if (ch == 8 || ch == 127) {           // backspace
      if (in.len > 0) in.len--;
    } else if (in.len < (int)sizeof(in.line) - 1) {
      in.line[in.len++] = ch;
    }
  }
}

LineInput usbIn  = {Serial,  {0}, 0};
LineInput uartIn = {Serial0, {0}, 0};

// ---------- Arduino entry points ----------
void setup() {
  motorInit();               // first, so the servo pin is held low (no pulses) from the start
  stopUs  = motorStopUs();
  pulseUs = stopUs;
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  Serial0.begin(115200);
  neopixelWrite(RGB_BUILTIN, 0, 0, 0);   // onboard RGB LED off (motor noise can light it)
  displayInit();
  buttonsInit();
  drawStatic();
  update();
  out("Servo test started. Signal is OFF.\n");
  printHelp();
}

void loop() {
  handleButtons();
  handleInput(usbIn);
  handleInput(uartIn);
  delay(10);
}
