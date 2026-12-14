#pragma once
#include <cstdint>
enum OLEDDISPLAY_GEOMETRY { GEOMETRY_128_64, GEOMETRY_128_32 };
enum HW_I2C { I2C_ONE, I2C_TWO };
enum OLEDDISPLAY_TEXT_ALIGNMENT { TEXT_ALIGN_LEFT, TEXT_ALIGN_RIGHT, TEXT_ALIGN_CENTER };
extern const uint8_t ArialMT_Plain_10[];
struct SSD1306Wire { SSD1306Wire(uint8_t, int, int, OLEDDISPLAY_GEOMETRY = GEOMETRY_128_64, HW_I2C = I2C_ONE, long = 700000) {}
  bool init(); void clear(); void display(); void displayOff(); void displayOn(); void flipScreenVertically(); void setFont(const uint8_t*);
  void setTextAlignment(OLEDDISPLAY_TEXT_ALIGNMENT); uint16_t drawString(int16_t, int16_t, const char*); };
