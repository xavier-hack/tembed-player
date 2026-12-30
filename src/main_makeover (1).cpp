// SD card audio player for the LilyGO T-Embed CC1101 Plus
#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <TFT_eSPI.h>
#include <Audio.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_NeoPixel.h>
#include <esp_sleep.h>
#include <dirent.h>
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
constexpr int ROW_H = 22;
constexpr int ROT_HORIZONTAL = 3;
constexpr int ROT_VERTICAL = 2;    // iPod style; change to 0 if it comes out upside down
constexpr int PIN_LEDS = 14, LED_COUNT = 8;
constexpr int PIN_SDA = 8, PIN_SCL = 18;
constexpr uint32_t SCREEN_TIMEOUT_MS = 30000;
constexpr int LED_BRIGHTNESS = 40;   // 0..255, higher drains the battery faster
constexpr float LED_SENSITIVITY = 0.85f;   // lower = fewer LEDs lit, higher = more

// ---------- colours ----------
constexpr uint16_t rgb(int r, int g, int b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
struct Theme {
  const char *name;
  uint16_t bg, card, text, muted, accent, good, warn;
  uint16_t ledHue, ledStep;   // LED colours: first hue and change per LED
  uint8_t ledSat;
  uint8_t scene, button, marker;   // extra traits; themes that leave these out stay plain
};
enum Scene { SC_PLAIN, SC_AERO, SC_BUBBLES, SC_BRUSHED, SC_SPARKLES, SC_SUNSET_GRID, SC_CODE_RAIN, SC_CIRCUIT,
             SC_HEARTS, SC_SLANTS, SC_SCANLINES, SC_FIZZ, SC_SNOW, SC_POLKA, SC_FADE_2016 };
enum ButtonStyle { BTN_PILL, BTN_BUBBLE, BTN_SQUARE, BTN_OUTLINE, BTN_GLOSSY };
enum Marker { MK_DOT, MK_STAR, MK_HEART, MK_BLOCK, MK_DIAMOND, MK_NOTE };
const Theme THEMES[] = {
  {"lavender", rgb(32,30,44),    rgb(52,48,70),    rgb(236,230,242), rgb(156,148,176),
               rgb(188,170,236), rgb(164,222,198), rgb(246,184,164), 32768, 3600, 150},
  {"ocean",    rgb(16,32,48),    rgb(30,54,76),    rgb(226,242,248), rgb(130,166,186),
               rgb(120,196,232), rgb(140,224,208), rgb(244,190,140), 27000, 2400, 200},
  {"rose",     rgb(48,28,36),    rgb(76,46,58),    rgb(250,232,236), rgb(190,150,162),
               rgb(244,166,188), rgb(250,208,170), rgb(240,130,130), 56000, 1500, 170},
  {"forest",   rgb(22,36,28),    rgb(40,60,48),    rgb(232,242,228), rgb(146,172,146),
               rgb(166,214,140), rgb(214,224,140), rgb(236,170,120), 12000, 1700, 210},
  {"cream",    rgb(248,240,226), rgb(234,220,200), rgb(70,56,60),    rgb(132,114,112),
               rgb(188,106,128), rgb(70,132,106),  rgb(196,100,60),  2000,  1200, 180},
  // LED step 8192 spreads the whole colour wheel over the 8 LEDs
  {"rainbow",  rgb(14,14,22),    rgb(40,40,56),    rgb(255,255,255), rgb(160,160,180),
               rgb(190,120,255), rgb(80,230,140),  rgb(255,170,60),  0,     8192, 255},
  {"sunset",   rgb(44,22,48),    rgb(72,38,72),    rgb(255,236,220), rgb(200,150,170),
               rgb(255,140,90),  rgb(255,200,90),  rgb(255,100,130), 0,     1400, 240},
  {"ember",    rgb(24,10,10),    rgb(52,22,20),    rgb(255,232,224), rgb(176,128,120),
               rgb(240,64,48),   rgb(255,160,40),  rgb(255,210,80),  0,     900,  255},
  {"neon",     rgb(0,0,0),       rgb(28,28,40),    rgb(240,250,255), rgb(130,140,170),
               rgb(0,230,255),   rgb(80,255,100),  rgb(255,60,200),  33000, 4000, 255},
  {"grape",    rgb(30,14,50),    rgb(56,30,86),    rgb(240,228,255), rgb(166,140,200),
               rgb(180,100,255), rgb(130,230,180), rgb(255,150,200), 48000, 1200, 230},
  {"gold",     rgb(20,18,12),    rgb(48,42,24),    rgb(255,244,214), rgb(170,156,112),
               rgb(240,190,50),  rgb(180,220,110), rgb(240,130,60),  7000,  500,  240},
  {"mono",     rgb(0,0,0),       rgb(40,40,40),    rgb(255,255,255), rgb(140,140,140),
               rgb(220,220,220), rgb(255,255,255), rgb(180,180,180), 0,     0,    0},
  // ---- Y2K / 2000s ----
  {"bubblegum", rgb(255,208,232), rgb(255,240,248), rgb(96,20,72), rgb(150,70,120),
               rgb(214,24,132), rgb(0,128,150), rgb(196,70,20), 58000, 900, 230, SC_BUBBLES, BTN_BUBBLE, MK_HEART},
  {"cyber chrome", rgb(196,204,216), rgb(236,240,248), rgb(20,28,52), rgb(78,88,112),
               rgb(40,70,200), rgb(0,116,104), rgb(180,50,110), 36000, 1600, 110, SC_BRUSHED, BTN_GLOSSY, MK_DIAMOND},
  {"frutiger aero", rgb(190,232,255), rgb(236,250,255), rgb(6,44,82), rgb(30,80,112),
               rgb(0,104,196), rgb(34,124,30), rgb(184,88,0), 25000, 2000, 220, SC_AERO, BTN_BUBBLE, MK_DOT},
  {"lime soda", rgb(16,24,8), rgb(36,54,14), rgb(236,255,200), rgb(150,184,100),
               rgb(170,255,0), rgb(0,240,180), rgb(255,150,0), 16000, 900, 255, SC_FIZZ, BTN_BUBBLE, MK_DOT},
  {"vaporwave", rgb(34,16,66), rgb(66,34,108), rgb(255,232,252), rgb(176,148,214),
               rgb(255,108,214), rgb(90,240,240), rgb(255,200,120), 33000, 4200, 200, SC_SUNSET_GRID, BTN_OUTLINE, MK_DIAMOND},
  {"matrix code", rgb(0,8,0), rgb(0,36,10), rgb(180,255,180), rgb(70,160,80),
               rgb(0,255,70), rgb(140,255,120), rgb(210,255,0), 21845, 0, 255, SC_CODE_RAIN, BTN_SQUARE, MK_BLOCK},
  {"tech blue", rgb(4,10,34), rgb(14,30,78), rgb(214,236,255), rgb(110,150,200),
               rgb(30,170,255), rgb(110,255,230), rgb(255,120,190), 38000, 1400, 255, SC_CIRCUIT, BTN_OUTLINE, MK_BLOCK},
  {"hot pink", rgb(28,0,20), rgb(66,6,48), rgb(255,228,244), rgb(200,120,170),
               rgb(255,20,147), rgb(0,230,220), rgb(255,190,40), 59000, 700, 255, SC_HEARTS, BTN_GLOSSY, MK_HEART},
  {"tangerine", rgb(255,150,40), rgb(255,214,160), rgb(56,24,0), rgb(104,52,0),
               rgb(255,246,230), rgb(0,82,88), rgb(130,0,60), 4000, 700, 255, SC_SLANTS, BTN_GLOSSY, MK_STAR},
  {"pocket lcd", rgb(155,188,15), rgb(139,172,15), rgb(15,56,15), rgb(40,80,30),
               rgb(15,56,15), rgb(15,56,15), rgb(90,50,20), 14000, 500, 255, SC_SCANLINES, BTN_SQUARE, MK_BLOCK},
  {"butterfly", rgb(214,196,255), rgb(238,230,255), rgb(52,28,100), rgb(102,78,150),
               rgb(128,52,200), rgb(0,116,130), rgb(190,40,110), 46000, 2600, 180, SC_SPARKLES, BTN_PILL, MK_STAR},
  // ---- more ----
  {"cherry", rgb(38,4,12), rgb(78,14,28), rgb(255,230,232), rgb(196,134,142),
               rgb(255,70,96), rgb(255,176,190), rgb(255,190,80), 63000, 400, 255, SC_POLKA, BTN_GLOSSY, MK_HEART},
  {"ice", rgb(232,244,250), rgb(208,228,240), rgb(22,40,60), rgb(82,108,130),
               rgb(30,110,170), rgb(0,122,110), rgb(176,78,40), 33000, 1500, 120, SC_SNOW, BTN_GLOSSY, MK_DIAMOND},
  {"coffee", rgb(36,24,18), rgb(62,44,32), rgb(244,230,210), rgb(174,150,128),
               rgb(214,164,112), rgb(176,196,140), rgb(230,128,90), 4500, 450, 210, SC_POLKA, BTN_PILL, MK_NOTE},
  {"galaxy", rgb(8,6,24), rgb(28,22,62), rgb(236,232,255), rgb(140,134,184),
               rgb(150,120,255), rgb(100,220,255), rgb(255,150,190), 42000, 2400, 230, SC_SPARKLES, BTN_BUBBLE, MK_STAR},
  {"peach", rgb(255,228,214), rgb(255,242,234), rgb(90,42,34), rgb(140,88,76),
               rgb(196,72,60), rgb(44,124,96), rgb(170,96,0), 2500, 900, 180, SC_POLKA, BTN_BUBBLE, MK_HEART},
  {"2016", rgb(247,202,201), rgb(255,240,240), rgb(40,44,84), rgb(72,74,116),
               rgb(150,56,110), rgb(52,82,140), rgb(176,76,60), 62000, 2400, 130, SC_FADE_2016, BTN_GLOSSY, MK_HEART},
};
constexpr int THEME_COUNT = sizeof(THEMES) / sizeof(THEMES[0]);
int theme = 0;
const uint16_t RAINBOW[] = {rgb(255,80,80), rgb(255,160,50), rgb(250,230,70),
                            rgb(80,220,110), rgb(70,170,255), rgb(190,110,255)};
bool isRainbow() { return strcmp(THEMES[theme].name, "rainbow") == 0; }
uint16_t C_BG, C_CARD, C_TEXT, C_MUTED, C_LAVENDER, C_MINT, C_PEACH;
Preferences prefs;

void applyTheme() {
  const Theme &t = THEMES[theme];
  C_BG = t.bg; C_CARD = t.card; C_TEXT = t.text; C_MUTED = t.muted;
  C_LAVENDER = t.accent; C_MINT = t.good; C_PEACH = t.warn;
}

TFT_eSPI tft;
Audio audio;
std::vector<String> tracks;
Adafruit_NeoPixel leds(LED_COUNT, PIN_LEDS, NEO_GRB + NEO_KHZ800);

int cursorPos = 0, playing = -1, volume = 10;

// ---------- albums (one per folder) ----------
struct Album { String name; int first, count; };   // a run of songs in the sorted list
std::vector<Album> albums;
bool inAlbums = true;          // showing the album list, not the songs
int albumCursor = 0;
int viewFirst = 0, viewCount = 0;     // album being browsed
int queueFirst = 0, queueCount = 0;   // album being played
bool paused = false;
enum Mode { TRACKS, CONTROLS, VOLUME, SETTINGS, MODE_COUNT };   // what the dial does
enum Setting { SET_THEME, SET_BRIGHTNESS, SET_LIGHTS, SET_LAYOUT, SET_SLEEP, SET_DONE, SET_COUNT };
int settingRow = 0;
bool editing = false;       // the dial is changing the highlighted setting
enum Control { BACK, PLAY_PAUSE, FORWARD };
int control = PLAY_PAUSE;   // highlighted on-screen button
int mode = TRACKS;
bool ledsOn = true, screenOn = true;
uint32_t lastInput = 0;
int battery = -1;
int brightness = 10;        // screen backlight, 1..10
bool vertical = false;      // screen held upright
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

// ---------- layout (follows the screen direction) ----------
int listTop() { return vertical ? 50 : 27; }   // vertical has a two-line header
int rows()    { return (tft.height() - 52 - listTop()) / ROW_H; }   // 4 flat, 9 upright

// Shortens text until it fits in maxW pixels
String fit(String s, int maxW) {
  if (tft.textWidth(s, 2) <= maxW) return s;
  while (s.length() && tft.textWidth(s + "..", 2) > maxW) s.remove(s.length() - 1);
  return s + "..";
}

// Draws text with word wrapping, returns the y below the last line
int drawWrapped(String s, int x, int y, int maxW) {
  while (s.length()) {
    int cut = s.length();
    while (cut > 0 && tft.textWidth(s.substring(0, cut), 2) > maxW) cut = s.lastIndexOf(' ', cut - 1);
    if (cut <= 0) cut = s.length();   // one very long word
    tft.drawString(s.substring(0, cut), x, y, 2);
    s = s.substring(cut);
    s.trim();
    y += 18;
  }
  return y;
}

// ---------- theme scenery ----------
const Theme &look() { return THEMES[theme]; }
uint16_t mix(uint8_t amount, uint16_t a, uint16_t b) { return tft.alphaBlend(amount, a, b); }

void heart(int x, int y, int r, uint16_t c) {
  tft.fillCircle(x - r / 2, y, r / 2 + 1, c);
  tft.fillCircle(x + r / 2, y, r / 2 + 1, c);
  tft.fillTriangle(x - r - 1, y + 1, x + r + 1, y + 1, x, y + r + 2, c);
}

void sparkle(int x, int y, int r, uint16_t c) {
  tft.drawFastHLine(x - r, y, 2 * r + 1, c);
  tft.drawFastVLine(x, y - r, 2 * r + 1, c);
  tft.fillRect(x - 1, y - 1, 3, 3, c);
}

// A knobbly icicle hanging from (x, y), with a frozen drop on the tip
void icicle(int x, int y, int half, int len) {
  uint16_t edge = rgb(96,164,214), body = rgb(176,222,248);
  int knot = y + len / 2;
  tft.fillTriangle(x - half - 1, y, x + half + 1, y, x + 1, y + len + 1, edge);
  tft.fillTriangle(x - half, y, x + half, y, x + 1, y + len - 1, body);
  tft.fillCircle(x + 1, knot, half / 2 + 1, body);                        // lumpy middle
  tft.drawLine(x - half / 2, y + 2, x, knot, TFT_WHITE);                  // glint
  if (len > 12) {
    tft.fillCircle(x + 1, y + len + 2, 2, edge);                          // drip
    tft.drawPixel(x, y + len + 1, TFT_WHITE);
  }
}

// A heap of snow made of overlapping puffs
void snowPuffs(int x, int y, int count, int step, int r) {
  for (int i = 0; i < count; i++) tft.fillCircle(x + i * step, y + 2, r - (i % 3), rgb(150,194,226));
  for (int i = 0; i < count; i++) tft.fillCircle(x + i * step, y, r - (i % 3), TFT_WHITE);
}

void snowflake(int x, int y, int r, uint16_t c) {
  int d = r * 7 / 10;
  tft.drawFastHLine(x - r, y, 2 * r + 1, c);
  tft.drawLine(x - d / 2 - 1, y - d, x + d / 2 + 1, y + d, c);
  tft.drawLine(x - d / 2 - 1, y + d, x + d / 2 + 1, y - d, c);
  tft.drawCircle(x, y, r / 3, c);
}

void snowman(int x, int y) {   // y is where he stands
  uint16_t edge = rgb(110,160,200);
  tft.fillCircle(x, y - 8, 10, TFT_WHITE);   tft.drawCircle(x, y - 8, 10, edge);
  tft.fillCircle(x, y - 22, 7, TFT_WHITE);   tft.drawCircle(x, y - 22, 7, edge);
  tft.fillRect(x - 7, y - 17, 15, 3, rgb(214,60,70));    // scarf
  tft.fillRect(x + 3, y - 15, 3, 8, rgb(214,60,70));
  tft.fillRect(x - 6, y - 30, 13, 2, rgb(30,50,80));     // hat
  tft.fillRect(x - 4, y - 36, 9, 6, rgb(30,50,80));
  tft.fillCircle(x - 3, y - 23, 1, rgb(20,30,50));       // eyes
  tft.fillCircle(x + 3, y - 23, 1, rgb(20,30,50));
  tft.fillTriangle(x, y - 22, x, y - 19, x + 8, y - 20, rgb(240,140,40));   // carrot
}

// Frosty corners: snow ledges with icicles on top, drifts and a snowman below
void winterScene(int W, int H) {
  for (int i = 0; i < 28; i++) {
    int x = (i * 73 + 29) % W, y = (i * 47 + 11) % H;
    if (i % 4 == 0) snowflake(x, y, 5, rgb(130,184,224)); else tft.fillCircle(x, y, 1 + i % 2, TFT_WHITE);
  }
  const int at[] = {4, 13, 24, 33, 43, 52}, len[] = {26, 14, 34, 11, 19, 8}, half[] = {5, 3, 5, 3, 4, 2};
  for (int i = 0; i < 6; i++) {
    icicle(at[i], 1, half[i], len[i]);
    icicle(W - 2 - at[i], 1, half[(i + 2) % 6], len[(i + 2) % 6]);
  }
  snowPuffs(0, 0, 7, 9, 6);
  snowPuffs(W - 55, 0, 7, 9, 6);
  snowPuffs(0, H - 3, 5, 10, 11);
  snowPuffs(W - 40, H - 3, 5, 10, 11);
  snowman(W - 17, H - 8);
}

// Paints the theme's background inside one rectangle of the screen
void backdrop(int x, int y, int w, int h) {
  int W = tft.width(), H = tft.height();
  int scene = look().scene;
  tft.setViewport(x, y, w, h, false);   // clip, but keep screen coordinates

  if (scene == SC_AERO || scene == SC_SUNSET_GRID || scene == SC_FADE_2016) {
    uint16_t end = scene == SC_AERO ? rgb(240,252,255) : scene == SC_FADE_2016 ? rgb(146,168,209) : rgb(90,30,110);
    for (int line = y; line < y + h; line++)
      tft.drawFastHLine(x, line, w, mix(line * 255 / H, end, C_BG));
  } else {
    tft.fillRect(x, y, w, h, C_BG);
  }

  uint16_t faint = mix(45, C_LAVENDER, C_BG);
  uint16_t soft = mix(90, C_LAVENDER, C_BG);
  switch (scene) {
    case SC_AERO:
      tft.fillCircle(W / 4, H + 190, 225, rgb(150,214,90));       // rolling hills
      tft.fillCircle(W * 4 / 5, H + 150, 180, rgb(112,192,70));
      // fall through to add bubbles
    case SC_BUBBLES:
    case SC_FIZZ:
      for (int i = 0; i < 14; i++) {
        int bx = (i * 71 + 23) % W, by = (i * 113 + 41) % H, r = 4 + (i * 7) % (scene == SC_FIZZ ? 6 : 13);
        uint16_t ring = scene == SC_AERO ? rgb(255,255,255) : soft;
        tft.drawCircle(bx, by, r, ring);
        tft.fillCircle(bx - r / 3, by - r / 3, r / 5 + 1, ring);
      }
      break;
    case SC_BRUSHED:
      for (int line = 0; line < H; line += 3)
        tft.drawFastHLine(0, line, W, mix(line % 9 ? 60 : 140, TFT_WHITE, C_BG));
      break;
    case SC_SNOW:
      winterScene(W, H);
      break;
    case SC_SPARKLES:
      for (int i = 0; i < 30; i++) {
        int sx = (i * 73 + 29) % W, sy = (i * 47 + 11) % H;
        if (i % 4 == 0) sparkle(sx, sy, 4, soft); else tft.fillCircle(sx, sy, 1 + i % 2, soft);
      }
      break;
    case SC_SUNSET_GRID: {
      int horizon = H * 2 / 3;
      tft.fillCircle(W / 2, horizon, 38, mix(100, C_LAVENDER, C_BG));
      tft.fillRect(0, horizon, W, H - horizon, C_BG);
      for (int line = horizon, gap = 4; line < H; line += gap, gap += 3) tft.drawFastHLine(0, line, W, soft);
      for (int k = -6; k <= 6; k++) tft.drawLine(W / 2 + k * 12, horizon, W / 2 + k * 48, H, soft);
      break;
    }
    case SC_CODE_RAIN:
      for (int col = 4; col < W; col += 13) {
        int head = (col * 37) % H;
        for (int k = 0; k < 7; k++)
          tft.fillRect(col, (head + H - k * 9) % H, 3, 5, mix(110 - k * 15, C_LAVENDER, C_BG));
      }
      break;
    case SC_CIRCUIT:
      for (int gx = 0; gx < W; gx += 24) tft.drawFastVLine(gx, 0, H, faint);
      for (int gy = 0; gy < H; gy += 24) tft.drawFastHLine(0, gy, W, faint);
      for (int i = 0; i < 12; i++) tft.fillCircle(24 * ((i * 5) % (W / 24 + 1)), 24 * ((i * 7) % (H / 24 + 1)), 2, soft);
      break;
    case SC_HEARTS:
      for (int i = 0; i < 16; i++) heart((i * 71 + 17) % W, (i * 97 + 35) % H, 4 + i % 4, faint);
      break;
    case SC_SLANTS:
      for (int k = -H; k < W; k += 28) {
        uint16_t stripe = mix(50, TFT_WHITE, C_BG);
        tft.fillTriangle(k, H, k + 9, H, k + H, 0, stripe);
        tft.fillTriangle(k + 9, H, k + H + 9, 0, k + H, 0, stripe);
      }
      break;
    case SC_SCANLINES:
      for (int line = 0; line < H; line += 3) tft.drawFastHLine(0, line, W, mix(30, C_TEXT, C_BG));
      break;
    case SC_POLKA:
      for (int row = 0; row * 20 < H; row++)
        for (int px = (row % 2) * 12; px < W; px += 24) tft.fillCircle(px, row * 20 + 6, 3, faint);
      break;
    case SC_FADE_2016:
      for (int i = 0; i < 12; i++) heart((i * 83 + 21) % W, (i * 101 + 30) % H, 4 + i % 3, mix(120, TFT_WHITE, C_BG));
      break;
  }
  tft.resetViewport();
}

void clearScreen() { backdrop(0, 0, tft.width(), tft.height()); }

// A rounded, square, shiny or outlined box, depending on the theme
void panel(int x, int y, int w, int h, int r, uint16_t c) {
  int style = look().button;
  if (style == BTN_SQUARE) {
    tft.fillRect(x, y, w, h, c);
    return;
  }
  tft.fillRoundRect(x, y, w, h, r, c);
  if (style == BTN_BUBBLE || style == BTN_GLOSSY)
    tft.fillRoundRect(x + 4, y + 2, w - 8, h / 3, h / 6, mix(110, TFT_WHITE, c));   // shine
  if (style == BTN_OUTLINE) tft.drawRoundRect(x, y, w, h, r, C_LAVENDER);
}

void bubble(int x, int y, int r, uint16_t c) {
  tft.fillCircle(x, y, r, c);
  tft.fillCircle(x, y - r / 3, r * 3 / 5, mix(70, TFT_WHITE, c));
  tft.drawCircle(x, y, r, mix(170, TFT_WHITE, c));
  tft.fillCircle(x - r * 2 / 5, y - r / 2, r / 5, TFT_WHITE);
}

// A glassy block of ice with a cap of snow
void iceButton(int cx, int m, int w, bool sel) {
  int x = cx - w / 2;
  uint16_t base = sel ? C_LAVENDER : rgb(132,196,236);
  tft.fillRoundRect(x, m - 15, w, 30, 11, base);
  tft.fillRoundRect(x + 3, m - 13, w - 6, 12, 6, mix(120, TFT_WHITE, base));        // shine
  tft.drawFastHLine(x + 9, m + 11, w - 18, mix(150, TFT_WHITE, base));              // reflection
  tft.drawLine(x + w - 13, m - 3, x + w - 8, m - 9, TFT_WHITE);                     // glints
  tft.drawLine(x + w - 9, m - 2, x + w - 6, m - 6, TFT_WHITE);
  tft.drawRoundRect(x, m - 15, w, 30, 11, TFT_WHITE);
  icicle(x + 8, m - 12, 2, 11);
  icicle(x + 15, m - 13, 2, 6);
  snowPuffs(x + 6, m - 15, 4, 6, 4);
}

// Shows which song or album is playing
void playingMark(int x, int y, uint16_t c) {
  switch (look().marker) {
    case MK_STAR:
      tft.fillTriangle(x, y - 6, x - 5, y + 3, x + 5, y + 3, c);
      tft.fillTriangle(x, y + 6, x - 5, y - 3, x + 5, y - 3, c);
      break;
    case MK_HEART:   heart(x, y - 2, 4, c); break;
    case MK_BLOCK:   tft.fillRect(x - 4, y - 4, 8, 8, c); break;
    case MK_DIAMOND:
      tft.fillTriangle(x - 5, y, x + 5, y, x, y - 6, c);
      tft.fillTriangle(x - 5, y, x + 5, y, x, y + 6, c);
      break;
    case MK_NOTE:
      tft.fillCircle(x - 2, y + 3, 3, c);
      tft.fillRect(x, y - 6, 2, 9, c);
      tft.fillRect(x, y - 6, 5, 2, c);
      break;
    default:      tft.fillCircle(x, y, 3, c);
  }
}

// ---------- loading screen ----------
constexpr int MAX_TRACKS = 500;

// Shows only the number of songs found so far
void drawLoading(bool force = false) {
  static uint32_t last = 0;
  if (!force && millis() - last < 100) return;
  last = millis();

  tft.setTextPadding(tft.width() - 20);
  tft.setTextSize(3);
  tft.setTextColor(C_TEXT, C_BG);
  tft.drawCentreString(String((unsigned)tracks.size()), tft.width() / 2, tft.height() / 2 - 24, 2);   // font 2, tripled
  tft.setTextSize(1);
  tft.setTextPadding(0);
}

// ---------- scanning ----------
// Reads only the directory entries. File::openNextFile() also opens every file,
// which is much slower on a card with lots of songs.
// dir is relative to the card root ("" is the root itself).
void scan(const String &dir, int depth) {
  DIR *d = opendir(("/sd" + dir).c_str());   // SD.begin() mounts the card at /sd
  if (!d) return;
  struct dirent *entry;
  while (tracks.size() < MAX_TRACKS && (entry = readdir(d)) != nullptr) {
    if (entry->d_name[0] == '.') continue;
    String name = entry->d_name;
    String path = dir + "/" + name;
    if (entry->d_type == DT_DIR) { if (depth < 3) scan(path, depth + 1); }
    else if (isAudio(name)) tracks.push_back(path);
    drawLoading();
  }
  closedir(d);
}

// ---------- screen ----------
String title(int i) {
  String n = tracks[i].substring(tracks[i].lastIndexOf('/') + 1);
  n = n.substring(0, n.lastIndexOf('.'));
  if (n.length() > 34) n = n.substring(0, 32) + "..";
  return n;
}

void message(const char *a, const char *b) {
  tft.fillScreen(C_BG);
  int w = tft.width(), h = vertical ? 150 : 76, y = vertical ? 80 : 46;
  tft.fillRoundRect(6, y, w - 12, h, 12, C_CARD);
  tft.setTextColor(C_TEXT, C_CARD);
  int next = drawWrapped(a, 18, y + 16, w - 36);
  tft.setTextColor(C_MUTED, C_CARD);
  drawWrapped(b, 18, next + 8, w - 36);
}

String folderOf(const String &path) {
  return path.substring(0, path.lastIndexOf('/'));
}

// Songs must already be sorted by folder
void buildAlbums() {
  int n = tracks.size();
  albums.push_back({"All songs", 0, n});
  for (int i = 0, j = 0; i < n; i = j) {
    String folder = folderOf(tracks[i]);
    while (j < n && folderOf(tracks[j]) == folder) j++;
    String name = folder.substring(folder.lastIndexOf('/') + 1);
    if (name.length() == 0) name = "Loose songs";   // files not in any folder
    if (name.length() > 28) name = name.substring(0, 26) + "..";
    albums.push_back({name, i, j - i});
  }
}

void drawAlbums() {
  int n = rows(), w = tft.width();
  int top = (albumCursor / n) * n;
  for (int r = 0; r < n; r++) {
    int a = top + r, y = listTop() + r * ROW_H;
    bool sel = a == albumCursor;
    backdrop(0, y, w, ROW_H);
    if (a >= (int)albums.size()) continue;
    if (sel) panel(6, y, w - 12, 21, 5, C_CARD);
    bool on = playing >= 0 && albums[a].first == queueFirst && albums[a].count == queueCount;
    if (on) playingMark(17, y + 10, C_MINT);
    tft.setTextColor(isRainbow() ? (sel ? C_TEXT : RAINBOW[a % 6])
                                 : on ? C_MINT : sel ? C_TEXT : C_MUTED);
    tft.drawString(fit(albums[a].name, w - 72), 26, y + 3, 2);
    tft.setTextColor(C_MUTED);
    tft.drawRightString(String(albums[a].count), w - 16, y + 3, 2);
  }
}

void drawSettings() {
  const char *names[] = {"Theme", "Brightness", "Lights", "Layout", "Sleep", "< done"};
  int w = tft.width();
  for (int r = 0; r < SET_COUNT; r++) {
    int y = listTop() + r * ROW_H;
    bool sel = r == settingRow;
    backdrop(0, y, w, ROW_H);
    if (sel) {
      panel(6, y, w - 12, 21, 5, C_CARD);
      playingMark(17, y + 10, C_MINT);
    }
    tft.setTextColor(sel ? C_TEXT : C_MUTED);
    tft.drawString(names[r], 26, y + 3, 2);

    String v = r == SET_THEME ? String(THEMES[theme].name)
             : r == SET_BRIGHTNESS ? String(brightness * 10) + "%"
             : r == SET_LIGHTS ? String(ledsOn ? "on" : "off")
             : r == SET_LAYOUT ? String(vertical ? "tall" : "wide") : String("");
    if (sel && editing) v = String("< ") + v + " >";
    tft.setTextColor(sel && editing ? C_LAVENDER : sel ? C_TEXT : C_MUTED);
    tft.drawRightString(v, w - 16, y + 3, 2);
  }
}

void drawList() {
  if (mode == SETTINGS) { drawSettings(); return; }
  if (inAlbums) { drawAlbums(); return; }
  int cur = cursorPos - viewFirst + 1;   // row 0 is "back"
  int n = rows(), w = tft.width();
  int top = (cur / n) * n;
  for (int r = 0; r < n; r++) {
    int i = viewFirst - 1 + top + r, y = listTop() + r * ROW_H;
    bool sel = i == cursorPos;
    backdrop(0, y, w, ROW_H);
    if (i >= viewFirst + viewCount) continue;
    if (sel) panel(6, y, w - 12, 21, 5, C_CARD);
    if (i < viewFirst) {
      tft.setTextColor(sel ? C_TEXT : C_LAVENDER);
      tft.drawString("< back to albums", 26, y + 3, 2);
      continue;
    }
    if (i == playing) playingMark(17, y + 10, C_MINT);
    tft.setTextColor(isRainbow() ? (sel ? C_TEXT : RAINBOW[i % 6])
                                 : i == playing ? C_MINT : sel ? C_TEXT : C_MUTED);
    tft.drawString(fit(title(i), w - 36), 26, y + 3, 2);
  }
}

// Back, play/pause and forward pills. The one the dial has chosen is filled with the accent colour.
void drawControls() {
  if (mode == SETTINGS) return;   // the settings list uses this space
  const int m = tft.height() - 16;   // vertical middle of the row
  backdrop(0, tft.height() - 33, tft.width(), 33);
  for (int b = BACK; b <= FORWARD; b++) {
    bool sel = mode == CONTROLS && control == b;
    int w = b == PLAY_PAUSE ? (vertical ? 62 : 84) : (vertical ? 46 : 64);
    int cx = tft.width() / 2 + (b - PLAY_PAUSE) * (vertical ? 58 : 88);
    uint16_t fg = sel ? C_BG : C_TEXT;
    uint16_t pill = sel ? C_LAVENDER : C_CARD;
    if (isRainbow()) {          // coloured pills, white when chosen
      pill = sel ? C_TEXT : RAINBOW[b == BACK ? 0 : b == PLAY_PAUSE ? 3 : 4];
      fg = C_BG;
    }
    if (look().scene == SC_SNOW) {
      iceButton(cx, m, w, sel);
      fg = sel ? TFT_WHITE : C_TEXT;
    } else if (look().button == BTN_BUBBLE) {
      bubble(cx, m, b == PLAY_PAUSE ? 16 : 15, sel ? C_LAVENDER : mix(110, C_LAVENDER, C_CARD));
      if (!sel) fg = C_TEXT;
    } else {
      panel(cx - w / 2, m - 15, w, 30, 15, pill);
    }

    if (b == BACK) {             // double arrow
      tft.fillTriangle(cx - 11, m, cx, m - 8, cx, m + 8, fg);
      tft.fillTriangle(cx, m, cx + 11, m - 8, cx + 11, m + 8, fg);
    } else if (b == FORWARD) {
      tft.fillTriangle(cx + 11, m, cx, m - 8, cx, m + 8, fg);
      tft.fillTriangle(cx, m, cx - 11, m - 8, cx - 11, m + 8, fg);
    } else if (playing >= 0 && !paused) {   // solid pause
      tft.fillRect(cx - 8, m - 8, 6, 17, fg);
      tft.fillRect(cx + 3, m - 8, 6, 17, fg);
    } else {                                // solid play
      tft.fillTriangle(cx - 5, m - 9, cx - 5, m + 9, cx + 9, m, fg);
    }
  }
}

void drawHeader() {
  int w = tft.width();
  int modeX = vertical ? 6 : 84, volX = vertical ? w - 50 : 198, line = vertical ? 27 : 5;
  backdrop(0, 0, w, listTop());

  uint16_t pill = playing < 0 ? C_MUTED : paused ? C_PEACH : C_MINT;
  panel(6, 3, 68, 20, 10, pill);
  tft.setTextColor(C_BG);
  tft.drawCentreString(playing < 0 ? "stopped" : paused ? "paused" : "playing", 40, 5, 2);

  String m = mode == TRACKS ? (inAlbums ? "albums" : "tracks") : mode == CONTROLS ? "buttons"
           : mode == VOLUME ? "volume" : "settings";
  // Pad with spaces so a shorter label always paints over a longer one
  while (tft.textWidth(m, 2) < 108) m += ' ';
  tft.setTextColor(C_LAVENDER);
  tft.drawString(m, modeX, line, 2);

  tft.setTextColor(C_MUTED);
  tft.drawString("vol " + String(volume) + "   ", volX, line, 2);

  // battery icon and percentage
  tft.drawRoundRect(w - 70, 7, 24, 12, 3, C_MUTED);
  tft.fillRect(w - 46, 10, 2, 6, C_MUTED);
  if (battery > 0) tft.fillRect(w - 68, 9, max(1, battery * 20 / 100), 8, battery <= 20 ? C_PEACH : C_MINT);
  tft.drawString(battery < 0 ? String("--") : String(battery) + "%", w - 39, 5, 2);

  drawControls();   // every state change redraws the header, so the buttons stay in step
}

void drawProgress() {
  if (mode == SETTINGS) return;
  uint32_t cur = playing < 0 ? 0 : audio.getAudioCurrentTime();
  uint32_t len = playing < 0 ? 0 : audio.getAudioFileDuration();
  int W = tft.width(), y = tft.height() - 52;
  int barX = vertical ? 46 : 54, barW = W - 2 * barX;
  int w = len ? (int)min<uint32_t>(barW, cur * barW / len) : 0;
  char now[16], total[16];
  snprintf(now, sizeof(now), "%u:%02u", (unsigned)(cur / 60), (unsigned)(cur % 60));
  snprintf(total, sizeof(total), "%u:%02u", (unsigned)(len / 60), (unsigned)(len % 60));

  // elapsed time, bar, total time on one line
  backdrop(0, y, W, 18);
  tft.setTextColor(C_MUTED);
  tft.drawString(now, 8, y + 1, 2);
  tft.drawRightString(total, W - 8, y + 1, 2);
  tft.fillRoundRect(barX, y + 6, barW, 6, 3, C_CARD);
  if (isRainbow()) {
    int seg = (barW + 5) / 6;   // all six colours across the bar
    for (int x = 0; x < w; x += seg) tft.fillRect(barX + x, y + 6, min(seg, w - x), 6, RAINBOW[x / seg]);
  } else if (w > 0) tft.fillRoundRect(barX, y + 6, max(w, 6), 6, 3, C_LAVENDER);
}

// ---------- screen timeout, LEDs, power ----------
void setBacklight(bool on) {
  analogWrite(PIN_BL, on ? brightness * 255 / 10 : 0);
}

void setScreen(bool on) {
  screenOn = on;
  setBacklight(on);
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
      leds.setPixelColor(i, leds.ColorHSV(THEMES[theme].ledHue + i * THEMES[theme].ledStep,
                                          THEMES[theme].ledSat, 255));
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
  // Take the pin back from the dimming (PWM) hardware, so it can be held low in sleep
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcDetach(PIN_BL);
#else
  ledcDetachPin(PIN_BL);
#endif
  pinMode(PIN_BL, OUTPUT);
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

// ---------- startup animation and theme changes ----------
// "Audio Player" bouncing around like the DVD logo, changing colour at each wall
void startupAnimation() {
  const Theme &t = THEMES[theme];
  const uint16_t colors[] = {C_LAVENDER, C_MINT, C_PEACH, C_TEXT};
  constexpr int M = 6;   // margin around the text that erases the previous frame

  tft.fillScreen(C_BG);
  tft.setTextSize(2);
  int w = tft.textWidth(vertical ? "Player" : "Audio Player", 2) + 2 * M;
  int h = (vertical ? 64 : 32) + 2 * M;
  tft.setTextSize(1);

  TFT_eSprite logo(&tft);
  logo.createSprite(w, h);
  logo.setTextSize(2);

  int minX = -M, maxX = tft.width() - w + M, minY = -M, maxY = tft.height() - h + M;
  int x = 20, y = 20, dx = 4, dy = 3, color = 0;
  uint8_t glow = 255;

  uint32_t start = millis();
  while (millis() - start < 5000) {
    x += dx;
    y += dy;
    bool hit = false;
    if (x <= minX || x >= maxX) { x = constrain(x, minX, maxX); dx = -dx; hit = true; }
    if (y <= minY || y >= maxY) { y = constrain(y, minY, maxY); dy = -dy; hit = true; }
    if (hit) { color = (color + 1) % 4; glow = 255; }

    logo.fillSprite(C_BG);
    logo.setTextColor(colors[color], C_BG);
    if (vertical) {
      logo.drawString("Audio", M, M, 2);
      logo.drawString("Player", M, M + 32, 2);
    } else logo.drawString("Audio Player", M, M, 2);
    logo.pushSprite(x, y);

    // Lights flash on each bounce, then fade
    for (int n = 0; n < LED_COUNT; n++)
      leds.setPixelColor(n, leds.ColorHSV(t.ledHue + color * 9000, t.ledSat, glow));
    leds.show();
    glow = glow * 9 / 10;
    delay(20);
  }

  logo.deleteSprite();
  leds.clear();
  leds.show();
  tft.fillScreen(C_BG);
}

void changeTheme(int step) {
  theme = ((theme + step) % THEME_COUNT + THEME_COUNT) % THEME_COUNT;
  prefs.putInt("theme", theme);
  applyTheme();
  tft.resetViewport();
  tft.fillScreen(TFT_BLACK);   // wipe everything left from the old theme
  clearScreen();
  drawHeader();
  drawList();
  drawProgress();
}

void setVertical(bool on) {
  if (on == vertical) return;
  vertical = on;
  prefs.putBool("vert", vertical);

  setBacklight(false);           // dark while everything is redrawn
  tft.resetViewport();
  tft.fillScreen(TFT_BLACK);
  tft.setRotation(vertical ? ROT_VERTICAL : ROT_HORIZONTAL);
  tft.fillScreen(TFT_BLACK);
  clearScreen();
  drawHeader();
  drawList();
  drawProgress();
  delay(150);
  setBacklight(true);
}

// ---------- settings ----------
void setMode(int next) {
  bool wasSettings = mode == SETTINGS;
  mode = next;
  editing = false;
  if (mode == SETTINGS) settingRow = 0;
  if (wasSettings || mode == SETTINGS) {
    clearScreen();
    drawHeader();
    drawList();
    drawProgress();
  } else {
    drawHeader();
  }
}

void changeSetting(int c) {
  if (settingRow == SET_THEME) {
    changeTheme(c);
    return;
  }
  if (settingRow == SET_BRIGHTNESS) {
    brightness = constrain(brightness + c, 1, 10);
    prefs.putInt("bright", brightness);
    setBacklight(true);
  }
  drawSettings();
}

void clickSetting() {
  if (settingRow == SET_THEME || settingRow == SET_BRIGHTNESS) {
    editing = !editing;
    drawSettings();
  } else if (settingRow == SET_LIGHTS) {
    ledsOn = !ledsOn;
    drawSettings();
  } else if (settingRow == SET_LAYOUT) {
    setVertical(!vertical);
  } else if (settingRow == SET_SLEEP) {
    powerOff();
  } else {
    setMode(TRACKS);
  }
}

// ---------- playback ----------
// Tries each file once, so unreadable files are skipped without looping forever
// i is a song number; playback stays inside the album being played
void play(int i, int step = 1) {
  int n = queueCount;
  audio.stopSong();
  paused = false;
  playing = -1;
  for (int tries = 0; tries < n && playing < 0; tries++, i += step) {
    i = queueFirst + ((i - queueFirst) % n + n) % n;
    if (!inAlbums && i >= viewFirst && i < viewFirst + viewCount) cursorPos = i;
    if (audio.connecttoFS(SD, tracks[i].c_str())) playing = i;
    else Serial.println("Could not open " + tracks[i]);
  }
  drawHeader();
  drawList();
}

void openAlbum() {
  viewFirst = albums[albumCursor].first;
  viewCount = albums[albumCursor].count;
  cursorPos = (playing >= viewFirst && playing < viewFirst + viewCount) ? playing : viewFirst;
  inAlbums = false;
  drawHeader();
  drawList();
}

void showAlbums() {
  inAlbums = true;
  drawHeader();
  drawList();
}

// Start playing whatever is highlighted
void startHere() {
  if (inAlbums) openAlbum();
  queueFirst = viewFirst;
  queueCount = viewCount;
  play(max(cursorPos, viewFirst));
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

  prefs.begin("player");
  theme = constrain(prefs.getInt("theme", 0), 0, THEME_COUNT - 1);
  applyTheme();
  brightness = constrain(prefs.getInt("bright", 10), 1, 10);

  tft.init();
  vertical = prefs.getBool("vert", false);
  tft.setRotation(vertical ? ROT_VERTICAL : ROT_HORIZONTAL);
  tft.fillScreen(C_BG);
  setBacklight(true);
  startupAnimation();

  drawLoading(true);
  if (!SD.begin(PIN_SD_CS, tft.getSPIinstance(), 20000000)) {
    message("No SD card found.", "Use FAT32 (32 GB or less), then press RST.");
    while (true) delay(1000);
  }
  tracks.reserve(MAX_TRACKS);
  uint32_t scanStart = millis();
  scan("", 0);
  Serial.printf("Found %u songs in %lu ms\n", (unsigned)tracks.size(), (unsigned long)(millis() - scanStart));
  if (tracks.empty()) {
    message("No audio files found.", "Add MP3/WAV/FLAC/M4A/AAC, then press RST.");
    while (true) delay(1000);
  }
  std::sort(tracks.begin(), tracks.end(),
            [](const String &a, const String &b) {
              // by folder first, so each album's songs stay together
              int f = strcasecmp(folderOf(a).c_str(), folderOf(b).c_str());
              return f != 0 ? f < 0 : strcasecmp(a.c_str(), b.c_str()) < 0;
            });
  buildAlbums();
  viewCount = queueCount = tracks.size();
  drawLoading(true);   // final count
  delay(700);   // long enough to read the final count

  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  pinMode(PIN_ENC_KEY, INPUT_PULLUP);
  pinMode(PIN_SIDE_KEY, INPUT_PULLUP);
  encState = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);
  attachInterrupt(PIN_ENC_A, readEncoder, CHANGE);
  attachInterrupt(PIN_ENC_B, readEncoder, CHANGE);

  audio.setPinout(PIN_BCLK, PIN_LRCLK, PIN_DOUT);
  audio.setVolume(volume);   // 0..21

  clearScreen();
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
      if (inAlbums) {
        int n = albums.size();
        albumCursor = ((albumCursor + c) % n + n) % n;
      } else {
        int n = viewCount + 1;   // songs plus the back row
        int row = ((cursorPos - viewFirst + 1 + c) % n + n) % n;
        cursorPos = viewFirst - 1 + row;
      }
      drawList();
    } else if (mode == CONTROLS) {
      control = constrain(control + c, (int)BACK, (int)FORWARD);
      drawControls();
    } else if (mode == VOLUME) {
      volume = constrain(volume + c, 0, 21);
      audio.setVolume(volume);
      drawHeader();
    } else if (editing) {
      changeSetting(c);
    } else {
      settingRow = ((settingRow + c) % SET_COUNT + SET_COUNT) % SET_COUNT;
      drawSettings();
    }
  }

  int k = dialKey.poll();
  if (k && !wake()) {
    if (k == 2) { if (playing < 0) startHere(); else play(playing + 1); }
    else if (mode == SETTINGS) clickSetting();
    else if (mode == CONTROLS && control == BACK) { if (playing < 0) startHere(); else play(playing - 1, -1); }
    else if (mode == CONTROLS && control == FORWARD) { if (playing < 0) startHere(); else play(playing + 1); }
    else if (mode == TRACKS && inAlbums) openAlbum();
    else if (mode == TRACKS && cursorPos < viewFirst) showAlbums();
    else if (playing < 0 || (mode == TRACKS && cursorPos != playing)) startHere();
    else { audio.pauseResume(); paused = !paused; drawHeader(); }
  }

  int sk = sideKey.poll();
  if (sk && !wake()) {
    if (sk == 1) setMode((mode + 1) % MODE_COUNT);
    else if (playing < 0) startHere();
    else play(playing - 1, -1);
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
