#pragma once
#include <stdint.h>

// RGB565 colours
constexpr uint16_t COL_BLACK  = 0x0000;
constexpr uint16_t COL_WHITE  = 0xFFFF;
constexpr uint16_t COL_RED    = 0xF800;
constexpr uint16_t COL_GREEN  = 0x07E0;
constexpr uint16_t COL_YELLOW = 0xFFE0;
constexpr uint16_t COL_CYAN   = 0x07FF;
constexpr uint16_t COL_GREY   = 0xC618;

void displayInit();
void displayClearAll();

// Top two lines: a big title (e.g. instrument + mode) and a small line under it.
void displayHeader(const char* title, const char* subtitle);

// Big note name and a smaller line under it ("String 6", "Octave 4").
// Only redraws if something changed.
void displayNote(const char* name, const char* sub);
void displayClearNote();

// "110.2 Hz  +3 c" line plus the needle scale.
void displayReading(float freq, float cents, uint16_t needleColor);

// Bottom status line. Only redraws if the text or colour changed.
void displayStatus(const char* text, uint16_t color);

// Empty scale (no needle) and a status message.
void displayIdle(const char* status);

// Small battery icon at the very bottom: fill level + "81%", or a lightning
// bolt while charging. percent < 0 shows "USB" (no battery).
void displayBattery(int percent, uint16_t color, bool charging);

// Settings menu: call Open once, then Rows whenever something changes.
void displayMenuOpen();
void displayMenuRows(int selected, const char* const labels[], const char* const values[], int n);

// Generic drawing helpers (used by the servo test program).
void displayText(const char* s, int y, int size, uint16_t color);   // centred
void displayFillRect(int x, int y, int w, int h, uint16_t color);
