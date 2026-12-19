#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cctype>
#include <cmath>
#include <strings.h>
#include <climits>
#include <algorithm>
#include "freertos/FreeRTOS.h"
#define IRAM_ATTR
#define HIGH 1
#define LOW 0
#define INPUT 1
#define OUTPUT 3
#define INPUT_PULLUP 5
#define INPUT_PULLDOWN 9
#define RISING 1
#define FALLING 2
#define CHANGE 3
#define SERIAL_8N1 0x800001c
#define PI 3.14159265358979
#define DEG_TO_RAD 0.017453292519943295
#define RAD_TO_DEG 57.29577951308232
typedef bool boolean;
typedef uint8_t byte;
template<class T, class L, class H> auto constrain(T x, L l, H h) -> decltype(x + l + h) { return x < l ? l : x > h ? h : x; }
class Print { public:
  virtual ~Print() {}
  virtual size_t write(uint8_t c) { return 1; }
  virtual size_t write(const uint8_t* b, size_t n) { return n; }
  size_t write(const char* s) { return strlen(s); }
  size_t print(const char* s) { return 0; }
  size_t print(char c) { return 0; }
  size_t print(int v, int base = 10) { return 0; }
  size_t print(unsigned v, int base = 10) { return 0; }
  size_t print(long v, int base = 10) { return 0; }
  size_t print(unsigned long v, int base = 10) { return 0; }
  size_t print(double v, int d = 2) { return 0; }
  size_t println(const char* s = "") { return 0; }
  size_t println(int v) { return 0; }
  size_t printf(const char* f, ...) __attribute__((format(printf, 2, 3))) { return 0; }
  virtual void flush() {}
};
class Stream : public Print { public:
  virtual int available() { return 0; } virtual int read() { return -1; } virtual int peek() { return -1; }
  size_t readBytes(uint8_t* b, size_t n) { return 0; }
};
class HardwareSerial : public Stream { public:
  void begin(unsigned long b, uint32_t cfg = SERIAL_8N1, int8_t rx = -1, int8_t tx = -1) {}
  void end() {} void setRxBufferSize(size_t) {} void setTxBufferSize(size_t) {}
  operator bool() { return true; } int availableForWrite() { return 64; }
};
extern HardwareSerial Serial, Serial1, Serial2;
uint32_t millis(); uint32_t micros(); void delay(uint32_t); void delayMicroseconds(uint32_t);
void pinMode(int, int); void digitalWrite(int, int); int digitalRead(int); int analogRead(int);
uint32_t analogReadMilliVolts(int);
void analogReadResolution(int); void analogSetPinAttenuation(int, int);
#define ADC_11db 3
long random(long); long random(long, long); void randomSeed(unsigned long);
void noInterrupts(); void interrupts();
void attachInterrupt(int, void (*)(), int); void detachInterrupt(int);
int digitalPinToInterrupt(int);
bool setCpuFrequencyMhz(uint32_t); uint32_t getCpuFrequencyMhz();
void yield();
uint32_t esp_random();
struct EspClass { uint64_t getEfuseMac(); void restart(); uint32_t getFreeHeap(); uint32_t getMinFreeHeap(); uint32_t getHeapSize(); const char* getChipModel(); uint32_t getFlashChipSize(); };
extern EspClass ESP;
void enableLoopWDT();
float temperatureRead();
void ledcSetup(int, int, int); void ledcAttachPin(int, int); void ledcWrite(int, int);
bool ledcAttach(int, int, int);
#define WRITE_PERI_REG(a, v) ((void)(a), (void)(v))
#define READ_PERI_REG(a) (0)
#define SET_PERI_REG_MASK(a, m) ((void)(a), (void)(m))
#define CLEAR_PERI_REG_MASK(a, m) ((void)(a), (void)(m))
#define digitalPinToGPIONumber(p) (p)
