#include "ble.h"
#include "settings.h"
#include <NimBLEDevice.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"

// Nordic UART Service: RX = phone writes to the node, TX = node notifies the phone.
#define NUS_SERVICE "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define NUS_RX      "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define NUS_TX      "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

namespace ble {

static const size_t TX_BUF = 8192;  // a full `help` listing fits
static const size_t RX_BUF = 512;

static bool s_running = false;
// One client at a time: advertising stops while connected and restarts on disconnect.
static volatile bool s_subscribed = false;  // the client listens to TX
static volatile bool s_flush = false;       // drop queued output (client gone), done in loop()
static volatile uint16_t s_mtu = 23;
static NimBLECharacteristic* s_tx = nullptr;
static StreamBufferHandle_t s_txBuf = nullptr, s_rxBuf = nullptr;
static SemaphoreHandle_t s_txLock = nullptr;  // printAsync can come from more than one task
static uint8_t s_pend[244];                   // a chunk the stack had no room for, sent next loop
static size_t s_pendLen = 0;
static uint32_t s_dropped = 0, s_connects = 0;
static char s_name[16];

class ServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* srv, NimBLEConnInfo& info) override {
    s_connects++;
    // Faster connection interval while someone is connected (7.5-30 ms): terminal output keeps up.
    srv->updateConnParams(info.getConnHandle(), 6, 24, 0, 400);
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override {
    s_subscribed = false;  // advertising restarts by itself (advertiseOnDisconnect)
    s_flush = true;
  }
  void onMTUChange(uint16_t mtu, NimBLEConnInfo&) override { s_mtu = mtu; }
};

class TxCb : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo& info, uint16_t subValue) override {
    s_subscribed = subValue & 1;
    if (s_subscribed) s_mtu = info.getMTU();
    else s_flush = true;
  }
};

class RxCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
    const NimBLEAttValue& v = c->getValue();
    if (v.size()) xStreamBufferSend(s_rxBuf, v.data(), v.size(), 0);
  }
};

static ServerCb s_serverCb;
static TxCb s_txCb;
static RxCb s_rxCb;

void begin() {
  if (!g_settings.ble || s_running) return;
  s_txBuf = xStreamBufferCreate(TX_BUF, 1);
  s_rxBuf = xStreamBufferCreate(RX_BUF, 1);
  s_txLock = xSemaphoreCreateMutex();
  if (!s_txBuf || !s_rxBuf || !s_txLock) return;
  snprintf(s_name, sizeof(s_name), "FH-%s", g_settings.name[0] ? g_settings.name : "node");
  if (!NimBLEDevice::init(s_name)) return;
  NimBLEDevice::setMTU(247);
  NimBLEServer* srv = NimBLEDevice::createServer();
  srv->setCallbacks(&s_serverCb);
  srv->advertiseOnDisconnect(true);
  NimBLEService* svc = srv->createService(NUS_SERVICE);
  s_tx = svc->createCharacteristic(NUS_TX, NIMBLE_PROPERTY::NOTIFY);
  s_tx->setCallbacks(&s_txCb);
  NimBLECharacteristic* rx = svc->createCharacteristic(NUS_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(&s_rxCb);
  svc->start();
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(NUS_SERVICE);  // service in the advertisement, name in the scan response
  adv->enableScanResponse(true);
  adv->setName(s_name);
  s_running = adv->start();
}

bool running() { return s_running; }
bool connected() { return s_running && s_subscribed; }

void write(const uint8_t* data, size_t len) {
  if (!connected() || !len) return;
  if (xSemaphoreTake(s_txLock, pdMS_TO_TICKS(5)) != pdTRUE) {
    s_dropped += len;
    return;
  }
  size_t room = xStreamBufferSpacesAvailable(s_txBuf);
  if (room < len) s_dropped += len - room;  // never block the main loop for the phone
  if (room) xStreamBufferSend(s_txBuf, data, len < room ? len : room, 0);
  xSemaphoreGive(s_txLock);
}

int available() { return s_running ? (int)xStreamBufferBytesAvailable(s_rxBuf) : 0; }

int read() {
  uint8_t c;
  if (s_running && xStreamBufferReceive(s_rxBuf, &c, 1, 0) == 1) return c;
  return -1;
}

void loop() {
  if (s_flush) {
    s_flush = false;
    if (xSemaphoreTake(s_txLock, pdMS_TO_TICKS(5)) == pdTRUE) {
      xStreamBufferReset(s_txBuf);
      s_pendLen = 0;
      xSemaphoreGive(s_txLock);
    }
  }
  if (!connected()) return;
  size_t chunk = s_mtu > 3 ? s_mtu - 3 : 20;
  if (chunk > sizeof(s_pend)) chunk = sizeof(s_pend);
  // A few notifications per pass: enough for a long listing within a second or two,
  // short enough not to hold up the loop.
  for (int i = 0; i < 6; i++) {
    if (!s_pendLen) s_pendLen = xStreamBufferReceive(s_txBuf, s_pend, chunk, 0);
    if (!s_pendLen) return;
    if (!s_tx->notify(s_pend, s_pendLen)) return;  // stack busy: try this chunk again next pass
    s_pendLen = 0;
  }
}

void printStatus(Print& out) {
  if (!g_settings.ble) {
    out.print("Bluetooth: off (set ble on, then reboot)\r\n");
  } else if (!s_running) {
    out.print("Bluetooth: on, but did not start (reboot to apply, or out of memory)\r\n");
  } else {
    out.printf("Bluetooth: %s, %s, MTU %u, %lu connects, %lu bytes dropped\r\n", s_name,
               s_subscribed ? "client connected" : "advertising", (unsigned)s_mtu, (unsigned long)s_connects,
               (unsigned long)s_dropped);
  }
}

}  // namespace ble
