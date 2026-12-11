#include "display.h"
#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define TFT_SCL  16
#define TFT_SDA  15
#define TFT_RST  7
#define TFT_DC   6
#define TFT_CS   5
#define TFT_BL   4

static Adafruit_ST7789 tft(&SPI, TFT_CS, TFT_DC, TFT_RST);

static const char* lastNoteName = nullptr;
static int         lastNoteNum  = -1;
static char        lastStatus[24] = "";
static uint16_t    lastStatusColor = 0;
static char        lastReading[24] = "";
static char        lastChromText[8] = "";

// Each character is 6*size pixels wide, so half of it is 3*size.
static void centerText(const char* s, int y, int size, uint16_t color) {
  tft.setTextSize(size);
  tft.setTextColor(color);
  tft.setCursor(120 - (int)strlen(s) * 3 * size, y);
  tft.print(s);
}

static int      prevNeedleX = -1000;
static uint16_t prevNeedleCol = 0;
static float    dispCents = 0;          // eased value the needle really shows
static bool     scaleDrawn = false;

static void resetCache() {
  lastNoteName = nullptr;
  lastNoteNum = -1;
  lastStatus[0] = '\0';
  lastReading[0] = '\0';
  lastChromText[0] = '\0';
  scaleDrawn = false;
}


static void drawScaleMarks() {
  tft.drawFastHLine(10, 176, 220, COL_WHITE);
  for (int c = -50; c <= 50; c += 10) {
    int xx = 120 + c * 22 / 10;
    tft.drawFastVLine(xx, 170, 13, c == 0 ? COL_GREEN : COL_WHITE);
  }
}

// Only the old and new needle positions are touched, so nothing flickers.
static void drawScale(float cents, bool showNeedle, uint16_t color) {
  if (!scaleDrawn) {
    tft.fillRect(0, 148, 240, 56, COL_BLACK);
    drawScaleMarks();
    scaleDrawn = true;
    prevNeedleX = -1000;
  }
  int xx = -1000;
  if (showNeedle) {
    dispCents += 0.6f * (cents - dispCents);          // ease towards the reading
    xx = 120 + (int)lroundf(constrain(dispCents, -50.0f, 50.0f) * 2.2f);
  }
  if (xx == prevNeedleX && color == prevNeedleCol) return;
  if (prevNeedleX > -1000) {
    tft.fillRect(prevNeedleX - 3, 150, 6, 52, COL_BLACK);
    drawScaleMarks();
  }
  if (showNeedle) tft.fillRect(xx - 3, 150, 6, 52, color);
  prevNeedleX = xx;
  prevNeedleCol = color;
}

void displayInit() {
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(240, 240);
  tft.setSPISpeed(40000000);
  tft.setRotation(2);
  displayClearAll();
}

void displayClearAll() {
  tft.fillScreen(COL_BLACK);
  resetCache();
}

void displayHeader(const char* instrument, const char* tuning, bool manual, bool motorOn) {
  char buf[40];
  tft.fillRect(0, 0, 240, 28, COL_BLACK);
  snprintf(buf, sizeof(buf), "%s  %s", instrument, manual ? "MANUAL" : "AUTO");
  centerText(buf, 2, 2, COL_YELLOW);
  snprintf(buf, sizeof(buf), "%s  |  motor %s", tuning, motorOn ? "ON" : "OFF");
  centerText(buf, 19, 1, COL_GREY);
}

void displayNote(const char* name, int stringNum) {
  if (name == lastNoteName && stringNum == lastNoteNum) return;
  tft.fillRect(0, 28, 240, 90, COL_BLACK);
  centerText(name, 32, 7, COL_WHITE);
  char buf[16];
  snprintf(buf, sizeof(buf), "String %d", stringNum);
  centerText(buf, 96, 2, COL_WHITE);
  lastNoteName = name;
  lastNoteNum = stringNum;
}

void displayClearNote() {
  tft.fillRect(0, 28, 240, 90, COL_BLACK);
  lastNoteName = nullptr;
  lastNoteNum = -1;
}

void displayReading(float freq, float cents, uint16_t needleColor) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%6.1f Hz %+4d c", freq, (int)lroundf(cents));
  if (strcmp(buf, lastReading) != 0) {
    tft.setTextSize(2);
    tft.setTextColor(COL_WHITE, COL_BLACK);       // background colour: no flicker
    tft.setCursor(120 - (int)strlen(buf) * 6, 124);
    tft.print(buf);
    strcpy(lastReading, buf);
  }
  drawScale(cents, true, needleColor);
}

void displayStatus(const char* text, uint16_t color) {
  if (color == lastStatusColor && strcmp(text, lastStatus) == 0) return;
  tft.fillRect(0, 204, 240, 20, COL_BLACK);
  centerText(text, 206, 2, color);
  strncpy(lastStatus, text, sizeof(lastStatus) - 1);
  lastStatus[sizeof(lastStatus) - 1] = '\0';
  lastStatusColor = color;
}

void displayIdle(const char* status) {
  tft.fillRect(0, 122, 240, 20, COL_BLACK);
  lastReading[0] = '\0';
  dispCents = 0;
  drawScale(0, false, 0);
  displayStatus(status, COL_WHITE);
}

// Header for the chromatic mode (no strings, no motor).
void displayHeaderChromatic() {
  tft.fillRect(0, 0, 240, 28, COL_BLACK);
  centerText("CHROMATIC", 2, 2, COL_YELLOW);
  centerText("any note  |  motor OFF", 19, 1, COL_GREY);
}

// Big note like "C#4" (whole screen part between header and reading).
void displayChromNote(const char* text) {
  if (strcmp(text, lastChromText) == 0) return;
  tft.fillRect(0, 28, 240, 90, COL_BLACK);
  centerText(text, 44, 7, COL_WHITE);
  strncpy(lastChromText, text, sizeof(lastChromText) - 1);
  lastChromText[sizeof(lastChromText) - 1] = '\0';
  lastNoteName = nullptr;
}

// Bottom line: battery icon + percent, 2x size so it is readable at a glance.
void displayBattery(int percent, uint16_t color, bool charging) {
  const int y = 224;                      // bottom 16 pixel rows
  tft.fillRect(0, y, 240, 16, COL_BLACK);
  if (percent < 0) { centerText("USB", y + 1, 2, COL_GREY); return; }

  int p = constrain(percent, 0, 100);
  char txt[8];
  snprintf(txt, sizeof(txt), "%d%%", p);
  const int iconW = 34, gap = 8;
  int textW = (int)strlen(txt) * 12 + (charging ? 16 : 0);
  int x = 120 - (iconW + gap + textW) / 2;

  tft.drawRect(x, y + 1, 32, 14, COL_WHITE);          // outline
  tft.fillRect(x + 32, y + 5, 3, 6, COL_WHITE);       // terminal nub
  int fill = p * 26 / 100;
  if (fill > 0) tft.fillRect(x + 3, y + 4, fill, 8, color);

  tft.setTextSize(2);
  tft.setTextColor(color);
  tft.setCursor(x + iconW + gap, y);
  tft.print(txt);
  if (charging) {                                       // lightning bolt after the text
    int bx = x + iconW + gap + (int)strlen(txt) * 12 + 4;
    tft.fillTriangle(bx + 8, y,     bx + 1, y + 9,  bx + 7, y + 9,  COL_GREEN);
    tft.fillTriangle(bx + 5, y + 7, bx + 11, y + 7, bx + 3, y + 15, COL_GREEN);
  }
}

void displayMenuOpen() {
  displayClearAll();
  centerText("SETTINGS", 8, 2, COL_YELLOW);
  centerText("MENU: next item   < > : change", 200, 1, COL_GREY);
  centerText("OK: save and exit", 214, 1, COL_GREY);
}

void displayMenuRows(int selected, const char* const labels[], const char* const values[], int n) {
  char buf[32];
  for (int i = 0; i < n; i++) {
    int y = 44 + i * 30;
    tft.fillRect(0, y - 2, 240, 20, COL_BLACK);
    snprintf(buf, sizeof(buf), "%c%-6s %s", i == selected ? '>' : ' ', labels[i], values[i]);
    tft.setTextSize(2);
    tft.setTextColor(i == selected ? COL_YELLOW : COL_WHITE);
    tft.setCursor(0, y);
    tft.print(buf);
  }
}
