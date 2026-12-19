#pragma once
#include <Arduino.h>

// Bluetooth LE terminal: the same terminal as USB, over the Nordic UART Service
// (NUS), for the phone page (Web Bluetooth) or any BLE serial app.
// `set ble on` + reboot starts it; the node advertises as "FH-<mycall>".
// No pairing or PIN (project decision: no authentication for now).
namespace ble {

void begin();     // starts BLE if g_settings.ble is on (once, at boot)
void loop();      // sends queued terminal output as notifications

bool running();
bool connected(); // a client has subscribed to the output

// Terminal output: queued only while a client is subscribed, dropped when full.
void write(const uint8_t* data, size_t len);
// Terminal input typed on the BLE client.
int available();
int read();

void printStatus(Print& out);

}  // namespace ble
