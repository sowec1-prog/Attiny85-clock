#pragma once
#include <Arduino.h>

constexpr uint8_t nextHour(uint8_t hour) {
  return hour < 23 ? static_cast<uint8_t>(hour + 1) : 0;
}

constexpr uint8_t nextMinute(uint8_t minute) {
  return minute < 59 ? static_cast<uint8_t>(minute + 1) : 0;
}

constexpr uint8_t digitSegments(uint8_t digit) {
  return digit == 0 ? 0x3F :
         digit == 1 ? 0x06 :
         digit == 2 ? 0x5B :
         digit == 3 ? 0x4F :
         digit == 4 ? 0x66 :
         digit == 5 ? 0x6D :
         digit == 6 ? 0x7D :
         digit == 7 ? 0x07 :
         digit == 8 ? 0x7F :
         digit == 9 ? 0x6F : 0;
}

constexpr uint8_t segmentChanges(uint8_t oldDigit, uint8_t newDigit) {
  return digitSegments(oldDigit) ^ digitSegments(newDigit);
}

constexpr bool touchDetected(uint16_t sample, uint16_t baseline, uint16_t margin) {
  return sample >= static_cast<uint16_t>(baseline + margin);
}
