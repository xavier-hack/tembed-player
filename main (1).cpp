// SD card audio player for the LilyGO T-Embed CC1101 Plus
#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <TFT_eSPI.h>
#include <Audio.h>
#include <Wire.h>
#include <Adafruit_NeoPixel.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <vector>
#include <algorithm>

// Pins (from LilyGO's T-Embed-CC1101 repository)
constexpr int PIN_PWR_EN = 15, PIN_BL = 21;
constexpr int PIN_BCLK = 46, PIN_LRCLK = 40, PIN_DOUT = 7;
constexpr int PIN_ENC_A = 4, PIN_ENC_B = 5, PIN_ENC_KEY = 0, PIN_SIDE_KEY = 6;
constexpr int PIN_SD_CS = 13, PIN_TFT_CS_ = 41, PIN_CC1101_CS = 12, PIN_NRF_CS = 44;

constexpr int STEPS_PER_CLICK = 2;   // change to 4 if one dial click is ignored
constexpr int ROWS = 5;
constexpr int PIN_LEDS = 14, LED_COUNT = 8;
constexpr int PIN_SDA = 8, PIN_SCL = 18;
constexpr uint32_t SCREEN_TIMEOUT_MS = 30000;
constexpr int LED_BRIGHTNESS = 40;   // 0..255, higher drains the battery faster
constexpr float LED_SENSITIVITY = 0.85f;   // lower = fewer LEDs lit, higher = more

TFT_eSPI tft;
Audio audio;
std::vector<String> tracks;
Adafruit_NeoPixel leds(LED_COUNT, PIN_LEDS, NEO_GRB + NEO_KHZ800);

int cursorPos = 0, playing = -1, volume = 10;
bool paused = false;
enum Mode { TRACKS, VOLUME, LEDS, POWER };   // what the dial does
int mode = TRACKS;
bool ledsOn = true, screenOn = true;
uint32_t lastInput = 0;
int battery = -1;
volatile uint32_t levelSum = 0, levelCount = 0;   // for the average since the last LED update

// Called by the audio library for every sample pair
void audio_process_i2s(uint32_t *sample, bool *continueI2S) {
  int32_t v = abs((int32_t)(int16_t)(*sample & 0xFFFF));
  levelSum += v;
  levelCount++;
  *continueI2S = true;
}

// ---------- battery (BQ27220 fuel gauge) ----------
int readBattery() {
  Wire.beginTransmission(0x55);
  Wire.write(0x2C);   // state of charge, percent
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(0x55, 2) != 2) return -1;
  int low = Wire.read(), high = Wire.read();
  int pct = low | (high << 8);
  return pct <= 100 ? pct : -1;
}

// ---------- dial ----------
volatile int encSteps = 0;
volatile uint8_t encState = 0;

void IRAM_ATTR readEncoder() {
  static DRAM_ATTR const int8_t table[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
  encState = ((encState << 2) | (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B)) & 0x0F;
  encSteps += table[encState];
}

int dialClicks() {
  noInterrupts();
  int clicks = encSteps / STEPS_PER_CLICK;
  encSteps -= clicks * STEPS_PER_CLICK;
  interrupts();
  return clicks;
}

// ---------- buttons ----------
struct Button {
  int pin;
  bool down = false, longSent = false;
  uint32_t since = 0;
  Button(int p) : pin(p) {}
  // 0 = nothing, 1 = short press, 2 = long press
  int poll() {
    bool now = digitalRead(pin) == LOW;
    uint32_t t = millis();
    if (now && !down) { down = true; longSent = false; since = t; }
    else if (now && !longSent && t - since > 600) { longSent = true; return 2; }
    else if (!now && down) { down = false; if (!longSent && t - since > 30) return 1; }
    return 0;
  }
};
Button dialKey(PIN_ENC_KEY), sideKey(PIN_SIDE_KEY);

// ---------- files ----------
bool isAudio(String n) {
  n.toLowerCase();
  return n.endsWith(".mp3") || n.endsWith(".wav") || n.endsWith(".flac") ||
         n.endsWith(".m4a") || n.endsWith(".aac");
}

void scan(const String &dir, int depth) {
  File d = SD.open(dir);
  if (!d) return;
  for (File f = d.openNextFile(); f && tracks.size() < 500; f = d.openNextFile()) {
    String path = f.path();
    String name = path.substring(path.lastIndexOf('/') + 1);
    if (name.startsWith(".")) continue;
    if (f.isDirectory()) { if (depth < 3) scan(path, depth + 1); }
    else if (isAudio(name)) tracks.push_back(path);
  }
}

// ---------- screen ----------
String title(int i) {
  String n = tracks[i].substring(tracks[i].lastIndexOf('/') + 1);
  n = n.substring(0, n.lastIndexOf('.'));
  if (n.length() > 37) n = n.substring(0, 35) + "..";
  return n;
}

void message(const char *a, const char *b) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(a, 10, 60, 2);
  tft.drawString(b, 10, 85, 2);
}

void drawList() {
  int top = (cursorPos / ROWS) * ROWS;
  for (int r = 0; r < ROWS; r++) {
    int i = top + r, y = 24 + r * 22;
    bool sel = i == cursorPos;
    uint16_t bg = sel ? TFT_NAVY : TFT_BLACK;
    tft.fillRect(0, y, 320, 22, bg);
    if (i >= (int)tracks.size()) continue;
    tft.setTextColor(i == playing ? TFT_GREEN : TFT_WHITE, bg);
    tft.drawString(title(i), 8, y + 3, 2);
  }
}

void drawHeader() {
  tft.fillRect(0, 0, 320, 22, TFT_DARKGREY);
  tft.setTextColor(TFT_WHITE, TFT_DARKGREY);
  tft.drawString(playing < 0 ? "STOPPED" : paused ? "PAUSED" : "PLAYING", 6, 3, 2);
  String m = mode == TRACKS ? "Dial: tracks" : mode == VOLUME ? "Dial: volume"
           : mode == LEDS ? (ledsOn ? "Dial: LEDs on" : "Dial: LEDs off") : "Press dial: off";
  tft.drawString(m, 84, 3, 2);
  tft.drawString("Vol " + String(volume), 210, 3, 2);
  tft.drawString(battery < 0 ? String("--%") : String(battery) + "%", 276, 3, 2);
}

void drawProgress() {
  uint32_t cur = playing < 0 ? 0 : audio.getAudioCurrentTime();
  uint32_t len = playing < 0 ? 0 : audio.getAudioFileDuration();
  int w = len ? (int)min<uint32_t>(304, cur * 304 / len) : 0;
  tft.drawRect(7, 140, 306, 8, TFT_DARKGREY);
  tft.fillRect(8, 141, w, 6, TFT_GREEN);
  tft.fillRect(8 + w, 141, 304 - w, 6, TFT_BLACK);
  char buf[32];
  snprintf(buf, sizeof(buf), "%u:%02u / %u:%02u",
           (unsigned)(cur / 60), (unsigned)(cur % 60), (unsigned)(len / 60), (unsigned)(len % 60));
  tft.fillRect(0, 152, 320, 18, TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(buf, 8, 152, 2);
}

// ---------- screen timeout, LEDs, power ----------
void setScreen(bool on) {
  screenOn = on;
  digitalWrite(PIN_BL, on ? HIGH : LOW);
}

// Returns true if this input only woke the screen, so it should be ignored
bool wake() {
  lastInput = millis();
  if (screenOn) return false;
  setScreen(true);
  return true;
}

void updateLeds() {
  static uint32_t last = 0;
  static float low = 0, high = 0, level = 0;
  if (millis() - last < 30) return;
  last = millis();
  if (levelCount) {
    float avg = (float)levelSum / levelCount;
    levelSum = 0;
    levelCount = 0;
    // Track the recent quietest and loudest moments, and show where we are between them
    high = avg > high ? avg : high + (avg - high) * 0.02f;
    low = avg < low ? avg : low + (avg - low) * 0.02f;
    float span = max(high - low, max(high * 0.3f, 200.0f));
    float x = constrain((avg - low) / span, 0.0f, 1.0f);
    x *= LED_SENSITIVITY;
    level = x > level ? x : level * 0.7f + x * 0.3f;   // fast rise, quick fall
  }
  leds.clear();
  if (ledsOn && playing >= 0 && !paused) {
    int lit = (int)(level * LED_COUNT + 0.5f);
    for (int i = 0; i < lit && i < LED_COUNT; i++)
      leds.setPixelColor(i, leds.ColorHSV(21845 - i * 3120));   // green to red
  }
  leds.show();
}

void powerOff() {
  message("Powering off...", "Press the side button to turn on.");
  audio.stopSong();
  leds.clear();
  leds.show();
  delay(1200);
  while (digitalRead(PIN_SIDE_KEY) == LOW || digitalRead(PIN_ENC_KEY) == LOW) delay(10);
  tft.writecommand(0x10);   // display sleep
  // Keep backlight and peripheral power off while asleep
  digitalWrite(PIN_BL, LOW);
  digitalWrite(PIN_PWR_EN, LOW);
  gpio_hold_en((gpio_num_t)PIN_BL);
  gpio_hold_en((gpio_num_t)PIN_PWR_EN);
  gpio_deep_sleep_hold_en();
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
  rtc_gpio_pullup_en((gpio_num_t)PIN_SIDE_KEY);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_SIDE_KEY);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_SIDE_KEY, 0);
  esp_deep_sleep_start();
}

// ---------- playback ----------
// Tries each file once, so unreadable files are skipped without looping forever
void play(int i, int step = 1) {
  int n = tracks.size();
  audio.stopSong();
  paused = false;
  playing = -1;
  for (int tries = 0; tries < n && playing < 0; tries++, i += step) {
    i = (i % n + n) % n;
    cursorPos = i;
    if (audio.connecttoFS(SD, tracks[i].c_str())) playing = i;
    else Serial.println("Could not open " + tracks[i]);
  }
  drawHeader();
  drawList();
}

void setup() {
  Serial.begin(115200);

  // Undo the pin holds and RTC setup left over from power off
  gpio_deep_sleep_hold_dis();
  gpio_hold_dis((gpio_num_t)PIN_BL);
  gpio_hold_dis((gpio_num_t)PIN_PWR_EN);
  rtc_gpio_deinit((gpio_num_t)PIN_SIDE_KEY);

  pinMode(PIN_PWR_EN, OUTPUT);
  digitalWrite(PIN_PWR_EN, HIGH);
  // Deselect everything sharing the SPI bus
  for (int cs : {PIN_SD_CS, PIN_TFT_CS_, PIN_CC1101_CS, PIN_NRF_CS}) {
    pinMode(cs, OUTPUT);
    digitalWrite(cs, HIGH);
  }
  delay(100);

  leds.begin();
  leds.setBrightness(LED_BRIGHTNESS);
  leds.show();
  Wire.begin(PIN_SDA, PIN_SCL);
  battery = readBattery();

  tft.init();
  tft.setRotation(3);
  tft.fillScreen(TFT_BLACK);
  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, HIGH);

  if (!SD.begin(PIN_SD_CS, tft.getSPIinstance(), 20000000)) {
    message("No SD card found.", "Use FAT32 (32 GB or less), then press RST.");
    while (true) delay(1000);
  }
  scan("/", 0);
  if (tracks.empty()) {
    message("No audio files found.", "Add MP3/WAV/FLAC/M4A/AAC, then press RST.");
    while (true) delay(1000);
  }
  std::sort(tracks.begin(), tracks.end(),
            [](const String &a, const String &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });

  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  pinMode(PIN_ENC_KEY, INPUT_PULLUP);
  pinMode(PIN_SIDE_KEY, INPUT_PULLUP);
  encState = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);
  attachInterrupt(PIN_ENC_A, readEncoder, CHANGE);
  attachInterrupt(PIN_ENC_B, readEncoder, CHANGE);

  audio.setPinout(PIN_BCLK, PIN_LRCLK, PIN_DOUT);
  audio.setVolume(volume);   // 0..21

  drawHeader();
  drawList();
  drawProgress();

  // Don't treat the press that woke the board as a command
  while (digitalRead(PIN_SIDE_KEY) == LOW) delay(10);
  lastInput = millis();
}

void loop() {
  audio.loop();

  int c = dialClicks();
  if (c && !wake()) {
    if (mode == TRACKS) {
      int n = tracks.size();
      cursorPos = ((cursorPos + c) % n + n) % n;
      drawList();
    } else if (mode == VOLUME) {
      volume = constrain(volume + c, 0, 21);
      audio.setVolume(volume);
      drawHeader();
    } else if (mode == LEDS) {
      ledsOn = c > 0;   // right = on, left = off
      drawHeader();
    }
  }

  int k = dialKey.poll();
  if (k && !wake()) {
    if (k == 2) play(playing < 0 ? cursorPos : playing + 1);
    else if (mode == POWER) powerOff();
    else if (mode == LEDS) { ledsOn = !ledsOn; drawHeader(); }
    else if (playing < 0 || (mode == TRACKS && cursorPos != playing)) play(cursorPos);
    else { audio.pauseResume(); paused = !paused; drawHeader(); }
  }

  int sk = sideKey.poll();
  if (sk && !wake()) {
    if (sk == 1) { mode = (mode + 1) % 4; drawHeader(); }
    else play(playing < 0 ? cursorPos : playing - 1, -1);
  }

  // Track finished: go to the next one
  if (playing >= 0 && !paused && !audio.isRunning()) play(playing + 1);

  updateLeds();

  if (screenOn && millis() - lastInput > SCREEN_TIMEOUT_MS) setScreen(false);

  static uint32_t lastDraw = 0, lastBattery = 0;
  if (millis() - lastBattery > 30000) {
    lastBattery = millis();
    battery = readBattery();
    drawHeader();
  }
  if (screenOn && millis() - lastDraw > 1000) { lastDraw = millis(); drawProgress(); }
}
