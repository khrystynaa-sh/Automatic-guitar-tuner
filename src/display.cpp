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

static char        lastNoteName[8] = "";
static char        lastNoteSub[24] = "";
static char        lastStatus[24] = "";
static uint16_t    lastStatusColor = 0;

// Each character is 6*size pixels wide, so half of it is 3*size.
static void centerText(const char* s, int y, int size, uint16_t color) {
  tft.setTextSize(size);
  tft.setTextColor(color);
  tft.setCursor(120 - (int)strlen(s) * 3 * size, y);
  tft.print(s);
}

static void resetCache() {
  lastNoteName[0] = '\0';
  lastNoteSub[0] = '\0';
  lastStatus[0] = '\0';
}

static void drawScale(int cents, bool showNeedle, uint16_t color) {
  tft.fillRect(0, 148, 240, 56, COL_BLACK);
  tft.drawFastHLine(10, 176, 220, COL_WHITE);
  for (int c = -50; c <= 50; c += 10) {
    int xx = 120 + c * 22 / 10;
    tft.drawFastVLine(xx, 170, 13, c == 0 ? COL_GREEN : COL_WHITE);
  }
  if (showNeedle) {
    int xx = 120 + constrain(cents, -50, 50) * 22 / 10;
    tft.fillRect(xx - 3, 150, 6, 52, color);
  }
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

void displayHeader(const char* title, const char* subtitle) {
  tft.fillRect(0, 0, 240, 28, COL_BLACK);
  centerText(title, 2, 2, COL_YELLOW);
  centerText(subtitle, 19, 1, COL_GREY);
}

void displayNote(const char* name, const char* sub) {
  if (strcmp(name, lastNoteName) == 0 && strcmp(sub, lastNoteSub) == 0) return;
  tft.fillRect(0, 28, 240, 90, COL_BLACK);
  centerText(name, 32, 7, COL_WHITE);
  centerText(sub, 96, 2, COL_WHITE);
  strncpy(lastNoteName, name, sizeof(lastNoteName) - 1);
  strncpy(lastNoteSub, sub, sizeof(lastNoteSub) - 1);
}

void displayClearNote() {
  tft.fillRect(0, 28, 240, 90, COL_BLACK);
  lastNoteName[0] = '\0';
  lastNoteSub[0] = '\0';
}

void displayReading(float freq, float cents, uint16_t needleColor) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%.1f Hz  %+.0f c", freq, cents);
  tft.fillRect(0, 122, 240, 20, COL_BLACK);
  centerText(buf, 124, 2, COL_WHITE);
  drawScale((int)cents, true, needleColor);
}

void displayStatus(const char* text, uint16_t color) {
  if (color == lastStatusColor && strcmp(text, lastStatus) == 0) return;
  tft.fillRect(0, 210, 240, 22, COL_BLACK);
  centerText(text, 213, 2, color);
  strncpy(lastStatus, text, sizeof(lastStatus) - 1);
  lastStatus[sizeof(lastStatus) - 1] = '\0';
  lastStatusColor = color;
}

void displayIdle(const char* status) {
  tft.fillRect(0, 122, 240, 20, COL_BLACK);
  drawScale(0, false, 0);
  displayStatus(status, COL_WHITE);
}

void displayBattery(int percent, uint16_t color, bool charging) {
  const int y = 232;            // bottom 8 pixel rows of the screen
  tft.fillRect(0, y, 240, 8, COL_BLACK);
  if (percent < 0) { centerText("USB", y, 1, COL_GREY); return; }

  char txt[8];
  snprintf(txt, sizeof(txt), "%d%%", constrain(percent, 0, 100));
  const int iconW = 20, gap = 4;
  int textW = charging ? 7 : (int)strlen(txt) * 6;
  int x = 120 - (iconW + gap + textW) / 2;

  // Battery outline with a small terminal nub on the right.
  tft.drawRect(x, y, 18, 8, COL_WHITE);
  tft.fillRect(x + 18, y + 2, 2, 4, COL_WHITE);
  int fill = constrain(percent, 0, 100) * 14 / 100;
  if (fill > 0) tft.fillRect(x + 2, y + 2, fill, 4, color);

  int tx = x + iconW + gap;
  if (charging) {
    // Lightning bolt made of two triangles.
    tft.fillTriangle(tx + 5, y,     tx + 1, y + 4, tx + 4, y + 4, color);
    tft.fillTriangle(tx + 3, y + 3, tx + 6, y + 3, tx + 2, y + 7, color);
  } else {
    tft.setTextSize(1);
    tft.setTextColor(color);
    tft.setCursor(tx, y);
    tft.print(txt);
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
    int y = 38 + i * 26;   // up to 6 rows above the help text at y = 200
    tft.fillRect(0, y - 2, 240, 20, COL_BLACK);
    snprintf(buf, sizeof(buf), "%c%-6s %s", i == selected ? '>' : ' ', labels[i], values[i]);
    tft.setTextSize(2);
    tft.setTextColor(i == selected ? COL_YELLOW : COL_WHITE);
    tft.setCursor(0, y);
    tft.print(buf);
  }
}

void displayText(const char* s, int y, int size, uint16_t color) {
  centerText(s, y, size, color);
}

void displayFillRect(int x, int y, int w, int h, uint16_t color) {
  tft.fillRect(x, y, w, h, color);
}
