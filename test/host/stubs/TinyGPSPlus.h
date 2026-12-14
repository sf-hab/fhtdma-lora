#pragma once
#include <cstdint>
struct TinyGPSLocation { bool isValid() const; bool isUpdated(); uint32_t age() const; double lat(); double lng(); };
struct TinyGPSDate { bool isValid() const; bool isUpdated(); uint32_t age() const; uint32_t value(); uint16_t year(); uint8_t month(); uint8_t day(); };
struct TinyGPSTime { bool isValid() const; bool isUpdated(); uint32_t age() const; uint32_t value(); uint8_t hour(); uint8_t minute(); uint8_t second(); uint8_t centisecond(); };
struct TinyGPSDecimal { bool isValid() const; bool isUpdated(); uint32_t age() const; int32_t value(); };
struct TinyGPSSpeed : TinyGPSDecimal { double knots(); double mph(); double mps(); double kmph(); };
struct TinyGPSCourse : TinyGPSDecimal { double deg(); };
struct TinyGPSAltitude : TinyGPSDecimal { double meters(); double feet(); };
struct TinyGPSHDOP : TinyGPSDecimal { double hdop(); };
struct TinyGPSInteger { bool isValid() const; bool isUpdated(); uint32_t age() const; uint32_t value(); };
struct TinyGPSPlus { bool encode(char c); TinyGPSLocation location; TinyGPSDate date; TinyGPSTime time; TinyGPSSpeed speed; TinyGPSCourse course;
  TinyGPSAltitude altitude; TinyGPSInteger satellites; TinyGPSHDOP hdop; uint32_t charsProcessed() const; uint32_t sentencesWithFix() const; uint32_t failedChecksum() const; uint32_t passedChecksum() const; };
