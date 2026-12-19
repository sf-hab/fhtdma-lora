#pragma once
// Host stub of the NimBLE-Arduino 2.x calls used by src/ble.cpp (syntax check only).
#include <Arduino.h>
#include <string>
namespace NIMBLE_PROPERTY { enum : uint16_t { READ = 2, WRITE_NR = 4, WRITE = 8, NOTIFY = 16 }; }
struct NimBLEConnInfo { uint16_t getConnHandle() const { return 0; } uint16_t getMTU() const { return 23; } };
struct NimBLEAttValue { const uint8_t* data() const { return nullptr; } size_t size() const { return 0; } };
class NimBLEServer;
class NimBLECharacteristic;
class NimBLEServerCallbacks { public: virtual ~NimBLEServerCallbacks() {}
  virtual void onConnect(NimBLEServer*, NimBLEConnInfo&) {}
  virtual void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) {}
  virtual void onMTUChange(uint16_t, NimBLEConnInfo&) {} };
class NimBLECharacteristicCallbacks { public: virtual ~NimBLECharacteristicCallbacks() {}
  virtual void onWrite(NimBLECharacteristic*, NimBLEConnInfo&) {}
  virtual void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t) {} };
class NimBLECharacteristic { public:
  void setCallbacks(NimBLECharacteristicCallbacks*) {}
  const NimBLEAttValue& getValue() const { static NimBLEAttValue v; return v; }
  bool notify(const uint8_t*, size_t, uint16_t = 0xffff) const { return true; } };
class NimBLEService { public:
  NimBLECharacteristic* createCharacteristic(const char*, uint32_t) { return nullptr; }
  bool start() { return true; } };
class NimBLEServer { public:
  void setCallbacks(NimBLEServerCallbacks*, bool = true) {}
  void advertiseOnDisconnect(bool) {}
  NimBLEService* createService(const char*) { return nullptr; }
  bool updateConnParams(uint16_t, uint16_t, uint16_t, uint16_t, uint16_t) { return true; } };
class NimBLEAdvertising { public:
  bool addServiceUUID(const char*) { return true; } void enableScanResponse(bool) {}
  bool setName(const std::string&) { return true; } bool start(uint32_t = 0) { return true; } };
class NimBLEDevice { public:
  static bool init(const std::string&) { return true; } static bool setMTU(uint16_t) { return true; }
  static NimBLEServer* createServer() { return nullptr; } static NimBLEAdvertising* getAdvertising() { return nullptr; } };
