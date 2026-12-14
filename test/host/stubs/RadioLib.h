#pragma once
#include <cstdint>
#include <cstddef>
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_NC (-1)
#define RADIOLIB_ITA2 1
typedef unsigned long RadioLibTime_t;
struct Module { Module(int, int, int, int = -1) {} };
// The real setFrequency/startTransmit etc. return int16_t status codes; [[nodiscard]]
// is not on them in RadioLib, so neither here.
struct RadioBase {
  int16_t setFrequency(float); int16_t setOutputPower(int8_t); float getRSSI(bool packet = true); float getSNR();
  int16_t startTransmit(const uint8_t* data, size_t len, uint8_t addr = 0); int16_t finishTransmit();
  int16_t startReceive(); int16_t readData(uint8_t* data, size_t len); size_t getPacketLength(bool update = true);
  RadioLibTime_t getTimeOnAir(size_t len); int16_t standby(); int16_t setBandwidth(float); int16_t setSpreadingFactor(uint8_t);
  void setRfSwitchPins(uint32_t rxEn, uint32_t txEn);
};
struct SX1262 : RadioBase { SX1262(Module*) {}
  int16_t begin(float freq = 434.0, float bw = 125.0, uint8_t sf = 9, uint8_t cr = 7, uint8_t syncWord = 0x12, int8_t power = 10, uint16_t preambleLength = 8, float tcxoVoltage = 1.6, bool useRegulatorLDO = false);
  int16_t beginFSK(float freq = 434.0, float br = 4.8, float freqDev = 5.0, float rxBw = 156.2, int8_t power = 10, uint16_t preambleLength = 16, float tcxoVoltage = 1.6, bool useRegulatorLDO = false);
  int16_t setFrequency(float f, bool skipCalibration); using RadioBase::setFrequency;
  int16_t setCRC(uint8_t len, uint16_t initial = 0x1D0F, uint16_t polynomial = 0x1021, bool inverted = true);
  void setDio1Action(void (*func)(void)); int16_t setDio2AsRfSwitch(bool enable = true); };
struct SX1276 : RadioBase { SX1276(Module*) {}
  int16_t begin(float freq = 434.0, float bw = 125.0, uint8_t sf = 9, uint8_t cr = 7, uint8_t syncWord = 0x12, int8_t power = 10, uint16_t preambleLength = 8, uint8_t gain = 0);
  int16_t beginFSK(float freq = 434.0, float br = 4.8, float freqDev = 5.0, float rxBw = 125.0, int8_t power = 10, uint16_t preambleLength = 16, bool enableOOK = false);
  float getRSSI(bool packet = true, bool skipReceive = false); using RadioBase::getRSSI; int16_t setCRC(bool enable, bool mode = false); void setDio0Action(void (*func)(void), uint32_t dir); };
struct MorseClient { template <class T> MorseClient(T*) {} int16_t begin(float base, uint16_t speed = 20); size_t print(const char*); };
struct RTTYClient { template <class T> RTTYClient(T*) {} int16_t begin(float base, uint32_t shift, uint16_t rate, uint8_t enc = RADIOLIB_ITA2, uint8_t stopBits = 1); void idle(); size_t print(const char*); };
