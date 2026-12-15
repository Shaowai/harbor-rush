/*
  港線追秒 · HarborPad 1.4.1 · 雙外接 LED 與 LCD 1602 計分板
  Arduino IDE 選「NodeMCU-32S」，ESP32 by Espressif Systems。
  常開按鍵一端接指定 GPIO，另一端接 GND。USB 通訊速率 115200。
  可變電阻兩端分接 3V3 與 GND，滑動端接 GPIO34。切勿接 5V。
  接好旋鈕後需在網頁開啟調速功能，才會用旋鈕讀值控制車速。
  綠燈：GPIO18 → 470 Ω → LED 長腳，短腳接 GND。連線確認後恆亮。
  紅燈：GPIO4  → 470 Ω → LED 長腳，短腳接 GND。碰撞閃三次，試燈亮 400 ms。
  每顆 LED 各用一顆電阻。板載燈保留倒數、衝刺與離線練習等提示。
  Mirotek LCD 1602 四針 I²C 版，SDA 用 GPIO21、SCL 用 GPIO22，共用 GND。
  先確認模組電壓。3.3V 版只接 3V3。5V 版兩條訊號線都需雙向 I²C 電位轉換。
  使用 ESP32 內建 Wire，不必另裝 LCD 函式庫。斷電接線後再開機。
  網頁連線與 LCDTEST 會重設 LCD。位址不同時，先確認 LCDALT 提示的裝置再改 HARBOR_LCD_ADDR。
  選配 3.3V microSD 模組，CS 13、SCK 14、MISO 19、MOSI 23。只在收到 SAVE 時存檔。
  未連線時，同時按住左右兩秒，燈亮後全部放開，等燈再亮就按任一方向。
*/
#include <Arduino.h>
#include <Preferences.h>
#ifndef HARBOR_LCD_ADDR
#define HARBOR_LCD_ADDR 0  // 0 自動檢查 0x27、0x3F，其他背板可指定七位元位址
#endif
#include <Wire.h>
#ifndef HARBOR_SD
#define HARBOR_SD 1  // 改為 0 可移除 SD 備份功能
#endif
#if HARBOR_SD
#include <SPI.h>
#include <SD.h>
#endif

#if defined(ARDUINO) && !defined(CONFIG_IDF_TARGET_ESP32)
#error "Please select the classic ESP32 NodeMCU-32S board."
#endif

// 外接燈均為高電位點亮，兩個腳位獨立於板載燈和 microSD。
constexpr uint8_t LINK_LED_PIN = 18;
constexpr uint8_t HIT_LED_PIN = 4;
constexpr uint8_t LCD_SDA_PIN = 21, LCD_SCL_PIN = 22;
static_assert(HARBOR_LCD_ADDR == 0 || (HARBOR_LCD_ADDR >= 0x20 && HARBOR_LCD_ADDR <= 0x27) ||
              (HARBOR_LCD_ADDR >= 0x38 && HARBOR_LCD_ADDR <= 0x3F), "Check PCF8574 address.");
constexpr uint8_t LEFT_PIN = 25;
constexpr uint8_t RIGHT_PIN = 26;
constexpr uint8_t BRAKE_PIN = 27;
#ifndef HARBOR_THIRD_BUTTON
#define HARBOR_THIRD_BUTTON 0  // 有獨立煞車鍵時改成 1
#endif
constexpr bool HAS_BRAKE = HARBOR_THIRD_BUTTON != 0;
#ifndef HARBOR_POT
#define HARBOR_POT 1  // 改成 0 可完全關閉旋鈕讀取和 POT 訊息
#endif
constexpr uint8_t POT_PIN = 34;  // ADC1，只用來讀取電壓
#ifdef LED_BUILTIN
constexpr uint8_t LIGHT_PIN = LED_BUILTIN;
#else
constexpr uint8_t LIGHT_PIN = 2;
#endif
constexpr bool LIGHT_ACTIVE_LOW = false;  // 僅影響板載燈

constexpr bool externalLedPinFree(uint8_t pin) {
  return pin != LIGHT_PIN && pin != LEFT_PIN && pin != RIGHT_PIN &&
         (!HAS_BRAKE || pin != BRAKE_PIN) && (!HARBOR_POT || pin != POT_PIN);
}
static_assert(LINK_LED_PIN != HIT_LED_PIN && externalLedPinFree(LINK_LED_PIN) &&
              externalLedPinFree(HIT_LED_PIN), "External LEDs need separate, unused GPIOs.");
static_assert(LCD_SDA_PIN != LCD_SCL_PIN && externalLedPinFree(LCD_SDA_PIN) &&
              externalLedPinFree(LCD_SCL_PIN) && LCD_SDA_PIN != LINK_LED_PIN &&
              LCD_SDA_PIN != HIT_LED_PIN && LCD_SCL_PIN != LINK_LED_PIN &&
              LCD_SCL_PIN != HIT_LED_PIN, "LCD needs two free GPIOs.");

static_assert(LIGHT_PIN != LEFT_PIN && LIGHT_PIN != RIGHT_PIN &&
              (!HAS_BRAKE || LIGHT_PIN != BRAKE_PIN), "LED and button pins must differ.");
static_assert(!HARBOR_POT || (POT_PIN != LIGHT_PIN && POT_PIN != LEFT_PIN &&
              POT_PIN != RIGHT_PIN && (!HAS_BRAKE || POT_PIN != BRAKE_PIN)),
              "Potentiometer must use its own ADC pin.");

constexpr uint32_t DEBOUNCE_MS = 8;
constexpr uint32_t REPORT_MS = 20;
constexpr uint32_t HEARTBEAT_TIMEOUT_MS = 2500;

struct Button {
  uint8_t pin;
  bool raw = false;
  bool down = false;
  uint32_t changedAt = 0;

  bool update(uint32_t now) {
    const bool sample = digitalRead(pin) == LOW;
    if (sample != raw) {
      raw = sample;
      changedAt = now;
    }
    if (down == raw || now - changedAt < DEBOUNCE_MS) return false;
    down = raw;
    return true;
  }
};

Button leftKey{LEFT_PIN}, rightKey{RIGHT_PIN}, brakeKey{BRAKE_PIN};
Preferences scores;
bool storageOK = false;
uint32_t bestMs = 0;
bool online = false;
// HELLO 只表示已開啟序列埠。先送出全放開的鍵態，再等網頁回覆 PING。
bool neutralReported = false, linkConfirmed = false;
uint32_t lastHost = 0, lastReport = 0, sequence = 0, lastEvent = 0;

// HD44780 + 常見 PCF8574 背板：P0=RS、P1=RW、P2=E、P3=背光、P4..P7=D4..D7。
// LCD,1 僅代表背板有回應且初始化指令寫入成功，無法從 I²C 判斷對比度。
struct ScoreLcd {
  uint8_t address = 0, altIndex = 16;
  bool busReady = false, busError = false, available = false, dirty = false;
  uint32_t lastCheck = 0, lastScan = 0, writeStart = 0;
  char target[2][17], shown[2][16];

  bool probe(uint8_t addr) {
    Wire.beginTransmission(addr);
    const uint8_t status = Wire.endTransmission();
    busError = status != 0 && status != 2;  // 2 為位址無回應，與逾時或驅動錯誤區分
    return status == 0;
  }

  // 每個 E 低、高、低的輸出都獨立 STOP，兼容一次只接受一個資料位元組的背板。
  bool output(uint8_t bits) {
    // 匯流排異常時限制整批等待時間，避免連續多次傳輸耗盡網頁鍵態逾時。
    if (millis() - writeStart < 100) {
      Wire.beginTransmission(address);
      const bool queued = Wire.write(bits) == 1;
      const uint8_t status = Wire.endTransmission();
      if (queued && !status) return true;
    }
    busError = true;
    return false;
  }

  bool nibble(uint8_t value, bool data) {
    const uint8_t bits = (value & 0xF0) | 0x08 | (data ? 1 : 0);
    return output(bits) && output(bits | 0x04) && output(bits);
  }

  bool put(uint8_t value, bool data) {
    return nibble(value, data) && nibble(value << 4, data);
  }

  bool initialize() {
    if (!busReady) {
      busReady = Wire.begin(LCD_SDA_PIN, LCD_SCL_PIN, 100000);
      if (!busReady) {
        busError = true;
        return false;
      }
      Wire.setTimeOut(10);
    }
    address = HARBOR_LCD_ADDR;
    if (address) {
      if (!probe(address)) return false;
    } else if (probe(0x27)) address = 0x27;
    else if (!busError && probe(0x3F)) address = 0x3F;
    else return false;
    writeStart = millis();
    if (!output(0x08)) return false;  // 背光開，E、RW、RS 先拉低
    if (!available) delay(50);       // 新發現背板才等待上電穩定
    for (int i = 0; i < 4; ++i) {
      if (!nibble(i == 3 ? 0x20 : 0x30, false)) return false;
      delayMicroseconds(i == 0 ? 5000 : 200);
    }
    // 設成兩列、5×8，關顯示並清屏。一般更新時不清屏。
    if (!put(0x28, false) || !put(0x08, false) || !put(0x01, false)) return false;
    delayMicroseconds(2500);
    if (!put(0x06, false) || !put(0x0C, false)) return false;
    memset(shown, ' ', sizeof(shown));
    return true;
  }

  void standby(bool linked = false) {
    strcpy(target[0], "HarborPad       ");
    strcpy(target[1], linked ? "WAITING FOR DATA" : "WAITING FOR GAME");
    dirty = true;
  }

  void announce() {
    if (!online) return;
    Serial.printf("LCD,%d\n", available);
    if (available) Serial.printf("LCDADDR,%02X\n", (unsigned)address);
    else Serial.print(busError ? "LCDADDR,ERROR\n" : "LCDADDR,NONE\n");
    altIndex = !available && !busError ? 0 : 16;
    lastScan = millis();
  }

  void reconnect(bool force) {
    const bool wasError = busError;
    available = initialize();
    lastCheck = millis();
    if (available) standby(linkConfirmed);
    if (force || available || busError != wasError) announce();
  }

  // 只發位址，不寫入資料。找到其他有回應的位址時僅提示，不假定裝置是 LCD。
  void scanAlternative(uint32_t now) {
    if (!online || altIndex >= 16 || now - lastScan < 40) return;
    lastScan = now;
    const uint8_t addr = (altIndex < 8 ? 0x20 : 0x38) + (altIndex & 7);
    ++altIndex;
    if (HARBOR_LCD_ADDR ? addr == HARBOR_LCD_ADDR : addr == 0x27 || addr == 0x3F) return;
    if (probe(addr)) {
      Serial.printf("LCDALT,%02X\n", (unsigned)addr);
      altIndex = 16;
    } else if (busError) announce();
  }

  void score(const char *value) {
    if (!available || *value < '0' || *value > '9') return;
    char *end;
    const auto n = strtoull(value, &end, 10);
    if (n > UINT32_MAX || *end != ',' || (*value == '0' && end != value + 1)) return;
    const char *state = end + 1;
    if (strcmp(state, "READY") && strcmp(state, "RUN") &&
        strcmp(state, "PAUSE") && strcmp(state, "FINAL")) return;
    snprintf(target[0], sizeof(target[0]), "SCORE %10lu", (unsigned long)n);
    snprintf(target[1], sizeof(target[1]), "%-16s", state);
    dirty = true;
  }

  bool refresh(uint32_t now) {
    // 每輪至多處理游標與三個字元，中間照常讀取按鍵與旋鈕。
    if (dirty) {
      for (int row = 0; row < 2; ++row) {
        for (int i = 0; i < 16; ++i) {
          if (shown[row][i] == target[row][i]) continue;
          writeStart = millis();
          if (!put(0x80 + row * 0x40 + i, false)) return false;
          int j = i;
          while (j < 16 && j < i + 3 && shown[row][j] != target[row][j]) {
            if (!put(target[row][j], true)) return false;
            ++j;
          }
          memcpy(shown[row] + i, target[row] + i, j - i);
          lastCheck = now;
          return true;
        }
      }
      dirty = false;
    }
    if (now - lastCheck < 1000) return true;
    lastCheck = now;
    return probe(address);  // 暫停或結算時仍可回報背板斷線
  }

  void poll(uint32_t now) {
    if (!available) {
      if (now - lastCheck >= 2000) reconnect(false);
      else scanAlternative(now);
    } else if (!refresh(now)) {
      available = false;
      lastCheck = now;
      announce();
    }
  }
} lcd;

#if HARBOR_SD
// 自訂 SCK 為 14，避開連線綠燈 GPIO18。
constexpr uint8_t CARD_CS_PIN = 13, CARD_CLOCK_PIN = 14, CARD_IN_PIN = 19, CARD_OUT_PIN = 23;
constexpr bool cardPinFree(uint8_t pin) {
  return pin != LEFT_PIN && pin != RIGHT_PIN && (!HAS_BRAKE || pin != BRAKE_PIN) &&
         pin != LIGHT_PIN && pin != LINK_LED_PIN && pin != HIT_LED_PIN &&
         pin != LCD_SDA_PIN && pin != LCD_SCL_PIN &&
         (!HARBOR_POT || pin != POT_PIN);
}
static_assert(cardPinFree(CARD_CS_PIN) && cardPinFree(CARD_CLOCK_PIN) &&
              cardPinFree(CARD_IN_PIN) && cardPinFree(CARD_OUT_PIN), "SD pins must be free.");

struct CardBackup {
  static constexpr const char *path = "/HARBOR.CSV";
  static constexpr const char *header =
    "ended_ms,score,distance_m,elapsed_ms,dodges,max_combo,boosts,collisions,max_kmh,buttons,knob,banked\r\n";
  // 最長 13 位時間戳、6 個 uint32、5 個短欄位及 11 個逗號，共 91 字元。
  char row[96];
  QueueHandle_t replies = nullptr;
  bool pending = false, announce = false;

  static bool valid(const char *data) {
    // 僅允許固定欄位的十進位數字，序列埠不能指定檔名或傳任意文字到 CSV。
    if (*data == '0' || strspn(data, "0123456789") != 13 || data[13] != ',') return false;
    data += 14;
    constexpr uint32_t limits[] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,
                                   UINT32_MAX, UINT32_MAX, 3, 206, 3, 1, 1};
    for (int i = 0; i < 11; ++i) {
      if (*data < '0' || *data > '9') return false;
      char *end;
      const auto n = strtoull(data, &end, 10);
      if ((*data == '0' && end != data + 1) || n > limits[i] || (i == 8 && n < 2)) return false;
      if (i == 10) return *end == '\0';
      if (*end != ',') return false;
      data = end + 1;
    }
    return false;
  }

  static bool readAt(File &file, size_t offset, char *dest, size_t length) {
    return file.seek(offset) && file.readBytes(dest, length) == length;
  }

  bool append() const {
    // a+ 不會截斷舊檔。確認檔頭及最後一行完整後才接著寫。
    File file = SD.open(path, "a+");
    if (!file || !file.seek(0, SeekEnd)) return false;
    const size_t size = file.position(), head = strlen(header), len = strlen(row);
    if (size > INT32_MAX - head - len - 2) return false;
    char buf[128];
    if (size && (!readAt(file, 0, buf, head) || memcmp(buf, header, head))) return false;
    if (size > head) {
      const size_t count = size - head < sizeof(buf) ? size - head : sizeof(buf);
      if (count < 3 || !readAt(file, size - count, buf, count) ||
          buf[count - 2] != '\r' || buf[count - 1] != '\n' || memchr(buf, 0, count)) return false;
      buf[count - 2] = 0;
      const char *separator = strrchr(buf, '\n');
      const char *last = separator ? separator + 1 : buf;
      if (!valid(last)) return false;
      // 回覆可能因拔線遺失。同一筆重送只回報成功，不再追加一行。
      if (!strncmp(last, row, 14)) return !strcmp(last, row);
    }
    if (!file.seek(0, SeekEnd)) return false;
    if (!size && file.print(header) != head) return false;
    if (file.print(row) != len || file.print("\r\n") != 2) return false;
    file.flush();
    file.close();
    // 不能只相信緩衝區接收的位元組數。關檔後讀回檔頭及本次寫入的行。
    File check = SD.open(path, FILE_READ);
    const size_t start = size ? size : head;
    return check && check.size() == start + len + 2 &&
           readAt(check, 0, buf, head) && !memcmp(buf, header, head) &&
           readAt(check, start, buf, len + 2) && !memcmp(buf, row, len) &&
           buf[len] == '\r' && buf[len + 1] == '\n';
  }

  static void worker(void *context) {
    auto &job = *static_cast<CardBackup *>(context);
    const char *status = "ERROR";
    if (SPI.begin(CARD_CLOCK_PIN, CARD_IN_PIN, CARD_OUT_PIN, CARD_CS_PIN)) {
      // 最後一個參數固定為 false，掛載失敗絕不格式化。
      const bool mounted = SD.begin(CARD_CS_PIN, SPI, 4000000, "/sd", 2, false);
      status = !mounted || SD.cardType() == CARD_NONE ? "NO_CARD" : job.append() ? "OK" : "ERROR";
      SD.end();
      SPI.end();
    }
    xQueueSend(job.replies, &status, 0);
    vTaskDelete(nullptr);
  }

  void save(const char *data) {
    if (!valid(data) || strlen(data) >= sizeof(row)) return;
    if (pending) {
      Serial.printf("SD,%.13s,BUSY\n", data);
      return;
    }
    // 一次只接受一局。慢卡或缺卡時主迴圈仍可讀按鍵、取樣及控制燈號。
    if (!replies) replies = xQueueCreate(1, sizeof(const char *));
    strcpy(row, data);
    if (!replies || xTaskCreatePinnedToCore(worker, "sd-save", 8192, this, 1, nullptr, 0) != pdPASS) {
      Serial.printf("SD,%.13s,ERROR\n", data);
      return;
    }
    pending = announce = true;
  }

  void poll() {
    const char *status;
    if (!pending || xQueueReceive(replies, &status, 0) != pdTRUE) return;
    pending = false;
    if (announce) Serial.printf("SD,%.13s,%s\n", row, status);
  }
} card;
#endif

#if HARBOR_POT
// 每 5 ms 只取一筆，最近八筆做移動平均。首筆填滿視窗，重連時不沿用舊位置。
struct Potentiometer {
  static constexpr uint8_t N = 8;
  uint16_t samples[N];
  uint8_t next = 0;
  uint32_t lastSample = 0, sum = 0;

  void sample(uint32_t now, bool first = false) {
    if (!first && now - lastSample < 5) return;
    lastSample = now;
    const uint16_t raw = analogRead(POT_PIN);
    const uint16_t value = raw > 4095 ? 4095 : raw;
    if (first) {
      for (auto &v : samples) v = value;
      sum = N * value;
      next = 0;
    } else {
      sum = sum - samples[next] + value;
      samples[next] = value;
      next = (next + 1) % N;
    }
  }

  unsigned int average() const { return (sum + N / 2) / N; }
} pot;
#endif

// 不使用 delay，在燈效播放期間持續掃描按鍵。
struct Lamp {
  uint8_t pin;
  bool activeLow;
  uint32_t start = 0;
  uint16_t lit = 0, gap = 0;
  uint8_t count = 0;
  bool collision = false;

  void set(uint32_t now, uint16_t onMs, uint16_t offMs = 0,
           uint8_t repeats = 1, bool hit = false) {
    start = now;
    lit = onMs;
    gap = offMs;
    count = repeats;
    collision = hit;
  }
  void clear() { count = 0; collision = false; }
  void update(uint32_t now, bool steady = false) {
    const uint32_t elapsed = now - start;
    const uint32_t cycle = lit + gap;
    if (elapsed >= cycle * count) clear();
    const bool on = steady || (count && elapsed % cycle < lit);
    digitalWrite(pin, on != activeLow ? HIGH : LOW);
  }
};
Lamp lamp{LIGHT_PIN, LIGHT_ACTIVE_LOW};
Lamp hitLamp{HIT_LED_PIN, false};

enum class Practice { Idle, Holding, Armed, Waiting, Go, Release };
Practice phase = Practice::Release;
uint32_t phaseStart = 0, waitMs = 0;

void falseStart(uint32_t now) {
  phase = Practice::Release;
  lamp.set(now, 55, 65, 5);
}

void practice(uint32_t now) {
  const bool both = leftKey.down && rightKey.down;
  const bool any = leftKey.down || rightKey.down;
  switch (phase) {
    case Practice::Idle:
      if (both) {
        phaseStart = now;
        phase = Practice::Holding;
      }
      break;
    case Practice::Holding:
      if (!both) phase = Practice::Idle;
      else if (now - phaseStart >= 2000) phase = Practice::Armed;
      break;
    case Practice::Armed:
      if (!any) {
        waitMs = random(2000, 5001);
        phaseStart = now;
        phase = Practice::Waiting;
      }
      break;
    case Practice::Waiting:
      if (any) falseStart(now);
      else if (now - phaseStart >= waitMs) {
        phaseStart = now;
        phase = Practice::Go;
      }
      break;
    case Practice::Go:
      if (any) {
        // 計時以按下的原始邊緣為準，扣除去彈跳等待。搶先按下不算紀錄。
        const uint32_t edge = leftKey.down ? leftKey.changedAt : rightKey.changedAt;
        const uint32_t reaction = edge - phaseStart;
        if (!reaction || reaction > 10000) {
          falseStart(now);
          break;
        }
        phase = Practice::Release;
        lamp.set(now, 180, 150, 2);
        if (!bestMs || reaction < bestMs) {
          bestMs = reaction;
          if (storageOK) storageOK = scores.putUInt("best", bestMs) == sizeof(bestMs);
        }
      } else if (now - phaseStart >= 10000 + DEBOUNCE_MS) {
        falseStart(now);
      }
      break;
    case Practice::Release:
      if (!any && !lamp.count) phase = Practice::Idle;
      break;
  }
}

void leaveGame() {
#if HARBOR_SD
  card.announce = false;
#endif
  online = false;
  lcd.standby();
  neutralReported = linkConfirmed = false;
  hitLamp.clear();
  phase = Practice::Release;
  lamp.clear();
}

void reportKeys(uint32_t now) {
  lastReport = now;
  sequence++;
  if (HAS_BRAKE) Serial.printf("KEY,%lu,%d,%d,%d\n", (unsigned long)sequence,
                               leftKey.down, rightKey.down, brakeKey.down);
  else Serial.printf("KEY,%lu,%d,%d\n", (unsigned long)sequence, leftKey.down, rightKey.down);
  if (!leftKey.down && !rightKey.down && (!HAS_BRAKE || !brakeKey.down)) neutralReported = true;
#if HARBOR_POT
  // 保留原有 KEY 欄位供舊版網頁使用。配對的 POT 沿用同一個序號。
  Serial.printf("POT,%lu,%u\n", (unsigned long)sequence, pot.average());
#endif
}

void hostCommand(const char *line, uint32_t now) {
  if (strcmp(line, "HELLO,1") == 0) {
    phase = Practice::Release;
    online = true;
    neutralReported = linkConfirmed = false;
    hitLamp.clear();
    lastHost = now;
    lastEvent = sequence = 0;
    lamp.set(now, 160);
#if HARBOR_POT
    pot.sample(now, true);
#endif
    Serial.printf("READY,1,1.4.1,%d,LED,%lu\n", HAS_BRAKE ? 3 : 2, (unsigned long)bestMs);
    Serial.print("LEDS,2\n");
    lcd.reconnect(true);  // 背板即使仍有 ACK，LCD 也可能已失去四位元模式
#if HARBOR_SD
    card.announce = false;
    Serial.print("SD,1\n");  // 表示韌體支援備份。此時尚未掛載記憶卡。
#endif
    if (!storageOK) Serial.print("WARN,STORAGE\n");
    reportKeys(now);
    return;
  }
  if (!online) return;
  if (!strcmp(line, "LCDTEST")) {
    if (linkConfirmed) lcd.reconnect(true);
    return;
  }
  if (!strcmp(line, "BYE")) {
    leaveGame();
    return;
  }
  if (!strcmp(line, "PING")) {
    if (neutralReported && !linkConfirmed) {
      linkConfirmed = true;
      lcd.standby(true);
    }
    lastHost = now;
    return;
  }
  if (!strncmp(line, "SCORE,", 6)) {
    if (linkConfirmed) lcd.score(line + 6);
    return;
  }
#if HARBOR_SD
  if (!strncmp(line, "SAVE,", 5)) {
    card.save(line + 5);
    return;
  }
#endif
  if (strncmp(line, "EVENT,", 6) || line[6] < '0' || line[6] > '9') return;
  char *end;
  const unsigned long long id = strtoull(line + 6, &end, 10);
  if (*end != ',' || id <= lastEvent || id > UINT32_MAX) return;
  const char *name = end + 1;
  if (!strcmp(name, "OFF")) {
    lamp.clear();
    hitLamp.clear();
  } else if (!strcmp(name, "HIT")) {
    lamp.set(now, 100, 100, 3, true);
    hitLamp.set(now, 100, 100, 3, true);
  } else if (!strcmp(name, "FOUL")) {
    lamp.set(now, 55, 65, 5);
  } else if (!strcmp(name, "BOOST")) {
    if (!lamp.collision) lamp.set(now, 1000);
  } else if (!strcmp(name, "TICK")) lamp.set(now, 120);
  else if (!strcmp(name, "GO")) lamp.set(now, 500);
  else if (!strcmp(name, "TEST")) {
    lamp.set(now, 400);
    if (!hitLamp.collision) hitLamp.set(now, 400);
  }
  else return;
  lastEvent = (uint32_t)id;
  lastHost = now;
}

void readHost(uint32_t now) {
  static char line[112];
  static size_t used = 0;
  static bool discard = false;
  // 每輪只讀有限位元組，遇到過長或有雜訊的訊息，丟棄至下一個換行。
  for (int i = 0; i < 64 && Serial.available(); ++i) {
    const int c = Serial.read();
    if (c == '\n') {
      line[used] = 0;
      if (!discard) hostCommand(line, now);
      used = 0;
      discard = false;
    } else if (c != '\r') {
      if (c < 32 || c > 126 || used >= sizeof(line) - 1) discard = true;
      if (!discard) line[used++] = (char)c;
    }
  }
}

void setup() {
  pinMode(LEFT_PIN, INPUT_PULLUP);
  pinMode(RIGHT_PIN, INPUT_PULLUP);
  if (HAS_BRAKE) pinMode(BRAKE_PIN, INPUT_PULLUP);
  pinMode(LIGHT_PIN, OUTPUT);
  pinMode(LINK_LED_PIN, OUTPUT);
  pinMode(HIT_LED_PIN, OUTPUT);
  digitalWrite(LINK_LED_PIN, LOW);
  digitalWrite(HIT_LED_PIN, LOW);
  lamp.update(millis(), false);
  Serial.begin(115200);
#if HARBOR_POT
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
#endif
  storageOK = scores.begin("harborpad", false);
  if (storageOK) bestMs = scores.getUInt("best", 0);
  lcd.reconnect(true);
}

void loop() {
  const uint32_t now = millis();
  bool changed = leftKey.update(now);
  changed |= rightKey.update(now);
  if (HAS_BRAKE) changed |= brakeKey.update(now);
  readHost(now);
#if HARBOR_SD
  card.poll();
#endif
  if (online && now - lastHost >= HEARTBEAT_TIMEOUT_MS) leaveGame();
  if (online) {
#if HARBOR_POT
    pot.sample(now);
#endif
    if (changed || now - lastReport >= REPORT_MS) reportKeys(now);
  } else {
    practice(now);
  }
  lamp.update(now, phase == Practice::Armed || phase == Practice::Go);
  hitLamp.update(now);
  digitalWrite(LINK_LED_PIN, online && linkConfirmed ? HIGH : LOW);
  lcd.poll(millis());
}
