#pragma once
#include <Arduino.h>

// Drive survey ("noise wardriving"): the radio stops transmitting and sweeps
// every channel; every interval one CSV row goes to the serial port with the
// GPS position, so a log of a drive maps where the band is noisy.
namespace survey {

void start(uint32_t intervalS, bool perChannel);
void stop();
bool active();
void printStatus(Print& out);
void loop();  // main loop

}  // namespace survey
