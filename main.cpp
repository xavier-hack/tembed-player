// SD card audio player for the LilyGO T-Embed CC1101 Plus
#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <TFT_eSPI.h>
#include <Audio.h>
#include <vector>
#include <algorithm>

// Pins (from LilyGO's T-Embed-CC1101 repository)
constexpr int PIN_PWR_EN = 15, PIN_BL = 21;
constexpr int PIN_BCLK = 46, PIN_LRCLK = 40, PIN_DOUT = 7;
constexpr int PIN_ENC_A = 4, PIN_ENC_B = 5, PIN_ENC_KEY = 0, PIN_SIDE_KEY = 6;
constexpr int PIN_SD_CS = 13, PIN_TFT_CS_ = 41, PIN_CC1101_CS = 12, PIN_NRF_CS = 44;

constexpr int STEPS_PER_CLICK = 2;   // change to 4 if one dial click is ignored
constexpr int ROWS = 5;

TFT_eSPI tft;
Audio audio;
std::vector<String> tracks;

int cursorPos = 0, playing = -1, volume = 10;
bool paused = false, browsing = true;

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
  tft.drawString(playing < 0 ? "STOPPED" : paused ? "PAUSED" : "PLAYING", 8, 3, 2);
  String mode = browsing ? "Dial: tracks" : "Dial: volume";
  tft.drawString(mode, 120, 3, 2);
  tft.drawString("Vol " + String(volume), 265, 3, 2);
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

  pinMode(PIN_PWR_EN, OUTPUT);
  digitalWrite(PIN_PWR_EN, HIGH);
  // Deselect everything sharing the SPI bus
  for (int cs : {PIN_SD_CS, PIN_TFT_CS_, PIN_CC1101_CS, PIN_NRF_CS}) {
    pinMode(cs, OUTPUT);
    digitalWrite(cs, HIGH);
  }
  delay(100);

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
}

void loop() {
  audio.loop();

  int c = dialClicks();
  if (c) {
    if (browsing) {
      int n = tracks.size();
      cursorPos = ((cursorPos + c) % n + n) % n;
      drawList();
    } else {
      volume = constrain(volume + c, 0, 21);
      audio.setVolume(volume);
      drawHeader();
    }
  }

  int k = dialKey.poll();
  if (k == 1) {
    if (playing < 0 || (browsing && cursorPos != playing)) play(cursorPos);
    else { audio.pauseResume(); paused = !paused; drawHeader(); }
  } else if (k == 2) {
    play(playing < 0 ? cursorPos : playing + 1);
  }

  int s = sideKey.poll();
  if (s == 1) { browsing = !browsing; drawHeader(); }
  else if (s == 2) play(playing < 0 ? cursorPos : playing - 1, -1);

  // Track finished: go to the next one
  if (playing >= 0 && !paused && !audio.isRunning()) play(playing + 1);

  static uint32_t last = 0;
  if (millis() - last > 1000) { last = millis(); drawProgress(); }
}
