#include <Arduino.h>
#include <avr/pgmspace.h>
#include <stdint.h>

#include "attiny_clock.h"
#include "clock_logic.h"
#include "worker_frames_20.h"

static_assert(nextHour(23) == 0, "Hour adjustment must wrap after 23");
static_assert(nextMinute(59) == 0, "Minute adjustment must wrap after 59");
static_assert(segmentChanges(0, 8) == 0x40, "Only the middle segment changes from 0 to 8");
static_assert(touchDetected(100, 50, 40), "Touch above baseline margin must be detected");
static_assert(!touchDetected(89, 50, 40), "Signal below touch margin must not trigger");
static_assert(WORKER_WIDTH == 20 && WORKER_HEIGHT == 20, "Worker must remain 20x20");
static_assert(WORKER_FRAME_BYTES == 60, "20x20 XBM frames use 3 bytes per row");

namespace {
constexpr uint8_t kDisplayAddress = 0x3C;
constexpr uint8_t kSdaBit = _BV(PB0);       // DIP pin 5
constexpr uint8_t kSclBit = _BV(PB2);       // DIP pin 7
constexpr uint8_t kHourTouchBit = _BV(PB3); // DIP pin 2
constexpr uint8_t kMinuteTouchBit = _BV(PB4); // DIP pin 3
constexpr uint8_t kBuzzerPin = 1;            // PB1, DIP pin 6
constexpr uint8_t kMinimumTouchMargin = 6;
constexpr uint16_t kTouchTimeoutLoops = 500;
constexpr uint32_t kMinuteMs = 60000UL;
constexpr uint16_t kWorkerFrameMs = WORKER_FRAME_MS;
constexpr uint8_t kGroundY = 44;
constexpr uint8_t kWorkerMaxX = 108;
constexpr uint8_t kFrameIntervalMs = 140;
constexpr uint16_t kTouchFirstRepeatMs = 550;
constexpr uint16_t kTouchRepeatMs = 180;
constexpr uint16_t kChimeOnMs = 120;
constexpr uint16_t kChimeOffMs = 180;
constexpr uint16_t kChimeFrequency = 2000;

// One 128-byte page is enough; a full 1024-byte framebuffer cannot fit in SRAM.
uint8_t gPageBuffer[128];
uint8_t gCurrentPage = 0;

struct TouchKey {
  uint16_t baseline;
  uint32_t repeatAt;
  bool held;
};

TouchKey gHourTouch = {0, 0, false};
TouchKey gMinuteTouch = {0, 0, false};
uint8_t gHour = 12;
uint8_t gMinute = 0;
uint8_t gShownSegments[4] = {0, 0, 0, 0};
uint8_t gTargetSegments[4] = {0, 0, 0, 0};
uint32_t gLastMinuteMs = 0;
uint32_t gLastFrameMs = 0;
uint32_t gLastWorkerMs = 0;
int16_t gWorkerX = 2;
uint8_t gWorkerY = kGroundY;
int8_t gWorkerDirection = 1;
bool gWorkerFacingLeft = false;
bool gWorkerTaskActive = false;
uint8_t gWorkerState = 0;
uint8_t gWorkerPhase = 0;
uint8_t gRepairDigit = 0;
uint8_t gRepairBit = 0;
uint8_t gLadderX = 0;
uint8_t gWorkerTargetX = 0;
uint8_t gWorkerTargetY = 0;
uint8_t gRepairTicks = 0;
uint8_t gChimePips = 0;
bool gChimeActive = false;
bool gChimeOn = false;
uint32_t gChimeDeadline = 0;

enum WorkerState : uint8_t {
  kWorkerPatrol = 0,
  kWorkerWalkToLadder,
  kWorkerClimbUp,
  kWorkerRepair,
  kWorkerClimbDown
};

constexpr uint8_t digitX(uint8_t digit) {
  return digit == 0 ? 3 : digit == 1 ? 26 : digit == 2 ? 74 : 97;
}

constexpr uint8_t segmentCenterY(uint8_t segment) {
  return segment == 0 ? 3 :
         segment == 1 ? 9 :
         segment == 2 ? 20 :
         segment == 3 ? 27 :
         segment == 4 ? 20 :
         segment == 5 ? 9 : 15;
}

void i2cPullLow(uint8_t bit) {
  PORTB &= static_cast<uint8_t>(~bit);
  DDRB |= bit;
}

void i2cRelease(uint8_t bit) {
  PORTB &= static_cast<uint8_t>(~bit);  // release to external pull-up
  DDRB &= static_cast<uint8_t>(~bit);
}

void i2cStart() {
  i2cRelease(kSdaBit);
  i2cRelease(kSclBit);
  delayMicroseconds(3);
  i2cPullLow(kSdaBit);
  delayMicroseconds(3);
  i2cPullLow(kSclBit);
}

void i2cStop() {
  i2cPullLow(kSdaBit);
  delayMicroseconds(2);
  i2cRelease(kSclBit);
  delayMicroseconds(3);
  i2cRelease(kSdaBit);
  delayMicroseconds(3);
}

void i2cWrite(uint8_t value) {
  for (uint8_t bit = 0; bit < 8; ++bit) {
    if (value & 0x80U) {
      i2cRelease(kSdaBit);
    } else {
      i2cPullLow(kSdaBit);
    }
    delayMicroseconds(1);
    i2cRelease(kSclBit);
    delayMicroseconds(2);
    i2cPullLow(kSclBit);
    value <<= 1;
  }
  i2cRelease(kSdaBit);  // ignore ACK; this is a write-only display bus
  i2cRelease(kSclBit);
  delayMicroseconds(2);
  i2cPullLow(kSclBit);
}

void sendCommands(const uint8_t *commands, uint8_t count) {
  i2cStart();
  i2cWrite(static_cast<uint8_t>(kDisplayAddress << 1));
  i2cWrite(0x00);
  for (uint8_t i = 0; i < count; ++i) {
    i2cWrite(pgm_read_byte(commands + i));
  }
  i2cStop();
}

void initDisplay() {
  static const uint8_t initSequence[] PROGMEM = {
      0xAE,       // display off
      0xD5, 0x80, // clock divider
      0xA8, 0x3F, // multiplex ratio: 1/64
      0xD3, 0x00, // display offset
      0x40,       // start line
      0xAD, 0x8B, // SH1106 internal DC-DC
      0xA1,       // segment remap
      0xC8,       // COM scan direction
      0xDA, 0x12, // COM pins
      0x81, 0x7F, // contrast
      0xD9, 0x22, // pre-charge
      0xDB, 0x35, // VCOM deselect
      0xA4,       // follow RAM
      0xA6,       // normal display
      0xAF        // display on
  };
  i2cRelease(kSdaBit);
  i2cRelease(kSclBit);
  delay(40);
  sendCommands(initSequence, sizeof(initSequence));
}

void selectPage(uint8_t page) {
  i2cStart();
  i2cWrite(static_cast<uint8_t>(kDisplayAddress << 1));
  i2cWrite(0x00);
  i2cWrite(static_cast<uint8_t>(0xB0U | page));
  i2cWrite(0x02); // SH1106 132-column RAM offset for a 128-pixel panel
  i2cWrite(0x10);
  i2cStop();
}

void sendPage() {
  i2cStart();
  i2cWrite(static_cast<uint8_t>(kDisplayAddress << 1));
  i2cWrite(0x40);
  for (uint8_t x = 0; x < sizeof(gPageBuffer); ++x) {
    i2cWrite(gPageBuffer[x]);
  }
  i2cStop();
}

void clearPage() {
  for (uint8_t x = 0; x < sizeof(gPageBuffer); ++x) gPageBuffer[x] = 0;
}

void drawPixel(int16_t x, int16_t y) {
  if (x < 0 || x >= 128 || y < 0 || y >= 64 || (y >> 3) != gCurrentPage) return;
  gPageBuffer[x] |= static_cast<uint8_t>(1U << (y & 7));
}

void fillRect(int16_t x, int16_t y, uint8_t width, uint8_t height) {
  for (uint8_t yy = 0; yy < height; ++yy) {
    for (uint8_t xx = 0; xx < width; ++xx) drawPixel(x + xx, y + yy);
  }
}

void drawHLine(int16_t x, int16_t y, uint8_t length) {
  for (uint8_t i = 0; i < length; ++i) drawPixel(x + i, y);
}

void drawVLine(int16_t x, int16_t y, uint8_t length) {
  for (uint8_t i = 0; i < length; ++i) drawPixel(x, y + i);
}

uint16_t measureTouch(uint8_t bitMask) {
  // Each wire is an electrode with a 1 MOhm pull-down to GND.
  DDRB |= bitMask;
  PORTB |= bitMask;
  delayMicroseconds(3);

  DDRB &= static_cast<uint8_t>(~bitMask);
  PORTB &= static_cast<uint8_t>(~bitMask);  // leave the input without pull-up
  uint16_t count = 0;
  while ((PINB & bitMask) && count < kTouchTimeoutLoops) ++count;

  DDRB |= bitMask;
  PORTB &= static_cast<uint8_t>(~bitMask);
  delayMicroseconds(3);
  DDRB &= static_cast<uint8_t>(~bitMask);
  return count;
}

uint16_t calibrateTouch(uint8_t bitMask) {
  uint32_t total = 0;
  for (uint8_t i = 0; i < 12; ++i) total += measureTouch(bitMask);
  return static_cast<uint16_t>(total / 12U);
}

uint16_t touchMargin(const TouchKey &key) {
  return static_cast<uint16_t>(key.baseline / 2U + kMinimumTouchMargin);
}

void refreshTargetSegments() {
  gTargetSegments[0] = digitSegments(gHour / 10U);
  gTargetSegments[1] = digitSegments(gHour % 10U);
  gTargetSegments[2] = digitSegments(gMinute / 10U);
  gTargetSegments[3] = digitSegments(gMinute % 10U);
}

bool findPendingRepair() {
  for (uint8_t digit = 0; digit < 4; ++digit) {
    const uint8_t changed = gShownSegments[digit] ^ gTargetSegments[digit];
    if (changed == 0) continue;
    for (uint8_t segment = 0; segment < 7; ++segment) {
      const uint8_t bit = static_cast<uint8_t>(1U << segment);
      if ((changed & bit) == 0) continue;
      gRepairDigit = digit;
      gRepairBit = bit;
      gLadderX = static_cast<uint8_t>(digitX(digit) + 10U);
      gWorkerTargetX = digitX(digit);
      const uint8_t centerY = segmentCenterY(segment);
      gWorkerTargetY = centerY > 10 ? static_cast<uint8_t>(centerY - 10U) : 0;
      gWorkerFacingLeft = gWorkerX > gWorkerTargetX;
      gWorkerTaskActive = true;
      gWorkerState = kWorkerWalkToLadder;
      gRepairTicks = 0;
      return true;
    }
  }
  gWorkerTaskActive = false;
  gWorkerState = kWorkerPatrol;
  gWorkerY = kGroundY;
  return false;
}

void refreshClockTargets() {
  refreshTargetSegments();
  if (!gWorkerTaskActive) findPendingRepair();
}

void adjustClock(bool adjustHour, uint32_t now) {
  if (adjustHour) {
    gHour = nextHour(gHour);
  } else {
    gMinute = nextMinute(gMinute);
  }
  gLastMinuteMs = now;
  refreshClockTargets();
}

void startHourlyChime(uint32_t now) {
  uint8_t count = static_cast<uint8_t>(gHour % 12U);
  if (count == 0) count = 12;
  gChimePips = count;
  gChimeActive = true;
  gChimeOn = false;
  gChimeDeadline = now;
}

void updateClock(uint32_t now) {
  while (static_cast<uint32_t>(now - gLastMinuteMs) >= kMinuteMs) {
    gLastMinuteMs += kMinuteMs;
    ++gMinute;
    if (gMinute >= 60) {
      gMinute = 0;
      gHour = nextHour(gHour);
      startHourlyChime(now);
    }
    refreshClockTargets();
  }
}

void updateChime(uint32_t now) {
  if (!gChimeActive || static_cast<int32_t>(now - gChimeDeadline) < 0) return;
  if (gChimeOn) {
    noTone(kBuzzerPin);
    gChimeOn = false;
    gChimeDeadline = now + kChimeOffMs;
  } else if (gChimePips > 0) {
    tone(kBuzzerPin, kChimeFrequency);
    --gChimePips;
    gChimeOn = true;
    gChimeDeadline = now + kChimeOnMs;
  } else {
    noTone(kBuzzerPin);
    gChimeActive = false;
  }
}

void scanTouch(TouchKey &key, uint8_t bitMask, bool adjustHour, uint32_t now) {
  const uint16_t sample = measureTouch(bitMask);
  const bool pressed = touchDetected(sample, key.baseline, touchMargin(key));
  if (!pressed) {
    if (sample < key.baseline) {
      key.baseline = sample;
    } else {
      key.baseline = static_cast<uint16_t>(key.baseline + (sample - key.baseline) / 16U);
    }
    key.held = false;
    return;
  }
  if (!key.held) {
    key.held = true;
    key.repeatAt = now + kTouchFirstRepeatMs;
    adjustClock(adjustHour, now);
  } else if (static_cast<int32_t>(now - key.repeatAt) >= 0) {
    key.repeatAt = now + kTouchRepeatMs;
    adjustClock(adjustHour, now);
  }
}

void drawDigit(uint8_t x, uint8_t y, uint8_t mask) {
  // Separate bars intentionally leave dark pixels between adjacent segments.
  if (mask & _BV(0)) fillRect(x + 4, y + 2, 12, 2);   // A
  if (mask & _BV(1)) fillRect(x + 16, y + 5, 2, 8);  // B
  if (mask & _BV(2)) fillRect(x + 16, y + 17, 2, 8); // C
  if (mask & _BV(3)) fillRect(x + 4, y + 26, 12, 2); // D
  if (mask & _BV(4)) fillRect(x + 2, y + 17, 2, 8);  // E
  if (mask & _BV(5)) fillRect(x + 2, y + 5, 2, 8);   // F
  if (mask & _BV(6)) fillRect(x + 4, y + 14, 12, 2); // G
}

void drawLadder() {
  if (!gWorkerTaskActive) return;
  const uint8_t top = static_cast<uint8_t>(gWorkerTargetY + 9U);
  drawVLine(gLadderX - 3, top, static_cast<uint8_t>(64U - top));
  drawVLine(gLadderX + 3, top, static_cast<uint8_t>(64U - top));
  for (uint8_t y = top + 3; y < 62; y += 5) drawHLine(gLadderX - 3, y, 7);
}

void drawWorkerSprite() {
  uint8_t frame;
  if (gWorkerState == kWorkerRepair) {
    frame = static_cast<uint8_t>(WORKER_WORK_BASE + (gWorkerPhase & 3U));
  } else {
    const uint8_t base = gWorkerFacingLeft ? WORKER_WALK_LEFT_BASE : WORKER_WALK_RIGHT_BASE;
    frame = static_cast<uint8_t>(base + (gWorkerPhase & 3U));
  }

  const uint8_t *bitmap = workerFrames[frame];
  for (uint8_t y = 0; y < WORKER_HEIGHT; ++y) {
    const uint8_t row = static_cast<uint8_t>(y * WORKER_ROW_BYTES);
    for (uint8_t x = 0; x < WORKER_WIDTH; ++x) {
      const uint8_t packed = pgm_read_byte(bitmap + row + (x >> 3));
      if (packed & static_cast<uint8_t>(1U << (x & 7U))) drawPixel(gWorkerX + x, gWorkerY + y);
    }
  }
}

void renderCurrentPage(uint32_t now) {
  drawDigit(digitX(0), 0, gShownSegments[0]);
  drawDigit(digitX(1), 0, gShownSegments[1]);
  drawDigit(digitX(2), 0, gShownSegments[2]);
  drawDigit(digitX(3), 0, gShownSegments[3]);
  if (((now / 500UL) & 1U) == 0) {
    fillRect(62, 8, 3, 3);
    fillRect(62, 21, 3, 3);
  }
  drawLadder();
  drawWorkerSprite();
}

void drawScreen(uint32_t now) {
  for (gCurrentPage = 0; gCurrentPage < 8; ++gCurrentPage) {
    clearPage();
    renderCurrentPage(now);
    selectPage(gCurrentPage);
    sendPage();
  }
}

void advanceWorker(uint32_t now) {
  if (static_cast<uint32_t>(now - gLastWorkerMs) < kWorkerFrameMs) return;
  gLastWorkerMs = now;
  gWorkerPhase = static_cast<uint8_t>((gWorkerPhase + 1U) & 3U);

  switch (gWorkerState) {
    case kWorkerPatrol:
      if (findPendingRepair()) return;
      if (gWorkerX <= 0) gWorkerDirection = 1;
      if (gWorkerX >= kWorkerMaxX) gWorkerDirection = -1;
      gWorkerX += static_cast<int16_t>(gWorkerDirection) * 2;
      gWorkerFacingLeft = gWorkerDirection < 0;
      break;

    case kWorkerWalkToLadder:
      if (gWorkerX < gWorkerTargetX) {
        gWorkerX += 2;
        gWorkerFacingLeft = false;
      } else if (gWorkerX > gWorkerTargetX) {
        gWorkerX -= 2;
        gWorkerFacingLeft = true;
      } else {
        gWorkerState = kWorkerClimbUp;
      }
      break;

    case kWorkerClimbUp:
      if (gWorkerY > gWorkerTargetY) {
        gWorkerY = gWorkerY > gWorkerTargetY + 1U ? gWorkerY - 2U : gWorkerTargetY;
      } else {
        gWorkerState = kWorkerRepair;
        gRepairTicks = 0;
      }
      break;

    case kWorkerRepair:
      if (++gRepairTicks >= 4) {
        const uint8_t difference = gShownSegments[gRepairDigit] ^ gTargetSegments[gRepairDigit];
        if (difference & gRepairBit) {
          if (gTargetSegments[gRepairDigit] & gRepairBit) {
            gShownSegments[gRepairDigit] |= gRepairBit;
          } else {
            gShownSegments[gRepairDigit] &= static_cast<uint8_t>(~gRepairBit);
          }
        }
        gWorkerState = kWorkerClimbDown;
      }
      break;

    case kWorkerClimbDown:
      if (gWorkerY < kGroundY) {
        gWorkerY = gWorkerY + 1U < kGroundY ? gWorkerY + 2U : kGroundY;
      } else {
        gWorkerTaskActive = false;
        findPendingRepair();
      }
      break;
  }
}

void calibrateTouchInputs() {
  DDRB &= static_cast<uint8_t>(~(kHourTouchBit | kMinuteTouchBit));
  PORTB &= static_cast<uint8_t>(~(kHourTouchBit | kMinuteTouchBit));
  gHourTouch.baseline = calibrateTouch(kHourTouchBit);
  gMinuteTouch.baseline = calibrateTouch(kMinuteTouchBit);
}
}  // namespace

void attinyClockSetup() {
  pinMode(kBuzzerPin, OUTPUT);
  digitalWrite(kBuzzerPin, LOW);
  initDisplay();
  calibrateTouchInputs();
  gLastMinuteMs = millis();
  gLastWorkerMs = gLastMinuteMs;
  refreshTargetSegments();
  for (uint8_t i = 0; i < 4; ++i) gShownSegments[i] = gTargetSegments[i];
  drawScreen(gLastMinuteMs);
}

void attinyClockLoop() {
  const uint32_t now = millis();
  scanTouch(gHourTouch, kHourTouchBit, true, now);
  scanTouch(gMinuteTouch, kMinuteTouchBit, false, now);
  updateClock(now);
  updateChime(now);
  advanceWorker(now);

  if (static_cast<uint32_t>(now - gLastFrameMs) >= kFrameIntervalMs) {
    gLastFrameMs = now;
    drawScreen(now);
  }
}
