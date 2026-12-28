// ============================================================
// AvionixForge - Generated Instrument Cluster Code
// ------------------------------------------------------------
// Panel       : HX8357
// Effective   : 480 x 320 px
// Color depth : 8-bit RGB332 (expanded to RGB565 on push)
// Rotation    : 0 deg  (setRotation = 1)
// Instruments : 39
// Generated   : 2026-12-28
// ============================================================

// ------------------------------------------------------------
// Section 1 : Includes & driver setup
// ------------------------------------------------------------
// Suppress -Waddress-of-packed-member warnings from MAVLink library headers.
// These are harmless alignment warnings inside the library itself, not in this code.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Waddress-of-packed-member"
#include <Adafruit_GFX.h>
#include <Adafruit_HX8357.h>
#include "hardware/clocks.h"  // for the clk_peri re-tie fix in setup()
#include <Fonts/TomThumb.h>  // compact font for small instruments
#include <Adafruit_NeoPixel.h>
#include <MAVLink.h>
#pragma GCC diagnostic pop


// Inner loops run from RAM on the RP2040: no waiting for the flash chip.
#if defined(ARDUINO_ARCH_RP2040)
#define HOT __attribute__((section(".time_critical.avionix"), noinline, optimize("O2")))
#else
#define HOT
#endif

// SPI Screen pins
#define TFT_CS    5
#define TFT_DC    4
#define TFT_RST   6
#define TFT_SCK   2
#define TFT_MOSI  3
#define TFT_BL    7  // backlight
#define SPI_HZ    62500000  // SPI clock; the library default (24 MHz) is far slower
// The clock can only be divided by 2, 4, 6...: take the nearest step, up to 7 %
// above SPI_HZ. (Asking for exactly 62.5 MHz on a 133 MHz board gives just 33.)
uint32_t spiClock() {
  uint32_t clk = clock_get_hz(clk_peri), div = 2;
  while (clk / div > SPI_HZ + SPI_HZ / 14) div += 2;
  return clk / div;
}

// Declared here because the framebuffer below is sized from them at
// construction time, which happens before Section 2 is reached.
#define SCREEN_W 480
#define SCREEN_H 320

// Onboard status LED: red = no MAVLink data recently, green = live.
// Lit immediately in setup(), before SPI/display init, so it works as a
// "the MCU is alive and running this sketch" heartbeat independent of the
// display - if this never lights, the fault is upload/board/power, not the
// screen wiring.
#define RGB_LED_PIN 16
#define MAVLINK_TIMEOUT_MS 3000
Adafruit_NeoPixel statusLed(1, RGB_LED_PIN, NEO_GRB + NEO_KHZ800);



// MAVLink UART
#define MAVLINK_SERIAL  Serial1
#define MAVLINK_BAUD    57600
// RX pin: 1  TX pin: 0  (routed in setup() below)
#define DEBUG_SERIAL    Serial

Adafruit_HX8357 tft = Adafruit_HX8357(TFT_CS, TFT_DC, TFT_RST);

// ------------------------------------------------------------
// Off-screen framebuffer (double buffering)
// ------------------------------------------------------------
// All drawing goes into RAM, then one bulk transfer pushes the finished
// frame - or rather the parts of it that changed. This removes flicker entirely
// and means a primitive costs a memory write instead of an SPI transaction.
//   480 x 320 @ 8bpp = 150.0 KB of 264 KB SRAM
// Same canvas and same pixels as GFXcanvas8, but the operations the instruments
// live on (fills, lines, single pixels) write straight into memory.
typedef uint8_t Px;
class FastCanvas : public GFXcanvas8 {
 public:
  FastCanvas(uint16_t w, uint16_t h) : GFXcanvas8(w, h) {}
  void drawPixel(int16_t x, int16_t y, uint16_t c) override;
  void writePixel(int16_t x, int16_t y, uint16_t c) override;
  void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override;
  void writeLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t c) override;
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override { if (w > 0 && h > 0) writeFillRect(x, y, w, h, c); }
  void drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override { writeFillRect(x, y, 1, h, c); }
  void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override { writeFillRect(x, y, w, 1, c); }
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override { writeFillRect(x, y, 1, h, c); }
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override { writeFillRect(x, y, w, 1, c); }
  void fillScreen(uint16_t c) override { writeFillRect(0, 0, SCREEN_W, SCREEN_H, c); }
  void fillCircle(int16_t x0, int16_t y0, int16_t r, uint16_t c);
  void ditherSpan(int x0, int x1, int y, uint16_t c);
};
void HOT FastCanvas::drawPixel(int16_t x, int16_t y, uint16_t c) {
  if ((uint16_t)x < SCREEN_W && (uint16_t)y < SCREEN_H) ((Px *)getBuffer())[y * SCREEN_W + x] = c;
}
void HOT FastCanvas::writePixel(int16_t x, int16_t y, uint16_t c) {
  if ((uint16_t)x < SCREEN_W && (uint16_t)y < SCREEN_H) ((Px *)getBuffer())[y * SCREEN_W + x] = c;
}
void HOT FastCanvas::writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) {
  if (w < 0) { x += w + 1; w = -w; }
  if (h < 0) { y += h + 1; h = -h; }
  int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > SCREEN_W) x1 = SCREEN_W;
  if (y1 > SCREEN_H) y1 = SCREEN_H;
  int n = x1 - x0, rows = y1 - y0;
  if (n <= 0 || rows <= 0) return;
  Px *p = (Px *)getBuffer() + y0 * SCREEN_W + x0;
  if (n == 1) { do { *p = c; p += SCREEN_W; } while (--rows); return; }
  if (n == SCREEN_W) { n *= rows; rows = 1; }
  uint32_t v = (c & 0xFF) * 0x1010101u;
  for (; rows; rows--, p += SCREEN_W) {
    Px *q = p; int k = n;
    while (((uintptr_t)q & 3) && k) { *q++ = c; k--; }
    uint32_t *d = (uint32_t *)q;
    for (; k >= 32; k -= 32, d += 8) { d[0] = v; d[1] = v; d[2] = v; d[3] = v; d[4] = v; d[5] = v; d[6] = v; d[7] = v; }
    for (; k >= 4; k -= 4) *d++ = v;
    q = (Px *)d;
    while (k-- > 0) *q++ = c;
  }
}
void HOT FastCanvas::writeLine(int16_t ax, int16_t ay, int16_t bx, int16_t by, uint16_t c) {   // the library's Bresenham
  int x0 = ax, y0 = ay, x1 = bx, y1 = by, t;
  bool steep = abs(y1 - y0) > abs(x1 - x0);
  if (steep) { t = x0; x0 = y0; y0 = t; t = x1; x1 = y1; y1 = t; }
  if (x0 > x1) { t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
  int dx = x1 - x0, dy = abs(y1 - y0), err = dx / 2, ys = y0 < y1 ? 1 : -1;
  int W = steep ? SCREEN_H : SCREEN_W, H = steep ? SCREEN_W : SCREEN_H;
  Px *buf = (Px *)getBuffer();
  int along = steep ? SCREEN_W : 1, across = (steep ? 1 : SCREEN_W) * ys;
  if (x0 >= 0 && x1 < W && y0 >= 0 && y1 >= 0 && y0 < H && y1 < H) {   // completely on the screen
    Px *p = buf + x0 * along + y0 * (steep ? 1 : SCREEN_W);
    for (int k = dx; k >= 0; k--) { *p = c; p += along; err -= dy; if (err < 0) { p += across; err += dx; } }
    return;
  }
  for (; x0 <= x1; x0++) {
    if (x0 >= 0 && x0 < W && y0 >= 0 && y0 < H) buf[x0 * along + y0 * (steep ? 1 : SCREEN_W)] = c;
    err -= dy; if (err < 0) { y0 += ys; err += dx; }
  }
}
// The library's circle, in rows instead of columns: memory is written in sequence.
void HOT FastCanvas::fillCircle(int16_t x0, int16_t y0, int16_t r, uint16_t c) {
  writeFillRect(x0 - r, y0, 2 * r + 1, 1, c);
  int f = 1 - r, ddx = 1, ddy = -2 * r, x = 0, y = r, px = x, py = y;
  while (x < y) {
    if (f >= 0) { y--; ddy += 2; f += ddy; }
    x++; ddx += 2; f += ddx;
    if (x < y + 1) { writeFillRect(x0 - y, y0 + x, 2 * y + 1, 1, c); writeFillRect(x0 - y, y0 - x, 2 * y + 1, 1, c); }
    if (y != py) { writeFillRect(x0 - px, y0 + py, 2 * px + 1, 1, c); writeFillRect(x0 - px, y0 - py, 2 * px + 1, 1, c); py = y; }
    px = x;
  }
}
void HOT FastCanvas::ditherSpan(int x0, int x1, int y, uint16_t c) {
  if ((unsigned)y >= SCREEN_H) return;
  if (x0 < 0) x0 = 0;
  if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
  if ((x0 ^ y) & 1) x0++;
  Px *p = (Px *)getBuffer() + y * SCREEN_W + x0;
  for (int k = x1 - x0; k >= 0; k -= 2, p += 2) *p = c;
}
FastCanvas fb(SCREEN_W, SCREEN_H);
#define GFX fb          // instrument code draws into the canvas


// ------------------------------------------------------------
// Section 2 : Screen & palette constants
// ------------------------------------------------------------
#define SCREEN_ROT 1

// Set to 1 if instruments overlap or use rotation, so stale pixels outside
// an instrument's own rectangle would otherwise linger. Costs a full-screen
// repaint every frame. Auto-detected from this design: this design has a rotating and/or overlapping instrument, so this is ON by default.
#define FULL_CLEAR 1
// Set to 1 to bypass instruments and cycle solid colours - proves the panel
// and wiring work independently of any drawing code.
#define DISPLAY_TEST 0
// Redraw interval in ms. Lower = smoother, but a full colour repaint is
// bandwidth-bound, so going below the panel's transfer time gains nothing.
#define DRAW_INTERVAL_MS 20

#define C_BG      0x00  // canvas background (#02060f)
// "Skip drawing" marker. Deliberately NOT the background colour, or anything
// set to the same colour as the background would silently not be drawn.
#define C_TRANSPARENT 0x0100  // outside the 8-bit colour range

// ------------------------------------------------------------
// Section 3 : Telemetry state
// ------------------------------------------------------------
// Every float starts out as NAN, meaning "the flight controller never sent
// this" - instruments then show "--" instead of a made-up number.
struct MavlinkData {
  float roll, pitch, yaw, yawspeed;
  float alt, relAlt, airspeed, groundspeed, heading, throttle, climb;
  float voltage, current, temperature, pressure, hdop;
  float battery_remaining, rssi, satellites;
  float rpm, slip;
  int flight_mode;        // MAVLink custom_mode, -1 = not received yet
  int vehicleType;        // MAV_TYPE from the heartbeat - decides which list of mode names applies
  char flightModeStr[16]; // CRSF sends flight mode as ASCII text, not a numeric mode like MAVLink's custom_mode
  int rcChan[16];         // raw PWM (typically ~1000-2000us) per RC channel, stored 0-indexed; 0 = no data
  double lat, lon;        // current GPS position (degrees), only meaningful while gpsValid
  bool gpsValid;
  double homeLat, homeLon;
  bool homeSet, homeFromFC; // homeFromFC: sent by the flight controller, not derived from GPS here
  float homeAlt;
  bool armed;
  MavlinkData() {
    memset(this, 0, sizeof(*this));
    roll = pitch = yaw = yawspeed = NAN;
    alt = relAlt = airspeed = groundspeed = heading = throttle = climb = NAN;
    voltage = current = temperature = pressure = hdop = NAN;
    battery_remaining = rssi = satellites = rpm = slip = homeAlt = NAN;
    flight_mode = -1;
  }
};
// rx is written by the telemetry receiver, mav is what the instruments draw.
// syncTelemetry() copies one to the other between frames, so a frame never
// mixes old and new values, and demo values (which only ever go into mav)
// are gone completely the moment real data exists.
MavlinkData rx, mav;
volatile uint32_t rxSeq = 0;         // odd while the receiver is in the middle of an update
volatile unsigned long lastRx = 0;   // millis() of the last message from the aircraft
volatile bool linkSeen = false;      // true for good once the first one arrived

// Signed difference: the receiver may stamp lastRx a moment after this
// function read the clock, which must not look like a 49-day-old message.
bool telemetryOk() { unsigned long last = lastRx; return linkSeen && (long)(millis() - last) < MAVLINK_TIMEOUT_MS; }
void rxBegin() { rxSeq = rxSeq + 1; __dmb(); }
void rxEnd()   { __dmb(); rxSeq = rxSeq + 1; }
void rxAlive() { lastRx = millis(); linkSeen = true; }
void syncTelemetry() {
  for (int tries = 0; tries < 200; tries++) {
    uint32_t s = rxSeq;
    if (s & 1) { delayMicroseconds(5); continue; }
    __dmb(); memcpy((void*)&mav, (const void*)&rx, sizeof(mav)); __dmb();
    if (rxSeq == s) return;
  }
}
// NAN (no data) -> a usable number, for geometry that needs one.
static inline float nz(float v, float d=0) { return isnan(v) ? d : v; }
// True when the numbers on screen can't be trusted: the link was lost, or
// never existed and there is no demo data to show either.
bool showNoData() { return linkSeen ? !telemetryOk() : false; }


// ------------------------------------------------------------
// Section 4 : Geometry helpers (rotation-aware drawing)
// ------------------------------------------------------------
// Float -> pixel, always rounding down (a plain (int) cast rounds toward zero,
// which shifts anything left of / above an instrument's centre by a pixel).
static inline int fl(float v) { return (int)floorf(v); }


// ---- Sending the frame ----
// The screen is divided into 16x8 tiles. Only tiles that differ from what the
// panel already shows are sent - usually a fraction of the screen, and sending
// is the slowest part of a frame. One row of tiles per frame is sent in any
// case, so a glitch on the wires disappears by itself within a second or so.
const int TILES_X = (SCREEN_W + 15) / 16, TILES_Y = (SCREEN_H + 7) / 8, ROW_BYTES = 480;
// The canvas holds RGB332; the panel wants RGB565.
static uint16_t rgb565Of[256];
void initColorTable() {
  for (int c = 0; c < 256; c++) {
    int r = c & 0xE0, g = (c & 0x1C) << 3, b = (c & 0x03) << 6;
    r |= (r >> 3) | (r >> 6); g |= (g >> 3) | (g >> 6); b |= (b >> 2) | (b >> 4) | (b >> 6);
    rgb565Of[c] = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }
}
void HOT expandRow(uint16_t *out, const uint8_t *row, int x, int n) {
  const uint8_t *p = row + x; const uint16_t *lut = rgb565Of;
  for (int i = 0; i < n; i++) out[i] = lut[p[i]];
}
uint32_t HOT tileSum(const uint8_t *p, int bytes, int rows) {
  uint32_t h = 0x811C9DC5, k = 0x9E3779B1;
  __asm__("" : "+r"(k));   // or the compiler replaces the one-cycle multiplication with a dozen shifts
  for (; rows; rows--, p += ROW_BYTES) {
    const uint32_t *q = (const uint32_t *)p, *e = (const uint32_t *)(p + bytes);
    for (; e - q >= 4; q += 4) {
      h = (h ^ q[0]) * k; h = (h >> 15) | (h << 17);
      h = (h ^ q[1]) * k; h = (h >> 15) | (h << 17);
      h = (h ^ q[2]) * k; h = (h >> 15) | (h << 17);
      h = (h ^ q[3]) * k; h = (h >> 15) | (h << 17);
    }
    while (q < e) { h = (h ^ *q++) * k; h = (h >> 15) | (h << 17); }
  }
  return h;
}
void pushFrame(const uint8_t *buf) {
  static uint32_t shown[TILES_X * TILES_Y];
  static bool first = true;
  static int refresh = 0;
  static uint16_t line[SCREEN_W];
  if (first) initColorTable();
  tft.startWrite();
  for (int ty = 0; ty < TILES_Y; ty++) {
    int y = ty * 8, rows = min(8, SCREEN_H - y), from = -1;
    const uint8_t *band = (const uint8_t *)buf + y * ROW_BYTES;
    for (int tx = 0; tx <= TILES_X; tx++) {
      bool send = false;
      if (tx < TILES_X) {
        uint32_t &old = shown[ty * TILES_X + tx];
        uint32_t sum = tileSum(band + tx * 16, min(16, ROW_BYTES - tx * 16), rows);
        send = first || ty == refresh || sum != old;
        old = sum;
      }
      if (send) { if (from < 0) from = tx; continue; }
      if (from < 0) continue;
      int x = from * 16, n = min(tx * 16, SCREEN_W) - x;   // neighbouring tiles go out together
      tft.setAddrWindow(x, y, n, rows);
      for (int r = 0; r < rows; r++) {
        expandRow(line, band + r * ROW_BYTES, x, n); tft.writePixels(line, n);
      }
      from = -1;
    }
  }
  tft.endWrite();
  first = false;
  refresh = (refresh + 1) % TILES_Y;
}
// Sine from a table with one entry per half degree and interpolation: more than
// twice as fast as sinf() on a chip without a floating point unit, exact at
// every half degree and within 0.00001 in between. Values are scaled by 2^24.
const int32_t SINE[181] = {0,146407,292803,439176,585516,731812,878052,1024225,1170319,1316325,1462231,1608025,1753697,1899235,2044628,2189866,2334937,2479830,2624535,2769039,2913333,3057405,3201244,3344839,3488179,3631254,3774052,3916563,4058776,4200679,4342263,4483516,4624427,4764987,4905183,5045006,5184445,5323489,5462127,5600350,5738146,5875505,6012416,6148870,6284856,6420363,6555381,6689899,6823909,6957398,7090358,7222778,7354647,7485957,7616697,7746856,7876426,8005396,8133756,8261496,8388608,8515081,8640905,8766071,8890570,9014392,9137527,9259966,9381700,9502720,9623016,9742579,9861400,9979470,10096781,10213322,10329086,10444063,10558244,10671622,10784187,10895930,11006844,11116920,11226149,11334523,11442034,11548673,11654434,11759306,11863283,11966357,12068519,12169763,12270079,12369461,12467901,12565392,12661926,12757495,12852093,12945712,13038346,13129986,13220627,13310260,13398880,13486480,13573053,13658592,13743091,13826543,13908942,13990283,14070557,14149760,14227886,14304928,14380881,14455739,14529495,14602146,14673684,14744105,14813402,14881572,14948609,15014507,15079262,15142868,15205322,15266617,15326749,15385715,15443509,15500126,15555564,15609817,15662880,15714752,15765426,15814900,15863169,15910231,15956081,16000715,16044131,16086326,16127295,16167036,16205546,16242822,16278861,16313660,16347217,16379529,16410594,16440408,16468971,16496280,16522332,16547127,16570661,16592933,16613941,16633685,16652161,16669370,16685309,16699977,16713374,16725497,16736348,16745923,16754223,16761248,16766996,16771467,16774661,16776577,16777216};
int32_t HOT sineOf(int32_t a) {   // a: angle in 1/4096 of a half degree
  a %= 720 * 4096; if (a < 0) a += 720 * 4096;
  bool neg = a >= 360 * 4096; if (neg) a -= 360 * 4096;
  if (a > 180 * 4096) a = 360 * 4096 - a;
  int i = a >> 12, f = a & 4095;
  int32_t v = SINE[i]; if (f) v += ((SINE[i + 1] - v) * f) >> 12;
  return neg ? -v : v;
}
float sinFast(float rad) { return sineOf(((int32_t)(rad * 7509872.3f) + 8) >> 4) * (1.0f / 16777216); }
float cosFast(float rad) { return sineOf((((int32_t)(rad * 7509872.3f) + 8) >> 4) + 180 * 4096) * (1.0f / 16777216); }
const float RAD = 0.017453293f;   // degrees to radians
void rotPoint(int cx, int cy, float dx, float dy, float rot, int &rx, int &ry) {
  float rad = rot * RAD;
  float c = cosFast(rad), s = sinFast(rad);
  rx = cx + dx * c - dy * s;
  ry = cy + dx * s + dy * c;
}
// Draw an arc as straight segments rather than pixel-by-pixel. One address
// window per segment instead of per pixel, and two trig calls per vertex
// instead of two per pixel. This is the single biggest drawing win on RP2040,
// which has no FPU.
void drawArc(int cx, int cy, int radius, float startDeg, float endDeg, uint16_t color, int thickness=1) {
  if (radius <= 0) return;
  float sweep = endDeg - startDeg;
  int segs = (int)(fabsf(sweep) * radius / 180.0f);   // ~3 px per segment
  if (segs < 2)   segs = 2;
  if (segs > 160) segs = 160;
  int32_t a0 = lroundf(startDeg * 8192), sw = lroundf(sweep * 8192);
  int rStart = radius - thickness/2;
  GFX.startWrite();
  for (int t = 0; t < thickness; t++) {
    int rr = rStart + t, px = 0, py = 0;
    if (rr <= 0) continue;
    for (int i = 0; i <= segs; i++) {
      int32_t a = a0 + sw * i / segs;
      int nx = (cx * 65536 + (sineOf(a + 180 * 4096) >> 8) * rr) / 65536, ny = (cy * 65536 + (sineOf(a) >> 8) * rr) / 65536;
      if (i) GFX.drawLine(px, py, nx, ny, color);
      px = nx; py = ny;
    }
  }
  GFX.endWrite();
}

void rotLine(int cx, int cy, float x1, float y1, float x2, float y2, float rot, uint16_t color) {
  if (rot == 0) { GFX.drawLine(x1, y1, x2, y2, color); return; }
  int rx1, ry1, rx2, ry2;
  rotPoint(cx, cy, x1-cx, y1-cy, rot, rx1, ry1);
  rotPoint(cx, cy, x2-cx, y2-cy, rot, rx2, ry2);
  GFX.drawLine(rx1, ry1, rx2, ry2, color);
}

// Variable-width line at any angle between two arbitrary points - GFX has
// no native stroke-width concept, so thickness is approximated with
// multiple 1px lines offset along the perpendicular direction.
void thickLine(float x1, float y1, float x2, float y2, int lw, uint16_t color) {
  float dx = x2-x1, dy = y2-y1;
  float len = sqrtf(dx*dx+dy*dy);
  float px = (len>0) ? -dy/len : 0, py = (len>0) ? dx/len : 1;
  GFX.startWrite();
  for (int i=0;i<lw;i++) {
    float off = i - (lw-1)/2.0f;
    GFX.drawLine((int)(x1+px*off), (int)(y1+py*off), (int)(x2+px*off), (int)(y2+py*off), color);
  }
  GFX.endWrite();
}

// Rotated rectangle: GFX has no native concept of this, so the 4 corners
// are computed directly and the shape is filled as two triangles / outlined
// as 4 lines - same approach as the editor's JS version.
void rotatedRectCorners(int cx, int cy, float w, float h, float rotDeg, int rx[4], int ry[4]) {
  float hw = w/2, hh = h/2;
  float lx[4] = {-hw, hw, hw, -hw}, ly[4] = {-hh, -hh, hh, hh};
  for (int i = 0; i < 4; i++) rotPoint(cx, cy, lx[i], ly[i], rotDeg, rx[i], ry[i]);
}
void fillRotatedRect(int cx, int cy, float w, float h, float rotDeg, uint16_t color) {
  int rx[4], ry[4];
  rotatedRectCorners(cx, cy, w, h, rotDeg, rx, ry);
  GFX.fillTriangle(rx[0],ry[0], rx[1],ry[1], rx[2],ry[2], color);
  GFX.fillTriangle(rx[0],ry[0], rx[2],ry[2], rx[3],ry[3], color);
}
void drawRotatedRectOutline(int cx, int cy, float w, float h, float rotDeg, uint16_t color) {
  int rx[4], ry[4];
  rotatedRectCorners(cx, cy, w, h, rotDeg, rx, ry);
  GFX.startWrite();
  for (int i = 0; i < 4; i++) GFX.drawLine(rx[i], ry[i], rx[(i+1)%4], ry[(i+1)%4], color);
  GFX.endWrite();
}

// Rotated triangle (upward-pointing before rotation): same approach as the
// rotated rectangle above - corners computed once, then filled/outlined.
void rotatedTriangleCorners(int cx, int cy, float w, float h, float rotDeg, int rx[3], int ry[3]) {
  float hw = w/2, hh = h/2;
  float lx[3] = {0, -hw, hw}, ly[3] = {-hh, hh, hh};
  for (int i = 0; i < 3; i++) rotPoint(cx, cy, lx[i], ly[i], rotDeg, rx[i], ry[i]);
}
void fillRotatedTriangle(int cx, int cy, float w, float h, float rotDeg, uint16_t color) {
  int rx[3], ry[3];
  rotatedTriangleCorners(cx, cy, w, h, rotDeg, rx, ry);
  GFX.fillTriangle(rx[0],ry[0], rx[1],ry[1], rx[2],ry[2], color);
}
void drawRotatedTriangleOutline(int cx, int cy, float w, float h, float rotDeg, uint16_t color) {
  int rx[3], ry[3];
  rotatedTriangleCorners(cx, cy, w, h, rotDeg, rx, ry);
  GFX.startWrite();
  for (int i = 0; i < 3; i++) GFX.drawLine(rx[i], ry[i], rx[(i+1)%3], ry[(i+1)%3], color);
  GFX.endWrite();
}

// Rotated ellipse fill: for each row, solves where that row crosses the
// rotated ellipse boundary - a quadratic in dx from substituting the
// inverse rotation into (lx/rx)^2+(ly/ry)^2<=1. Same formula as the
// editor's JS version, verified numerically there against a brute-force
// per-pixel search (max error under 1px across 200 random trials) before
// use in either place.
bool ellipseRowSpan(int dy, float rx, float ry, float rotDeg, float &x0, float &x1) {
  float rad = rotDeg * RAD;
  float c = cosFast(rad), s = sinFast(rad);
  float A = (c*c)/(rx*rx) + (s*s)/(ry*ry);
  float B = 2.0f*dy*s*c*(1.0f/(rx*rx) - 1.0f/(ry*ry));
  float C = (dy*dy*s*s)/(rx*rx) + (dy*dy*c*c)/(ry*ry) - 1.0f;
  float disc = B*B - 4*A*C;
  if (disc < 0) return false;
  float sq = sqrtf(disc);
  float r1 = (-B-sq)/(2*A), r2 = (-B+sq)/(2*A);
  x0 = min(r1,r2); x1 = max(r1,r2);
  return true;
}
void fillRotatedEllipse(int cx, int cy, float rx, float ry, float rotDeg, uint16_t color) {
  int maxR = (int)ceilf(max(rx,ry));
  GFX.startWrite();
  for (int dy = -maxR; dy <= maxR; dy++) {
    float x0, x1;
    if (ellipseRowSpan(dy, rx, ry, rotDeg, x0, x1)) {
      GFX.drawFastHLine(fl(cx + x0), cy + dy, fl(cx + x1) - fl(cx + x0) + 1, color);
    }
  }
  GFX.endWrite();
}
void drawRotatedEllipseOutline(int cx, int cy, float rx, float ry, float rotDeg, uint16_t color) {
  float rad = rotDeg * RAD;
  float c = cosFast(rad), s = sinFast(rad);
  int segs = max(24, min(120, (int)(max(rx,ry)*0.6f)));
  int px=0, py=0;
  GFX.startWrite();
  for (int i = 0; i <= segs; i++) {
    float t = (i / (float)segs) * PI * 2;
    float lx = cosFast(t)*rx, ly = sinFast(t)*ry;
    int x = fl(cx + lx*c - ly*s), y = fl(cy + lx*s + ly*c);
    if (i > 0) GFX.drawLine(px, py, x, y, color);
    px = x; py = y;
  }
  GFX.endWrite();
}

// Adafruit_GFX text size is an integer multiple of the 6x8 base font - there
// is no continuous scaling like the editor's canvas font-size. This picks
// the nearest integer multiple for a desired pixel height, so gauge text
// scales with the instrument instead of always being the same fixed size.
//
// When an instrument is scaled down small enough that even the default
// font's smallest step (size 1, an 8px cell) would be disproportionately
// large, this switches to a genuinely smaller bitmap font instead of just
// clamping at size 1 - the same auto-switch the editor preview applies, so
// what you see while designing matches what a tiny instrument gets on the
// actual panel.
bool _gfxCompact = false;   // true after gfxSizeF() last activated the compact font
int gfxSizeF(float pxHeight) {
  if (pxHeight < 7.0f) { GFX.setFont(&TomThumb); _gfxCompact = true; return 1; }
  GFX.setFont();  // back to the built-in default font
  _gfxCompact = false;
  int s = (int)floorf(pxHeight / 8.0f);   // round DOWN only - setTextSize()'s integer-only steps mean rounding up can overshoot the intended size by double-digit percentages (a 100% jump from 1x to 2x), which read as noticeably oversized text; never overshooting is the safer default
  return s < 1 ? 1 : s;
}
// Per-character advance width and full cell height for whichever font is
// CURRENTLY active. Cursor math throughout this file uses these instead of
// hardcoding 6*size / 8*size, or it silently assumes the default font's
// cell even when the compact font (a smaller, differently-proportioned
// cell) is what actually got activated.
int gfxCharW(int sz) { return _gfxCompact ? 4 : 6*sz; }
int gfxCharH(int sz) { return _gfxCompact ? 6 : 8*sz; }

// The one text routine every instrument uses. ha: 0 left, 1 centre, 2 right of
// x. va: 0 top, 1 middle, 2 bottom at y. Optional filled box behind the text,
// sized from the text that is actually printed. The editor preview has an
// identical drawTxt(), so both place text on the same pixels.
void drawTxt(const char* s, float px, float x, float y, int ha, int va, uint16_t color, uint16_t box=C_TRANSPARENT, int padX=2, int padY=2) {
  if (!s[0] || color == C_TRANSPARENT) return;
  int sz = gfxSizeF(px), cw = gfxCharW(sz), ch = gfxCharH(sz), tw = cw * (int)strlen(s);
  int tx = fl(x) - (ha==1 ? tw/2 : ha==2 ? tw : 0);
  int ty = fl(y) - (va==1 ? ch/2 : va==2 ? ch : 0);
  if (box != C_TRANSPARENT) GFX.fillRect(tx - padX, ty - padY, tw + 2*padX, ch + 2*padY, box);
  GFX.setTextSize(sz); GFX.setTextColor(color);
  GFX.setTextWrap(false);   // cut off at the screen edge instead of wrapping onto the next line
  if (_gfxCompact) {   // TomThumb is baseline-positioned and proportional: place it cell by cell
    char one[2] = {0, 0};
    for (int i = 0; s[i]; i++) { one[0] = s[i]; GFX.setCursor(tx + i*4, ty + 5); GFX.print(one); }
    return;
  }
  GFX.setCursor(tx, ty); GFX.print(s);
}
void drawNum(int v, float px, float x, float y, int ha, int va, uint16_t color, uint16_t box=C_TRANSPARENT, int padX=2, int padY=2) {
  char b[12]; snprintf(b, sizeof(b), "%d", v);
  drawTxt(b, px, x, y, ha, va, color, box, padX, padY);
}

// Filled circle clipped to the radar's own face, so clouds near the rim don't
// spill onto the surrounding panel.
void fillCircleClipped(int bx, int by, int br, int cx, int cy, int r, bool square, uint16_t color) {
  GFX.startWrite();
  for (int dy = -br; dy <= br; dy++) {
    int y = by + dy, ry = y - cy;
    if (abs(ry) > r) continue;
    int hw = (int)sqrtf((float)(br*br - dy*dy));
    int lim = square ? r : (int)sqrtf((float)(r*r - ry*ry));
    int xa = max(bx - hw, cx - lim), xb = min(bx + hw, cx + lim);
    if (xb >= xa) GFX.drawFastHLine(xa, y, xb - xa + 1, color);
  }
  GFX.endWrite();
}


// Genuine 50% checkerboard dither, matching the editor's dither pattern
// (colour alternating with transparent) rather than flattening it to a flat
// solid fill. Only the "on" pixels are drawn - the rest are left untouched,
// so whatever was already there (canvas background, another instrument)
// shows through the gaps exactly like the editor's transparent squares do.
// startWrite()/endWrite() wrap the whole fill in a single SPI transaction
// instead of drawPixel()'s one-transaction-per-pixel default - for a real
// SPI display this is the difference between one bus setup and potentially
// thousands of them for a single dithered shape; on the mono/U8g2 path
// these are harmless no-ops (see GFXShim), since U8g2 already buffers
// everything in RAM with no per-pixel SPI cost to batch in the first place.
// Deliberately drawPixel(), not the lower-level writePixel() some
// Adafruit_GFX SPI displays offer for a further marginal speedup inside an
// open startWrite() block - TFT_eSPI supports startWrite()/endWrite() but
// has no writePixel() method at all, so using it here would compile fine
// on Adafruit_GFX panels while failing outright on TFT_eSPI ones.
// Alternating two-colour line segments, so the line stays visible against
// light OR dark backgrounds - unlike a single solid colour (and unlike a
// dither/checker fill, which only works as an AREA fill, not a stroke),
// at least one of the two alternating colours will contrast with
// whatever the line crosses.
void checkerLine(int x1, int y1, int x2, int y2, uint16_t colorA, uint16_t colorB, int segLen=3) {
  float dx = x2-x1, dy = y2-y1;
  float len = sqrtf(dx*dx+dy*dy);
  int steps = max(1, (int)(len/segLen));
  GFX.startWrite();
  for (int i=0;i<steps;i++) {
    float t0 = (float)i/steps, t1 = (float)(i+1)/steps;
    int sx = fl(x1 + dx*t0), sy = fl(y1 + dy*t0);
    int ex = fl(x1 + dx*t1), ey = fl(y1 + dy*t1);
    GFX.drawLine(sx, sy, ex, ey, (i%2==0) ? colorA : colorB);
  }
  GFX.endWrite();
}
// Same alternating technique, walked around a circle's circumference
// instead of along a straight line - used for a checker-style circle
// OUTLINE (stroke), not a filled circle (which ditherFillCircle already
// covers correctly).
void checkerCircleOutline(int cx, int cy, float r, uint16_t colorA, uint16_t colorB, int segDeg=15) {
  int steps = max(1, (int)(360/segDeg));
  GFX.startWrite();
  for (int i=0;i<steps;i++) {
    float a0 = i*segDeg*PI/180.0f, a1 = (i+1)*segDeg*PI/180.0f;
    int sx = fl(cx+cosFast(a0)*r), sy = fl(cy+sinFast(a0)*r);
    int ex = fl(cx+cosFast(a1)*r), ey = fl(cy+sinFast(a1)*r);
    GFX.drawLine(sx, sy, ex, ey, (i%2==0) ? colorA : colorB);
  }
  GFX.endWrite();
}
// Draws a thicker alternating black/white halo first (three parallel
// offset passes for real thickness, each an alternating checkerLine), then
// the thinner mainColor line on top - the halo peeks out around the edges
// with BOTH colours represented, so unlike a single fixed outline colour
// (which only contrasts with one background extreme - a black outline
// still vanishes against a black background), at least one part of the
// halo contrasts with whatever background is actually underneath.
void outlinedLine(int x1, int y1, int x2, int y2, uint16_t mainColor, uint16_t blackC, uint16_t whiteC) {
  float dx = x2-x1, dy = y2-y1;
  float len = sqrtf(dx*dx+dy*dy);
  float px = (len>0) ? -dy/len : 0, py = (len>0) ? dx/len : 1;
  // Outer transaction so the inner checkerLine() calls' own startWrite()/
  // endWrite() become cheap no-ops (nested transactions are safe/
  // reference-counted) - the whole halo-plus-main-stroke shape becomes one
  // SPI transaction instead of several.
  GFX.startWrite();
  for (int i=-1;i<=1;i++) {
    float off = i;
    checkerLine((int)(x1+px*off), (int)(y1+py*off), (int)(x2+px*off), (int)(y2+py*off), blackC, whiteC);
  }
  GFX.drawLine(x1, y1, x2, y2, mainColor);
  GFX.endWrite();
}
void outlinedCircleOutline(int cx, int cy, float r, uint16_t mainColor, uint16_t blackC, uint16_t whiteC) {
  GFX.startWrite();
  checkerCircleOutline(cx, cy, r-1, blackC, whiteC);
  checkerCircleOutline(cx, cy, r+1, whiteC, blackC);
  GFX.drawCircle(cx, cy, r, mainColor);
  GFX.endWrite();
}
void outlinedFillTriangle(int x0,int y0,int x1,int y1,int x2,int y2, uint16_t mainColor, uint16_t blackC, uint16_t whiteC) {
  GFX.startWrite();
  GFX.fillTriangle(x0,y0,x1,y1,x2,y2, blackC);
  int cx=(x0+x1+x2)/3, cy=(y0+y1+y2)/3;
  // Two successive 1px insets toward the centroid: an outer black ring
  // (the full-size fill above), a middle white ring, then the smaller
  // main-colour fill on top - both halo colours get their own visible
  // band instead of one being fully covered by the other.
  int wx0=x0+(cx>x0?1:cx<x0?-1:0), wy0=y0+(cy>y0?1:cy<y0?-1:0);
  int wx1=x1+(cx>x1?1:cx<x1?-1:0), wy1=y1+(cy>y1?1:cy<y1?-1:0);
  int wx2=x2+(cx>x2?1:cx<x2?-1:0), wy2=y2+(cy>y2?1:cy<y2?-1:0);
  GFX.fillTriangle(wx0,wy0,wx1,wy1,wx2,wy2, whiteC);
  GFX.fillTriangle(wx0+(cx>wx0?1:cx<wx0?-1:0), wy0+(cy>wy0?1:cy<wy0?-1:0),
                    wx1+(cx>wx1?1:cx<wx1?-1:0), wy1+(cy>wy1?1:cy<wy1?-1:0),
                    wx2+(cx>wx2?1:cx<wx2?-1:0), wy2+(cy>wy2?1:cy<wy2?-1:0), mainColor);
  GFX.endWrite();
}
void outlinedFillCircle(int cx, int cy, float r, uint16_t mainColor, uint16_t blackC, uint16_t whiteC) {
  GFX.startWrite();
  GFX.fillCircle(cx, cy, r+1, blackC);
  GFX.fillCircle(cx, cy, max(0.0f,r), whiteC);
  GFX.fillCircle(cx, cy, max(0.0f,r-1), mainColor);
  GFX.endWrite();
}
#define ditherSpan(x0, x1, y, c) GFX.ditherSpan(x0, x1, y, c)
void ditherFillRect(int x, int y, int w, int h, uint16_t color) {
  GFX.startWrite();
  for (int py = y; py < y + h; py++) ditherSpan(x, x + w - 1, py, color);
  GFX.endWrite();
}
void ditherFillCircle(int cx, int cy, int r, uint16_t color) {
  GFX.startWrite();
  for (int dy = 0, dx = r; dy <= r; dy++) {
    while (dx*dx + dy*dy > r*r) dx--;
    ditherSpan(cx - dx, cx + dx, cy + dy, color);
    if (dy) ditherSpan(cx - dx, cx + dx, cy - dy, color);
  }
  GFX.endWrite();
}
void ditherFillRotatedRect(int cx, int cy, float w, float h, float rotDeg, uint16_t color) {
  int rx[4], ry[4];
  rotatedRectCorners(cx, cy, w, h, rotDeg, rx, ry);
  int minX=rx[0],maxX=rx[0],minY=ry[0],maxY=ry[0];
  for (int i=1;i<4;i++){ minX=min(minX,rx[i]); maxX=max(maxX,rx[i]); minY=min(minY,ry[i]); maxY=max(maxY,ry[i]); }
  float rad = rotDeg * RAD, c = cosFast(rad), s = sinFast(rad);
  float hw = w/2, hh = h/2;
  GFX.startWrite();
  for (int py = minY; py <= maxY; py++) {
    for (int px = minX; px <= maxX; px++) {
      float dx = px - cx, dy = py - cy;
      float lx =  dx*c + dy*s;
      float ly = -dx*s + dy*c;
      if (lx < -hw || lx > hw || ly < -hh || ly > hh) continue;
      if (((px ^ py) & 1) == 0) GFX.drawPixel(px, py, color);
    }
  }
  GFX.endWrite();
}
bool _pointInTriangle(float px, float py, float x0,float y0,float x1,float y1,float x2,float y2) {
  float d1 = (px-x1)*(y0-y1) - (x0-x1)*(py-y1);
  float d2 = (px-x2)*(y1-y2) - (x1-x2)*(py-y2);
  float d3 = (px-x0)*(y2-y0) - (x2-x0)*(py-y0);
  bool hasNeg = (d1<0)||(d2<0)||(d3<0);
  bool hasPos = (d1>0)||(d2>0)||(d3>0);
  return !(hasNeg && hasPos);
}
// General, arbitrary-vertex version - ditherFillRotatedTriangle below only
// accepts the (cx,cy,w,h,rotDeg) parameterization used by shape
// instruments, not raw vertex coordinates like a roll-triangle marker or
// similar arbitrary triangle needs.
void ditherFillTriangle(int x0,int y0,int x1,int y1,int x2,int y2, uint16_t color) {
  int minX=min(x0,min(x1,x2)), maxX=max(x0,max(x1,x2));
  int minY=min(y0,min(y1,y2)), maxY=max(y0,max(y1,y2));
  GFX.startWrite();
  for (int py = minY; py <= maxY; py++) {
    for (int px = minX; px <= maxX; px++) {
      if (!_pointInTriangle(px, py, x0,y0, x1,y1, x2,y2)) continue;
      if (((px ^ py) & 1) == 0) GFX.drawPixel(px, py, color);
    }
  }
  GFX.endWrite();
}
void ditherFillRotatedTriangle(int cx, int cy, float w, float h, float rotDeg, uint16_t color) {
  int rx[3], ry[3];
  rotatedTriangleCorners(cx, cy, w, h, rotDeg, rx, ry);
  int minX=min(rx[0],min(rx[1],rx[2])), maxX=max(rx[0],max(rx[1],rx[2]));
  int minY=min(ry[0],min(ry[1],ry[2])), maxY=max(ry[0],max(ry[1],ry[2]));
  GFX.startWrite();
  for (int py = minY; py <= maxY; py++) {
    for (int px = minX; px <= maxX; px++) {
      if (!_pointInTriangle(px, py, rx[0],ry[0], rx[1],ry[1], rx[2],ry[2])) continue;
      if (((px ^ py) & 1) == 0) GFX.drawPixel(px, py, color);
    }
  }
  GFX.endWrite();
}
void ditherFillRotatedEllipse(int cx, int cy, float radX, float radY, float rotDeg, uint16_t color) {
  float rad = rotDeg * RAD, c = cosFast(rad), s = sinFast(rad);
  float bw = sqrtf((radX*c)*(radX*c) + (radY*s)*(radY*s));
  float bh = sqrtf((radX*s)*(radX*s) + (radY*c)*(radY*c));
  int minX = cx - (int)ceilf(bw), maxX = cx + (int)ceilf(bw);
  int minY = cy - (int)ceilf(bh), maxY = cy + (int)ceilf(bh);
  GFX.startWrite();
  for (int py = minY; py <= maxY; py++) {
    for (int px = minX; px <= maxX; px++) {
      float dx = px - cx, dy = py - cy;
      float lx =  dx*c + dy*s;
      float ly = -dx*s + dy*c;
      if ((lx*lx)/(radX*radX) + (ly*ly)/(radY*radY) > 1.0f) continue;
      if (((px ^ py) & 1) == 0) GFX.drawPixel(px, py, color);
    }
  }
  GFX.endWrite();
}

// ------------------------------------------------------------
// Section 5 : MAVLink receive / dispatch
// ------------------------------------------------------------
// Demo mode: only runs until the first real message from the aircraft, so a
// freshly-flashed board shows moving, believable instruments with nothing
// connected (same sine waves as the editor preview). Once real telemetry has
// been seen it never comes back - after a link loss the last real values
// stay, marked with a NO DATA banner, instead of invented ones.
void updateDemoValues() {
  unsigned long t = millis();
  mav.roll        = sinf(t/3000.0f) * 25.0f;
  mav.pitch       = sinf(t/4200.0f) * 15.0f;
  mav.yaw         = fmodf(t/120.0f, 360.0f);
  mav.yawspeed    = sinf(t/2500.0f) * 20.0f;
  mav.alt         = 150.0f + sinf(t/8000.0f) * 60.0f;
  mav.relAlt      = 80.0f + sinf(t/8000.0f) * 60.0f;
  mav.airspeed    = 18.0f + sinf(t/4500.0f) * 7.0f;
  mav.groundspeed = 15.0f + sinf(t/5000.0f) * 8.0f;
  mav.heading     = fmodf(t/120.0f, 360.0f);
  mav.throttle    = 55.0f + sinf(t/6000.0f) * 30.0f;
  mav.climb       = sinf(t/7000.0f) * 4.0f;
  mav.voltage     = 11.8f + sinf(t/9000.0f) * 0.8f;
  mav.current     = 14.0f + sinf(t/5500.0f) * 6.0f;
  mav.battery_remaining = 78;
  mav.rssi        = (int)lroundf(85.0f + sinf(t/3000.0f) * 10.0f);
  mav.satellites  = (int)(9.0f + sinf(t/15000.0f) * 4.0f);
  mav.hdop        = 1.2f + sinf(t/12000.0f) * 0.5f;
  mav.rpm         = 9000.0f + sinf(t/4000.0f) * 1500.0f;
  mav.temperature = 35.0f + sinf(t/20000.0f) * 5.0f;
  mav.pressure    = 1013.0f + sinf(t/25000.0f) * 8.0f;
  mav.slip        = sinf(t/3500.0f) * 0.8f;
  mav.flight_mode = 4;
  mav.vehicleType = 1;   // fixed wing
  // RC channels, same waveforms as the editor preview (5 = 2-position, 6 = 3-position switch).
  mav.rcChan[0] = 1500 + (int)(sinf(t/2000.0f) * 400);
  mav.rcChan[1] = 1500 + (int)(sinf(t/2300.0f) * 400);
  mav.rcChan[2] = 1500 + (int)(sinf(t/1800.0f) * 400);
  mav.rcChan[3] = 1500 + (int)(sinf(t/2600.0f) * 400);
  mav.rcChan[4] = ((t/4000) % 2) ? 2000 : 1000;
  mav.rcChan[5] = 1000 + 500 * (int)((t/5000) % 3);
  for (int ch = 6; ch < 16; ch++) mav.rcChan[ch] = 1500;
  // Fake GPS position circling a fixed home point, so Home Arrow / Home
  // Distance instruments have something to point at without a real fix.
  mav.lat = 47.4979 + sin(t/30000.0) * 0.01;
  mav.lon = 19.0402 + cos(t/30000.0) * 0.01;
  mav.homeLat = 47.4979; mav.homeLon = 19.0402; mav.homeSet = true; mav.gpsValid = true;
}

// ---- Which flight controller to listen to ----
// Autopilots forward other devices' traffic (a ground station's heartbeat,
// gimbals, ADS-B receivers...). Only the first real autopilot heard is
// followed; everything else on the wire is ignored.
bool apKnown = false;
uint8_t apSys = 0, apComp = 0;

// ---- Asking for data ----
// Autopilots send little on their own: ArduPlane defaults to 1 message per
// second, ArduCopter to none. So the messages this design needs are
// requested (MAV_CMD_SET_MESSAGE_INTERVAL), and requested again if they
// don't arrive fast enough. Needs the TX pin wired to the flight
// controller's RX - without it everything still works, just at whatever
// rate the flight controller was configured to send.
struct WantedMsg { uint16_t id, intervalMs; uint16_t count; uint8_t tries; unsigned long since; };
WantedMsg wanted[] = {
  {MAVLINK_MSG_ID_ATTITUDE, 50, 0, 0, 0},  // roll, pitch, yaw
  {MAVLINK_MSG_ID_VFR_HUD, 100, 0, 0, 0},  // speeds, altitude, heading, throttle, climb
  {MAVLINK_MSG_ID_SYS_STATUS, 500, 0, 0, 0},  // battery
  {MAVLINK_MSG_ID_GPS_RAW_INT, 200, 0, 0, 0},  // position, satellites
  {MAVLINK_MSG_ID_HOME_POSITION, 5000, 0, 0, 0},  // home
  {MAVLINK_MSG_ID_RC_CHANNELS, 100, 0, 0, 0},  // RC channels, RSSI
};
const int WANTED_N = sizeof(wanted) / sizeof(wanted[0]);

void requestMessage(uint16_t id, uint16_t intervalMs) {
  mavlink_message_t m;
  uint8_t out[MAVLINK_MAX_PACKET_LEN];
  // Speaks as an on-board OSD (component 157) of the same vehicle, so it is
  // never mistaken for a ground station.
  mavlink_msg_command_long_pack(apSys, 157, &m, apSys, apComp, MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                id, intervalMs * 1000.0f, 0, 0, 0, 0, 0);
  MAVLINK_SERIAL.write(out, mavlink_msg_to_send_buffer(out, &m));
}
void checkMessageRates() {
  static unsigned long lastCheck = 0;
  static int next = 0;
  if (!apKnown || millis() - lastCheck < 200) return;
  lastCheck = millis();
  WantedMsg &w = wanted[next];
  next = (next + 1) % WANTED_N;
  unsigned long elapsed = lastCheck - w.since;
  if (elapsed < max(2000UL, 3UL * w.intervalMs)) return;
  if ((unsigned long)w.count * 2 >= elapsed / w.intervalMs) w.tries = 0;
  else {
    if (w.tries < 5 || w.tries % 8 == 0) requestMessage(w.id, w.intervalMs);   // not answered: keep trying, but rarely
    w.tries = w.tries >= 200 ? 8 : w.tries + 1;
  }
  w.count = 0; w.since = lastCheck;
}

bool isFromAutopilot(mavlink_message_t *msg) {
  if (msg->msgid == MAVLINK_MSG_ID_HEARTBEAT) {
    uint8_t type = mavlink_msg_heartbeat_get_type(msg);
    bool autopilot = mavlink_msg_heartbeat_get_autopilot(msg) != MAV_AUTOPILOT_INVALID
      && type != MAV_TYPE_GCS && type != MAV_TYPE_ANTENNA_TRACKER && type != MAV_TYPE_GIMBAL
      && type != MAV_TYPE_ADSB && type != MAV_TYPE_ONBOARD_CONTROLLER;
    if (!autopilot) return false;
    if (!apKnown || (!telemetryOk() && (msg->sysid != apSys || msg->compid != apComp))) {
      if (apKnown) { rxBegin(); rx = MavlinkData(); rxEnd(); }   // a different aircraft: forget the old one's data and home
      apSys = msg->sysid; apComp = msg->compid; apKnown = true;
      for (int i = 0; i < WANTED_N; i++) { wanted[i].since = millis() - 60000UL; wanted[i].count = 0; wanted[i].tries = 0; }
    }
  }
  return apKnown && msg->sysid == apSys && msg->compid == apComp;
}

void receiveMavlink() {
  static mavlink_message_t msg;
  static mavlink_status_t status;
  // Bounded on purpose: without this cap, a real FC streaming full
  // telemetry at a high baud rate can deliver bytes faster than they're
  // parsed and decoded, meaning this while loop never actually empties
  // and never returns - starving whatever else this core needs to do
  // (servicing fbPending, in the double-buffered push case) for as long
  // as data keeps arriving. Capping how much one call processes guarantees
  // this always returns promptly; anything left over is picked up on the
  // next call, which on a busy core happens almost immediately anyway.
  int budget = 64;
  while (budget-- > 0 && MAVLINK_SERIAL.available()) {
    uint8_t c = MAVLINK_SERIAL.read();
    if (mavlink_parse_char(MAVLINK_COMM_0, c, &msg, &status) && isFromAutopilot(&msg)) {
      for (int i = 0; i < WANTED_N; i++) if (wanted[i].id == msg.msgid) wanted[i].count++;
      rxBegin();
      handleMavlinkMessage(&msg);
      rxEnd();
      rxAlive();
    }
  }
  checkMessageRates();
}

// Side force from the accelerometer moves the ball the opposite way; 0.2 g
// is full deflection. Lightly smoothed against vibration.
void updateSlip(float sideG) {
  float target = constrain(-sideG / 0.2f, -1.0f, 1.0f);
  rx.slip = isnan(rx.slip) ? target : rx.slip * 0.8f + target * 0.2f;
}

void handleMavlinkMessage(mavlink_message_t *msg) {
  switch (msg->msgid) {
    case MAVLINK_MSG_ID_ATTITUDE: { mavlink_attitude_t a; mavlink_msg_attitude_decode(msg, &a); rx.roll = a.roll*57.2958f; rx.pitch = a.pitch*57.2958f; rx.yaw = a.yaw*57.2958f; rx.yawspeed = a.yawspeed*57.2958f; break; }
    case MAVLINK_MSG_ID_VFR_HUD: { mavlink_vfr_hud_t h; mavlink_msg_vfr_hud_decode(msg, &h); rx.alt=h.alt; rx.airspeed=h.airspeed; rx.groundspeed=h.groundspeed; rx.heading=h.heading; rx.throttle=h.throttle; rx.climb=h.climb; break; }
    case MAVLINK_MSG_ID_GLOBAL_POSITION_INT: { mavlink_global_position_int_t p; mavlink_msg_global_position_int_decode(msg, &p); rx.relAlt = p.relative_alt / 1000.0f; break; }
    case MAVLINK_MSG_ID_SYS_STATUS: {
      mavlink_sys_status_t s; mavlink_msg_sys_status_decode(msg, &s);
      // UINT16_MAX / -1 are MAVLink's "not measured" markers.
      rx.voltage = s.voltage_battery == UINT16_MAX ? NAN : s.voltage_battery / 1000.0f;
      rx.current = s.current_battery < 0 ? NAN : s.current_battery / 100.0f;
      rx.battery_remaining = s.battery_remaining < 0 ? NAN : s.battery_remaining;
      break;
    }
    case MAVLINK_MSG_ID_RC_CHANNELS: {
      mavlink_rc_channels_t r; mavlink_msg_rc_channels_decode(msg, &r);
      // MAVLink sends 0-254, not percent; 255 means the flight controller has no RSSI.
      rx.rssi = r.rssi == 255 ? NAN : lroundf(r.rssi * 100.0f / 254.0f);
      const uint16_t ch[16] = {r.chan1_raw, r.chan2_raw, r.chan3_raw, r.chan4_raw, r.chan5_raw, r.chan6_raw, r.chan7_raw, r.chan8_raw,
                               r.chan9_raw, r.chan10_raw, r.chan11_raw, r.chan12_raw, r.chan13_raw, r.chan14_raw, r.chan15_raw, r.chan16_raw};
      for (int i = 0; i < 16; i++) rx.rcChan[i] = ch[i] == UINT16_MAX ? 0 : ch[i];
      break;
    }
    case MAVLINK_MSG_ID_GPS_RAW_INT: {
      mavlink_gps_raw_int_t g; mavlink_msg_gps_raw_int_decode(msg, &g);
      rx.satellites = g.satellites_visible == 255 ? NAN : g.satellites_visible;
      rx.hdop = g.eph == UINT16_MAX ? NAN : g.eph / 100.0f;
      rx.gpsValid = g.fix_type >= 2 && (g.lat != 0 || g.lon != 0);
      if (rx.gpsValid) { rx.lat = g.lat/1e7; rx.lon = g.lon/1e7; }
      // Until the flight controller sends its own home (iNav never does),
      // the first 3D fix stands in for it - corrected again on arming.
      if (!rx.homeFromFC && !rx.homeSet && g.fix_type >= 3) setHomeHere();
      break;
    }
    case MAVLINK_MSG_ID_HOME_POSITION: { mavlink_home_position_t hp; mavlink_msg_home_position_decode(msg, &hp); if (hp.latitude != 0 || hp.longitude != 0) { rx.homeLat=hp.latitude/1e7; rx.homeLon=hp.longitude/1e7; rx.homeSet = rx.homeFromFC = true; } break; }
    case MAVLINK_MSG_ID_HEARTBEAT: {
      mavlink_heartbeat_t hb; mavlink_msg_heartbeat_decode(msg, &hb);
      rx.flight_mode = hb.custom_mode; rx.vehicleType = hb.type;
      bool armed = hb.base_mode & MAV_MODE_FLAG_SAFETY_ARMED;
      if (armed && !rx.armed && !rx.homeFromFC && rx.gpsValid) setHomeHere();
      rx.armed = armed;
      break;
    }
    case MAVLINK_MSG_ID_SCALED_PRESSURE: { mavlink_scaled_pressure_t p; mavlink_msg_scaled_pressure_decode(msg, &p); rx.pressure = p.press_abs; rx.temperature = p.temperature / 100.0f; break; }
    case MAVLINK_MSG_ID_HIGHRES_IMU: { mavlink_highres_imu_t imu; mavlink_msg_highres_imu_decode(msg, &imu); rx.temperature=imu.temperature; rx.pressure=imu.abs_pressure; updateSlip(imu.yacc / 9.80665f); break; }
    case MAVLINK_MSG_ID_SCALED_IMU: { mavlink_scaled_imu_t imu; mavlink_msg_scaled_imu_decode(msg, &imu); updateSlip(imu.yacc / 1000.0f); break; }
    // These two are ArduPilot's own messages, present only if the installed
    // MAVLink library includes the ardupilotmega dialect.
#ifdef MAVLINK_MSG_ID_RPM
    case MAVLINK_MSG_ID_RPM: { float r1 = mavlink_msg_rpm_get_rpm1(msg), r2 = mavlink_msg_rpm_get_rpm2(msg); rx.rpm = max(0.0f, max(r1, r2)); break; }
#endif
#ifdef MAVLINK_MSG_ID_ESC_TELEMETRY_1_TO_4
    case MAVLINK_MSG_ID_ESC_TELEMETRY_1_TO_4: { uint16_t r[4]; mavlink_msg_esc_telemetry_1_to_4_get_rpm(msg, r); rx.rpm = max(max(r[0], r[1]), max(r[2], r[3])); break; }
#endif
  }
}
void setHomeHere() { rx.homeLat = rx.lat; rx.homeLon = rx.lon; rx.homeSet = true; }

float rcValue(int i) { return mav.rcChan[i] > 0 ? mav.rcChan[i] : NAN; }
// NAN = the flight controller has not sent this value.
float getMavlinkValue(const char* source) {
  if (strcmp(source,"ATTITUDE.roll")==0) return mav.roll;
  if (strcmp(source,"ATTITUDE.pitch")==0) return mav.pitch;
  if (strcmp(source,"ATTITUDE.yaw")==0) return mav.yaw;
  if (strcmp(source,"ATTITUDE.yawspeed")==0) return mav.yawspeed;
  if (strcmp(source,"VFR_HUD.alt")==0) return mav.alt;
  if (strcmp(source,"GLOBAL_POSITION_INT.relative_alt")==0) return mav.relAlt;
  if (strcmp(source,"VFR_HUD.airspeed")==0) return mav.airspeed;
  if (strcmp(source,"VFR_HUD.groundspeed")==0) return mav.groundspeed;
  if (strcmp(source,"VFR_HUD.heading")==0) return mav.heading;
  if (strcmp(source,"VFR_HUD.throttle")==0) return mav.throttle;
  if (strcmp(source,"VFR_HUD.climb")==0) return mav.climb;
  if (strcmp(source,"SYS_STATUS.voltage")==0) return mav.voltage;
  // CELL_VOLTAGE is handled inline per-instrument using cellCount — not routed here
  if (strcmp(source,"SYS_STATUS.current")==0) return mav.current;
  if (strcmp(source,"SYS_STATUS.battery_remaining")==0) return mav.battery_remaining;
  if (strcmp(source,"RC_CHANNELS.rssi")==0) return mav.rssi;
  if (strcmp(source,"RC_CHANNELS.chan1_raw")==0) return rcValue(0);
  if (strcmp(source,"RC_CHANNELS.chan2_raw")==0) return rcValue(1);
  if (strcmp(source,"RC_CHANNELS.chan3_raw")==0) return rcValue(2);
  if (strcmp(source,"RC_CHANNELS.chan4_raw")==0) return rcValue(3);
  if (strcmp(source,"RC_CHANNELS.chan5_raw")==0) return rcValue(4);
  if (strcmp(source,"RC_CHANNELS.chan6_raw")==0) return rcValue(5);
  if (strcmp(source,"RC_CHANNELS.chan7_raw")==0) return rcValue(6);
  if (strcmp(source,"RC_CHANNELS.chan8_raw")==0) return rcValue(7);
  if (strcmp(source,"RC_CHANNELS.chan9_raw")==0) return rcValue(8);
  if (strcmp(source,"RC_CHANNELS.chan10_raw")==0) return rcValue(9);
  if (strcmp(source,"RC_CHANNELS.chan11_raw")==0) return rcValue(10);
  if (strcmp(source,"RC_CHANNELS.chan12_raw")==0) return rcValue(11);
  if (strcmp(source,"RC_CHANNELS.chan13_raw")==0) return rcValue(12);
  if (strcmp(source,"RC_CHANNELS.chan14_raw")==0) return rcValue(13);
  if (strcmp(source,"RC_CHANNELS.chan15_raw")==0) return rcValue(14);
  if (strcmp(source,"RC_CHANNELS.chan16_raw")==0) return rcValue(15);
  if (strcmp(source,"GPS_RAW.satellites")==0) return mav.satellites;
  if (strcmp(source,"GPS_RAW_INT.satellites_visible")==0) return mav.satellites;  // name used by older projects
  if (strcmp(source,"GPS_RAW.hdop")==0) return mav.hdop;
  if (strcmp(source,"GPS.lat")==0) return mav.gpsValid ? (float)mav.lat : NAN;
  if (strcmp(source,"GPS.lon")==0) return mav.gpsValid ? (float)mav.lon : NAN;
  if (strcmp(source,"HOME.lat")==0) return mav.homeSet ? (float)mav.homeLat : NAN;
  if (strcmp(source,"HOME.lon")==0) return mav.homeSet ? (float)mav.homeLon : NAN;
  if (strcmp(source,"HOME_DISTANCE")==0) return homeDistanceM();
  if (strcmp(source,"HOME_BEARING")==0) return homeBearingDeg();
  if (strcmp(source,"HEARTBEAT.custom_mode")==0) return mav.flight_mode < 0 ? NAN : (float)mav.flight_mode;
  if (strcmp(source,"EFI.rpm")==0) return mav.rpm;
  if (strcmp(source,"HIGHRES_IMU.temperature")==0) return mav.temperature;
  if (strcmp(source,"HIGHRES_IMU.pressure")==0) return mav.pressure;
  if (strcmp(source,"SIM_STATE.slip")==0) return mav.slip;
  return 0;
}

// custom_mode means something different on every vehicle type (iNav uses
// ArduPilot's numbering too, unless it is set up otherwise).
const char* flightModeName(int m) {
  static const char* const plane[]  = {"MANUAL","CIRCLE","STABILIZE","TRAINING","ACRO","FBWA","FBWB","CRUISE","AUTOTUNE","MODE_9","AUTO","RTL","LOITER","TAKEOFF","AVOID_ADSB","GUIDED","INITIALISING","QSTABILIZE","QHOVER","QLOITER","QLAND","QRTL","QAUTOTUNE","QACRO","THERMAL","LOITERALTQLAND","AUTOLAND","GLIDE"};
  static const char* const copter[] = {"STABILIZE","ACRO","ALT_HOLD","AUTO","GUIDED","LOITER","RTL","CIRCLE","","LAND","","DRIFT","","SPORT","FLIP","AUTOTUNE","POSHOLD","BRAKE","THROW","AVOID_ADSB","GUIDED_NOGPS","SMART_RTL","FLOWHOLD","FOLLOW","ZIGZAG","SYSTEMID","AUTOROTATE","AUTO_RTL","TURTLE"};
  static const char* const rover[]  = {"MANUAL","ACRO","","STEERING","HOLD","LOITER","FOLLOW","SIMPLE","DOCK","CIRCLE","AUTO","RTL","SMART_RTL","","","GUIDED","INITIALISING"};
  const char* const* list = plane; int n = 28;
  switch (mav.vehicleType) {
    case 2: case 3: case 4: case 13: case 14: case 15: case 29: case 35: list = copter; n = 29; break;   // multirotors, helicopters
    case 10: case 11: list = rover; n = 17; break;   // rovers, boats
  }
  if (m < 0) return "--";
  return (m < n && list[m][0]) ? list[m] : "UNKNOWN";
}
// Haversine distance and bearing to home position - cached once per
// drawAll() frame (see the cache-reset flags at the top of drawAll()),
// since multiple instruments (Radar, Home Arrow, Home Distance) can each
// independently need this same, trig-heavy calculation within one
// synchronous frame, where mav can't have changed between those calls -
// recomputing it per instrument instead of once per frame is pure waste.
bool _homeDistCached = false, _homeBearingCached = false;
float _cachedHomeDist = 0, _cachedHomeBearing = 0;
float _homeDistanceMRaw() {
  if (!mav.homeSet || !mav.gpsValid) return NAN;
  const float R = 6371000.0f;
  float dLat = (mav.lat - mav.homeLat) * PI / 180.0f;
  float dLon = (mav.lon - mav.homeLon) * PI / 180.0f;
  float a = sinf(dLat/2)*sinf(dLat/2) + cosf(mav.homeLat*PI/180)*cosf(mav.lat*PI/180)*sinf(dLon/2)*sinf(dLon/2);
  return R * 2 * atan2f(sqrtf(a), sqrtf(1-a));
}
float homeDistanceM() {
  if (!_homeDistCached) { _cachedHomeDist = _homeDistanceMRaw(); _homeDistCached = true; }
  return _cachedHomeDist;
}
float _homeBearingDegRaw() {
  if (!mav.homeSet || !mav.gpsValid) return NAN;
  // Bearing FROM current position TO home - not the other way around. The
  // standard great-circle bearing formula computes "from point 1 to point
  // 2"; point 1 must be the current position and point 2 must be home for
  // this to point back toward home, which is what this arrow is for.
  float y = sinf((mav.homeLon-mav.lon)*PI/180) * cosf(mav.homeLat*PI/180);
  float x = cosf(mav.lat*PI/180)*sinf(mav.homeLat*PI/180) - sinf(mav.lat*PI/180)*cosf(mav.homeLat*PI/180)*cosf((mav.homeLon-mav.lon)*PI/180);
  float b = atan2f(y, x) * 180.0f / PI;
  return fmodf(b + 360.0f, 360.0f);
}
float homeBearingDeg() {
  if (!_homeBearingCached) { _cachedHomeBearing = _homeBearingDegRaw(); _homeBearingCached = true; }
  return _cachedHomeBearing;
}


// ------------------------------------------------------------
// Section 6 : Instrument layout defines
// ------------------------------------------------------------
// [0] shape-line @ (0,196) 480x4
#define INST0_X 0
#define INST0_Y 196
#define INST0_W 480
#define INST0_H 4
// [1] shape-line @ (0,214) 480x4
#define INST1_X 0
#define INST1_Y 214
#define INST1_W 480
#define INST1_H 4
// [2] shape-line @ (0,238) 480x4
#define INST2_X 0
#define INST2_Y 238
#define INST2_W 480
#define INST2_H 4
// [3] shape-line @ (0,274) 480x4
#define INST3_X 0
#define INST3_Y 274
#define INST3_W 480
#define INST3_H 4
// [4] shape-line @ (0,168) 197x152
#define INST4_X 0
#define INST4_Y 168
#define INST4_W 197
#define INST4_H 152
// [5] shape-line @ (60,168) 148x152
#define INST5_X 60
#define INST5_Y 168
#define INST5_W 148
#define INST5_H 152
// [6] shape-line @ (120,168) 99x152
#define INST6_X 120
#define INST6_Y 168
#define INST6_W 99
#define INST6_H 152
// [7] shape-line @ (180,168) 50x152
#define INST7_X 180
#define INST7_Y 168
#define INST7_W 50
#define INST7_H 152
// [8] shape-line @ (240,168) 4x152
#define INST8_X 240
#define INST8_Y 168
#define INST8_W 4
#define INST8_H 152
// [9] shape-line @ (250,168) 51x152
#define INST9_X 250
#define INST9_Y 168
#define INST9_W 51
#define INST9_H 152
// [10] shape-line @ (261,168) 100x152
#define INST10_X 261
#define INST10_Y 168
#define INST10_W 100
#define INST10_H 152
// [11] shape-line @ (272,168) 149x152
#define INST11_X 272
#define INST11_Y 168
#define INST11_W 149
#define INST11_H 152
// [12] hud-frame @ (2,28) 64x196
#define INST12_X 2
#define INST12_Y 28
#define INST12_W 64
#define INST12_H 196
// [13] hud-frame @ (414,28) 64x196
#define INST13_X 414
#define INST13_Y 28
#define INST13_W 64
#define INST13_H 196
// [14] segment-ring @ (116,30) 248x248
#define INST14_X 116
#define INST14_Y 30
#define INST14_W 248
#define INST14_H 248
// [15] segment-ring @ (116,30) 248x248
#define INST15_X 116
#define INST15_Y 30
#define INST15_W 248
#define INST15_H 248
// [16] artificial-horizon @ (140,54) 200x200
#define INST16_X 140
#define INST16_Y 54
#define INST16_W 200
#define INST16_H 200
// [17] hud-frame @ (150,0) 180x26
#define INST17_X 150
#define INST17_Y 0
#define INST17_W 180
#define INST17_H 26
// [18] heading-tape @ (160,3) 160x20
#define INST18_X 160
#define INST18_Y 3
#define INST18_W 160
#define INST18_H 20
// [19] airspeed-tape @ (8,52) 52x152
#define INST19_X 8
#define INST19_Y 52
#define INST19_W 52
#define INST19_H 152
// [20] altimeter-tape @ (420,52) 52x152
#define INST20_X 420
#define INST20_Y 52
#define INST20_W 52
#define INST20_H 152
// [21] static-text @ (8,34) 52x14
#define INST21_X 8
#define INST21_Y 34
#define INST21_W 52
#define INST21_H 14
// [22] static-text @ (420,34) 52x14
#define INST22_X 420
#define INST22_Y 34
#define INST22_W 52
#define INST22_H 14
// [23] segment-ring @ (72,32) 56x56
#define INST23_X 72
#define INST23_Y 32
#define INST23_W 56
#define INST23_H 56
// [24] segment-ring @ (72,96) 56x56
#define INST24_X 72
#define INST24_Y 96
#define INST24_W 56
#define INST24_H 56
// [25] segment-ring @ (352,32) 56x56
#define INST25_X 352
#define INST25_Y 32
#define INST25_W 56
#define INST25_H 56
// [26] radar @ (352,96) 56x56
#define INST26_X 352
#define INST26_Y 96
#define INST26_W 56
#define INST26_H 56
// [27] text-value @ (8,236) 52x12
#define INST27_X 8
#define INST27_Y 236
#define INST27_W 52
#define INST27_H 12
// [28] static-text @ (8,252) 52x10
#define INST28_X 8
#define INST28_Y 252
#define INST28_W 52
#define INST28_H 10
// [29] text-value @ (64,236) 52x12
#define INST29_X 64
#define INST29_Y 236
#define INST29_W 52
#define INST29_H 12
// [30] static-text @ (64,252) 52x10
#define INST30_X 64
#define INST30_Y 252
#define INST30_W 52
#define INST30_H 10
// [31] text-value @ (364,236) 52x12
#define INST31_X 364
#define INST31_Y 236
#define INST31_W 52
#define INST31_H 12
// [32] static-text @ (364,252) 52x10
#define INST32_X 364
#define INST32_Y 252
#define INST32_W 52
#define INST32_H 10
// [33] text-value @ (420,236) 52x12
#define INST33_X 420
#define INST33_Y 236
#define INST33_W 52
#define INST33_H 12
// [34] static-text @ (420,252) 52x10
#define INST34_X 420
#define INST34_Y 252
#define INST34_W 52
#define INST34_H 10
// [35] segment-ring @ (72,160) 56x56
#define INST35_X 72
#define INST35_Y 160
#define INST35_W 56
#define INST35_H 56
// [36] segment-ring @ (352,160) 56x56
#define INST36_X 352
#define INST36_Y 160
#define INST36_W 56
#define INST36_H 56
// [37] hud-frame @ (150,282) 180x32
#define INST37_X 150
#define INST37_Y 282
#define INST37_W 180
#define INST37_H 32
// [38] mode-indicator @ (164,288) 152x20
#define INST38_X 164
#define INST38_Y 288
#define INST38_W 152
#define INST38_H 20

// ------------------------------------------------------------
// Section 7 : Arduino entry points
// ------------------------------------------------------------
// Values for the next frame: the aircraft's, or demo ones before it was ever heard.
void refreshTelemetry() {
  if (linkSeen) syncTelemetry();
  else updateDemoValues();
}

void setup() {
  // Lit first, before anything else, as a hardware-alive heartbeat -
  // independent of whether SPI/display init below succeeds.
  statusLed.begin();
  statusLed.setBrightness(40);
  statusLed.setPixelColor(0, statusLed.Color(60, 0, 0));  // red: no MAVLink yet
  statusLed.show();
  // If the IDE's "CPU Speed" is set above 125MHz (133MHz is the common
  // default), RP2040 automatically falls the SPI/UART peripheral clock
  // back to 48MHz - silently capping SPI to ~24MHz no matter what speed
  // is requested below, and silently shifting UART baud rates configured
  // after this point. Re-tying it to the system clock FIRST, before any
  // peripheral .begin() call, avoids both problems. Harmless (a no-op)
  // at 125MHz or lower.
  { uint32_t sysHz = clock_get_hz(clk_sys); clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, sysHz, sysHz); }
  Serial.begin(115200);
  // Route Serial1 to the configured pins (RP2040 core)
  Serial1.setTX(0);
  Serial1.setRX(1);

  // RP2040's hardware UART RX FIFO defaults to just 32 bytes - at
  // 57600 baud that's only ~5.6ms of buffering. Any single blocking call in
  // loop() longer than that (a slow display flush, for example) silently
  // drops/corrupts incoming bytes and breaks MAVLink frame sync. Must be
  // called before .begin().
  Serial1.setFIFOSize(1024);
  MAVLINK_SERIAL.begin(MAVLINK_BAUD);
  // Route hardware SPI to the configured pins (RP2040 core)
  SPI.setSCK(2);
  SPI.setTX(3);
  // NB: no SPI.begin() here - the display library calls it during init.

  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);   // backlight on
  tft.begin();
  tft.setSPISpeed(spiClock());  // big win: default is only 24 MHz
  tft.setRotation(SCREEN_ROT);



  // ---- Display self-test -------------------------------------------
  // Set DISPLAY_TEST to 1 to bypass all instrument code and cycle solid
  // colours. If this shows nothing, the fault is wiring/pins/backlight
  // rather than the drawing code. Red-Green-Blue-White proves the panel.
#if DISPLAY_TEST
  for (;;) {
    tft.fillScreen(0xF800); delay(600);   // red
    tft.fillScreen(0x07E0); delay(600);   // green
    tft.fillScreen(0x001F); delay(600);   // blue
    tft.fillScreen(0xFFFF); delay(600);   // white
  }
#endif

  // Splash screen - centered on screen (computed from actual measured text
  // width, not a fixed guess) and split across two lines so it reliably
  // fits even on the smallest supported screens.
  tft.fillScreen(C_BG);
  tft.setTextColor(0xFC00); tft.setTextSize(1);
  tft.setCursor(SCREEN_W/2 - (int)(strlen("AVIONIX")*6)/2, SCREEN_H/2 - 10);
  tft.print("AVIONIX");
  tft.setCursor(SCREEN_W/2 - (int)(strlen("FORGE")*6)/2, SCREEN_H/2 + 2);
  tft.print("FORGE");
  delay(1500);
  tft.fillScreen(C_BG);
  // GFXcanvas allocates with malloc and fails SILENTLY - getBuffer() just
  // returns null and the screen stays blank with no error. Check it.
  if (!fb.getBuffer()) {
    tft.fillScreen(0x0000);
    tft.setCursor(4, 4); tft.setTextColor(0xF800); tft.setTextSize(1);
    tft.print("FRAMEBUFFER ALLOC FAILED");
    for (;;) { tight_loop_contents(); }
  }
  // GFXcanvas does not zero its buffer, and FULL_CLEAR is off, so the
  // area outside each instrument would otherwise show uninitialised RAM.
  fb.fillScreen(C_BG);
  refreshTelemetry();
  drawAll();
}


// ------------------------------------------------------------
// Core 1 : dedicated MAVLink receiver
// ------------------------------------------------------------
// This core isn't needed for display pushing (that's only for
// double-buffered colour panels), so it's dedicated entirely to draining
// the UART - independent of how long a screen redraw blocks core0. This
// sits on top of the setFIFOSize() fix above, not instead of it: that fix
// already gives the UART's interrupt-driven buffer much more headroom, and
// this removes the remaining dependency on receiveMavlink() being called
// often enough from core0's loop() at all.
//
// Received values go into rx; the display copies them over between frames
// (see syncTelemetry), so the two cores never work on the same data.
void setup1() {
  // Nothing to init here - core0 owns display/LED/UART setup.
}

void loop1() {
  receiveMavlink();
}

unsigned long lastDraw = 0;
void loop() {
  // receiveMavlink() now runs on core1 (see above) - not called here.
  bool mavOk = telemetryOk();
  {
    static bool lastMavOk = false;   // starts false to match the red boot colour
    if (mavOk != lastMavOk) {   // only touch the LED on an actual state change
      statusLed.setPixelColor(0, mavOk ? statusLed.Color(0, 60, 0) : statusLed.Color(60, 0, 0));
      statusLed.show();
      lastMavOk = mavOk;
    }
  }
  unsigned long now = millis();
  if (now - lastDraw >= DRAW_INTERVAL_MS) {
    lastDraw = now;   // start to start - otherwise every frame would add its own length to the interval
    refreshTelemetry();
    drawAll();   // one frame
  }
}

// ------------------------------------------------------------
// Section 8 : Master draw dispatch
// ------------------------------------------------------------
void drawAll() {
  // Invalidate the home bearing/distance cache once per actual frame -
  // whichever instrument asks for it first this frame computes it fresh,
  // everything else in the same frame reuses that same cached value.
  _homeDistCached = false; _homeBearingCached = false;
  // After the NO DATA banner disappears, wipe both buffers once.
  static int _wipe = 0; if (showNoData()) _wipe = 2; else if (_wipe > 0) { _wipe--; GFX.fillScreen(C_BG); }
#if FULL_CLEAR
  GFX.fillScreen(C_BG);   // only needed for overlapping or rotated instruments
#endif
  draw_shape_line_0(INST0_X, INST0_Y, INST0_W, INST0_H);
  draw_shape_line_1(INST1_X, INST1_Y, INST1_W, INST1_H);
  draw_shape_line_2(INST2_X, INST2_Y, INST2_W, INST2_H);
  draw_shape_line_3(INST3_X, INST3_Y, INST3_W, INST3_H);
  draw_shape_line_4(INST4_X, INST4_Y, INST4_W, INST4_H);
  draw_shape_line_5(INST5_X, INST5_Y, INST5_W, INST5_H);
  draw_shape_line_6(INST6_X, INST6_Y, INST6_W, INST6_H);
  draw_shape_line_7(INST7_X, INST7_Y, INST7_W, INST7_H);
  draw_shape_line_8(INST8_X, INST8_Y, INST8_W, INST8_H);
  draw_shape_line_9(INST9_X, INST9_Y, INST9_W, INST9_H);
  draw_shape_line_10(INST10_X, INST10_Y, INST10_W, INST10_H);
  draw_shape_line_11(INST11_X, INST11_Y, INST11_W, INST11_H);
  draw_hud_frame_12(INST12_X, INST12_Y, INST12_W, INST12_H);
  draw_hud_frame_13(INST13_X, INST13_Y, INST13_W, INST13_H);
  draw_segment_ring_14(INST14_X, INST14_Y, INST14_W, INST14_H);
  draw_segment_ring_15(INST15_X, INST15_Y, INST15_W, INST15_H);
  draw_artificial_horizon_16(INST16_X, INST16_Y, INST16_W, INST16_H);
  draw_hud_frame_17(INST17_X, INST17_Y, INST17_W, INST17_H);
  draw_heading_tape_18(INST18_X, INST18_Y, INST18_W, INST18_H);
  draw_airspeed_tape_19(INST19_X, INST19_Y, INST19_W, INST19_H);
  draw_altimeter_tape_20(INST20_X, INST20_Y, INST20_W, INST20_H);
  draw_static_text_21(INST21_X, INST21_Y, INST21_W, INST21_H);
  draw_static_text_22(INST22_X, INST22_Y, INST22_W, INST22_H);
  draw_segment_ring_23(INST23_X, INST23_Y, INST23_W, INST23_H);
  draw_segment_ring_24(INST24_X, INST24_Y, INST24_W, INST24_H);
  draw_segment_ring_25(INST25_X, INST25_Y, INST25_W, INST25_H);
  draw_radar_26(INST26_X, INST26_Y, INST26_W, INST26_H);
  draw_text_value_27(INST27_X, INST27_Y, INST27_W, INST27_H);
  draw_static_text_28(INST28_X, INST28_Y, INST28_W, INST28_H);
  draw_text_value_29(INST29_X, INST29_Y, INST29_W, INST29_H);
  draw_static_text_30(INST30_X, INST30_Y, INST30_W, INST30_H);
  draw_text_value_31(INST31_X, INST31_Y, INST31_W, INST31_H);
  draw_static_text_32(INST32_X, INST32_Y, INST32_W, INST32_H);
  draw_text_value_33(INST33_X, INST33_Y, INST33_W, INST33_H);
  draw_static_text_34(INST34_X, INST34_Y, INST34_W, INST34_H);
  draw_segment_ring_35(INST35_X, INST35_Y, INST35_W, INST35_H);
  draw_segment_ring_36(INST36_X, INST36_Y, INST36_W, INST36_H);
  draw_hud_frame_37(INST37_X, INST37_Y, INST37_W, INST37_H);
  draw_mode_indicator_38(INST38_X, INST38_Y, INST38_W, INST38_H);
  if (showNoData()) drawTxt("NO DATA", 32, 480/2, 320/2, 1, 1, 0xFF, 0xC0, 16, 8);
  pushFrame(fb.getBuffer());
}

// ============================================================
// Section 9 : Per-instrument draw functions
// ============================================================
// ---- shape-line #6:  ----
void draw_shape_line_0(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #7:  ----
void draw_shape_line_1(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #8:  ----
void draw_shape_line_2(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #9:  ----
void draw_shape_line_3(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #10:  ----
void draw_shape_line_4(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #11:  ----
void draw_shape_line_5(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #12:  ----
void draw_shape_line_6(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #13:  ----
void draw_shape_line_7(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #14:  ----
void draw_shape_line_8(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #15:  ----
void draw_shape_line_9(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #16:  ----
void draw_shape_line_10(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #17:  ----
void draw_shape_line_11(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x00;
  uint16_t ladderColor= 0x00;
  uint16_t ladderColorUp   = 0x00;
  uint16_t ladderColorDown = 0x00;
  uint16_t ladderLineColorUp   = 0x00;
  uint16_t ladderLineColorDown = 0x00;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x00;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- hud-frame #18:  ----
void draw_hud_frame_12(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x0A;
  uint16_t ladderColor= 0x0A;
  uint16_t ladderColorUp   = 0x0A;
  uint16_t ladderColorDown = 0x0A;
  uint16_t ladderLineColorUp   = 0x0A;
  uint16_t ladderLineColorDown = 0x0A;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = 0x0A;
  uint16_t hfAccent = 0x3F;
  uint16_t hfInner = 0x05;
  uint16_t hfFill = 0x00;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 14 ? 14 - yy : (yy > h-1-0 ? yy - (h-1-0) : 0);
      int ri = yy < 0 ? 0 - yy : (yy > h-1-14 ? yy - (h-1-14) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfInner != C_TRANSPARENT) thickLine(x + 3, y + 14, x + 14, y + 3, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 14, y + 3, x + 60, y + 3, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 60, y + 3, x + 60, y + 181, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 60, y + 181, x + 49, y + 192, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 49, y + 192, x + 3, y + 192, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 3, y + 192, x + 3, y + 14, 1, hfInner);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 14, x + 14, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 14, y + 0, x + 63, y + 0, 1, hfLine);
  if (hfLine != C_TRANSPARENT) thickLine(x + 63, y + 0, x + 63, y + 181, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 181, x + 49, y + 195, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 49, y + 195, x + 0, y + 195, 1, hfLine);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 195, x + 0, y + 14, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 14, y + 0, x + 34, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 0, x + 43, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 0, x + 63, y + 20, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 181, x + 63, y + 161, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 49, y + 195, x + 29, y + 195, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 195, x + 20, y + 195, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 195, x + 0, y + 175, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 14, x + 0, y + 34, 2, hfAccent);
}

// ---- hud-frame #19:  ----
void draw_hud_frame_13(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x0A;
  uint16_t ladderColor= 0x0A;
  uint16_t ladderColorUp   = 0x0A;
  uint16_t ladderColorDown = 0x0A;
  uint16_t ladderLineColorUp   = 0x0A;
  uint16_t ladderLineColorDown = 0x0A;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = 0x0A;
  uint16_t hfAccent = 0x3F;
  uint16_t hfInner = 0x05;
  uint16_t hfFill = 0x00;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 0 ? 0 - yy : (yy > h-1-14 ? yy - (h-1-14) : 0);
      int ri = yy < 14 ? 14 - yy : (yy > h-1-0 ? yy - (h-1-0) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfInner != C_TRANSPARENT) thickLine(x + 3, y + 3, x + 49, y + 3, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 49, y + 3, x + 60, y + 14, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 60, y + 14, x + 60, y + 192, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 60, y + 192, x + 14, y + 192, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 14, y + 192, x + 3, y + 181, 1, hfInner);
  if (hfInner != C_TRANSPARENT) thickLine(x + 3, y + 181, x + 3, y + 3, 1, hfInner);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 0, x + 49, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 49, y + 0, x + 63, y + 14, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 63, y + 14, x + 63, y + 195, 1, hfLine);
  if (hfLine != C_TRANSPARENT) thickLine(x + 63, y + 195, x + 14, y + 195, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 14, y + 195, x + 0, y + 181, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 181, x + 0, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 0, x + 20, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 49, y + 0, x + 29, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 14, x + 63, y + 34, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 195, x + 63, y + 175, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 195, x + 43, y + 195, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 14, y + 195, x + 34, y + 195, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 181, x + 0, y + 161, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 0, x + 0, y + 20, 2, hfAccent);
}

// ---- segment-ring #20: VFR_HUD.throttle ----
void draw_segment_ring_14(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x3F;
  uint16_t trackColor = 0x04;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.throttle);
  float minV = 0, maxV = 100;
  int digits = 0;
  ;
  static const int16_t SEG[26][4] = {{49,207,42,215},{44,202,37,209},{39,197,31,203},{34,191,26,197},{30,184,21,190},{26,178,17,183},{22,171,13,176},{20,164,10,168},{17,157,8,160},{15,150,5,152},{14,143,4,144},{13,135,3,136},{12,128,2,128},{12,120,2,120},{13,113,3,112},{14,105,4,104},{15,98,5,96},{17,91,8,88},{20,84,10,80},{22,77,13,72},{26,70,17,65},{30,64,21,58},{34,57,26,51},{39,51,31,45},{44,46,37,39},{49,41,42,33}};
  static const uint16_t SEGC[26] = {0x3F,0x3F,0x3B,0x3B,0x3B,0x3B,0x3B,0x3B,0x3B,0x3B,0x37,0x37,0x37,0x37,0x37,0x37,0x37,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x2F,0x2F};
  uint16_t segTrack = 0x04;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 26 + 0.5f);
  for (int i = 0; i < 26; i++) {
    bool on = (i < lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == lit - 1) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 5, col);
  }
  if (segRing != C_TRANSPARENT) {
    GFX.drawCircle(cx, cy, 108, segRing);
    GFX.drawLine(x + 54, y + 207, x + 45, y + 218, segRing);
    GFX.drawLine(x + 54, y + 41, x + 45, y + 30, segRing);
  }
}

// ---- segment-ring #21: SYS_STATUS.battery_remaining ----
void draw_segment_ring_15(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xE9;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xE9;
  uint16_t trackColor = 0x04;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.battery_remaining);
  float minV = 0, maxV = 100;
  int digits = 0;
  ;
  static const int16_t SEG[26][4] = {{199,41,206,33},{204,46,211,39},{209,51,217,45},{214,57,222,51},{218,64,227,58},{222,70,231,65},{226,77,235,72},{228,84,238,80},{231,91,240,88},{233,98,243,96},{234,105,244,104},{235,113,245,112},{236,120,246,120},{236,128,246,128},{235,135,245,136},{234,143,244,144},{233,150,243,152},{231,157,240,160},{228,164,238,168},{226,171,235,176},{222,178,231,183},{218,184,227,190},{214,191,222,197},{209,197,217,203},{204,202,211,209},{199,207,206,215}};
  static const uint16_t SEGC[26] = {0xE9,0xE9,0xE9,0xED,0xCE,0xCE,0xCE,0xCE,0xAE,0xB2,0xB2,0xB2,0x92,0x92,0x96,0x97,0x97,0x77,0x77,0x7B,0x7B,0x5B,0x5B,0x5B,0x5F,0x3F};
  uint16_t segTrack = 0x04;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 26 + 0.5f);
  for (int i = 0; i < 26; i++) {
    bool on = (i >= 26 - lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == 26 - lit) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 5, col);
  }
  if (segRing != C_TRANSPARENT) {
    GFX.drawLine(x + 194, y + 41, x + 203, y + 30, segRing);
    GFX.drawLine(x + 194, y + 207, x + 203, y + 218, segRing);
  }
}

// ---- artificial-horizon #22: ATTITUDE.roll ----
void draw_artificial_horizon_16(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x06;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t gndColor   = 0x00;
  uint16_t lineColor  = 0x3F;
  uint16_t ladderColor= 0x3F;
  uint16_t ladderColorUp   = 0x3F;
  uint16_t ladderColorDown = 0x3F;
  uint16_t ladderLineColorUp   = 0x3F;
  uint16_t ladderLineColorDown = 0x3F;
  uint16_t refColor   = 0xF8;


  // --- Artificial Horizon (attitude indicator) ---
  // roll/pitch are already in DEGREES (converted from MAVLink radians on decode).
  float rollRaw = mav.roll, roll = nz(rollRaw);
  float pitchRaw = mav.pitch, pitch = nz(pitchRaw);
  bool isRect = false;
  // Background fill, shaped to match: a rect fill here (like every other
  // instrument used to get from the shared preamble) would show a solid
  // square instead of a circular gauge. The circular fill below only
  // touches the circle itself - the corners are never painted at all,
  // which is what correctly leaves them alone for a neighbouring
  // instrument if one is placed close by or overlapping.
  if (isRect) { GFX.fillRect(x, y, w, h, bgColor); }
  else { GFX.fillCircle(cx, cy, r, bgColor); }
  float rollRad = (roll - rot) * RAD;   // static rotation turns clockwise, like in the editor
  float srA = sinFast(rollRad), crA = cosFast(rollRad);
  float pxPerDeg = r / 25.0f;
  float pitchPx = pitch * pxPerDeg;
  // Sky/ground/horizon via SCANLINE spans, not per-pixel testing. The
  // horizon boundary (ahY = dx*sr + dy*cr) is LINEAR in dx for a fixed
  // row, so each row's crossing point can be solved directly instead of
  // testing every pixel - this cuts per-frame work from O(r^2) individual
  // drawPixel calls to O(r) drawFastHLine calls, which matters a great
  // deal on a Cortex-M0+ with no hardware FPU.
  int ahX0 = isRect ? x : cx - r, ahX1 = isRect ? x + w - 1 : cx + r;
  int ahY0 = isRect ? y : cy - r, ahY1 = isRect ? y + h - 1 : cy + r;
  // Precomputed once, not re-checked per scanline - this loop runs per row
  // and is already one of the more performance-sensitive spots in the sketch.
  bool ahDrawGnd = (gndColor != C_TRANSPARENT), ahDrawLine = (lineColor != C_TRANSPARENT);
  for (int py = ahY0; py <= ahY1; py++) {
    int dy = py - cy;
    int rowL, rowR;
    if (isRect) { rowL = ahX0 - cx; rowR = ahX1 - cx; }
    else {
      float discr = (float)r*r - (float)dy*dy;
      if (discr < 0) continue;
      float halfW = sqrtf(discr);
      rowL = (int)ceilf(-halfW); rowR = (int)floorf(halfW);
      if (rowL > rowR) continue;
    }
    // A two-branch version of this (a dx-independent formula near roll=0, a
    // dx-dependent one elsewhere) still left a residual, visible jump right
    // at the switchover: the two branches are genuinely different
    // approximations of the same line, not equivalent forms of the same
    // formula, so they don't actually agree at any finite boundary - only
    // in the mathematical limit at roll=0 exactly. A single formula used
    // everywhere, with only a tiny epsilon guard against literal division by
    // zero (not a "which formula" threshold), removes the mismatch instead
    // of just narrowing it.
    float srASafe = (fabsf(srA) < 1e-5f) ? (srA>=0?1e-5f:-1e-5f) : srA;
    float crossDx = (pitchPx - dy*crA) / srASafe;
    float halfThick = 0.8f/fabsf(srASafe);
    // Tight exact bound matching the single-pixel |d0|<0.8 test: ceil the
    // lower edge and floor the upper edge, not the other way round, or the
    // line band ends up a pixel too wide on each side.
    int hlL = (int)ceilf(crossDx - halfThick);
    int hlR = (int)floorf(crossDx + halfThick);
    // Clamping the ENDPOINTS to just beyond the row (not the width) is what
    // keeps this correct as srA -> 0: the crossing point drifts arbitrarily
    // far from the row, and a width clamped around a far-away point misses
    // the row's actual position entirely rather than converging on it.
    hlL = max(hlL, rowL-1); hlR = min(hlR, rowR+1);
    int gndL, gndR;
    if (srASafe > 0) { gndL=hlR+1; gndR=rowR; }
    else              { gndL=rowL; gndR=hlL-1; }
    if (ahDrawGnd && gndR >= gndL) { int a=max(gndL,rowL), b=min(gndR,rowR); if(b>=a) GFX.drawFastHLine(cx+a, py, b-a+1, gndColor); }
    if (ahDrawLine && hlR >= hlL) { int a=max(hlL,rowL), b=min(hlR,rowR); if(b>=a) GFX.drawFastHLine(cx+a, py, b-a+1, lineColor); }
  }
  // Pitch ladder (rungs + numbers), rotated with roll and offset with pitch
  // exactly like the sky/ground fill above, so it stays aligned with the horizon.
  if (true) {
    float ladderPx = max(8.0f, r*0.12f); int ladderSz = gfxSizeF(ladderPx);
    for (int pp = -30; pp <= 30; pp += 10) {
      if (pp == 0) continue;
      float ly = -pp * pxPerDeg + pitchPx;   // pre-rotation local y (post-translate)
      uint16_t rungColor = (pp > 0) ? ladderLineColorUp : ladderLineColorDown;
      uint16_t lblColor  = (pp > 0) ? ladderColorUp : ladderColorDown;
      float len = (pp % 20 == 0) ? (r*0.45f) : (r*0.28f);
      float lx0=-len, lx1=-len*0.3f, lx2=len*0.3f, lx3=len;
      // Forward transform for rotate(-roll): dx=lx*cr+ly*sr, dy=-lx*sr+ly*cr
      int ax=fl(cx+lx0*crA+ly*srA), ay=fl(cy+-lx0*srA+ly*crA);
      int bx=fl(cx+lx1*crA+ly*srA), by=fl(cy+-lx1*srA+ly*crA);
      int dx3=fl(cx+lx2*crA+ly*srA), dy3=fl(cy+-lx2*srA+ly*crA);
      int ex=fl(cx+lx3*crA+ly*srA), ey=fl(cy+-lx3*srA+ly*crA);
      // isRect had no bounds check at all before (isRect ||
      // short-circuited past it unconditionally) - checking both outer
      // endpoints of the tick's full span against the rectangle's actual
      // bounds here, the same way the label footprint check below already
      // does, rather than only ever validating the circular case.
      bool aOk = isRect ? (ax>=x && ax<=x+w-1 && ay>=y && ay<=y+h-1) : ((ax-cx)*(ax-cx)+(ay-cy)*(ay-cy) <= r*r);
      bool eOk = isRect ? (ex>=x && ex<=x+w-1 && ey>=y && ey<=y+h-1) : ((ex-cx)*(ex-cx)+(ey-cy)*(ey-cy) <= r*r);
      bool inCircle = aOk && eOk;
      if (inCircle && rungColor != C_TRANSPARENT) { GFX.drawLine(ax,ay,bx,by,rungColor); GFX.drawLine(dx3,dy3,ex,ey,rungColor); }
      if (true && lblColor != C_TRANSPARENT) {
        float gap = max(5.0f, r*0.09f);
        int lax=fl(cx+(-len-gap)*crA+ly*srA), lay=fl(cy+-(-len-gap)*srA+ly*crA);
        int rax=fl(cx+(len+gap)*crA+ly*srA),  ray=fl(cy+-(len+gap)*srA+ly*crA);
        // Bounds check against the LABEL's own footprint (2-digit text box,
        // centred on the cursor via ladderOffX/Y), not the tick endpoint - the
        // label sits further out than the tick (+gap), so checking the tick's
        // own point let text clip past the edge and smear, since the fill only
        // ever clears the instrument's own circle/rect. A few px of extra
        // margin makes labels blank out a beat before they'd actually clip,
        // instead of right at the pixel where clipping starts.
        int txtHalfW = gfxCharW(ladderSz) + 2, txtHalfH = gfxCharH(ladderSz)/2 + 2;
        bool leftOk, rightOk;
        if (isRect) {
          leftOk  = (lax-txtHalfW >= x && lax+txtHalfW <= x+w-1 && lay-txtHalfH >= y && lay+txtHalfH <= y+h-1);
          rightOk = (rax-txtHalfW >= x && rax+txtHalfW <= x+w-1 && ray-txtHalfH >= y && ray+txtHalfH <= y+h-1);
        } else {
          float safeR = r - (float)max(txtHalfW, txtHalfH);
          if (safeR < 0) safeR = 0;
          float distL = sqrtf((float)(lax-cx)*(lax-cx) + (float)(lay-cy)*(lay-cy));
          float distR = sqrtf((float)(rax-cx)*(rax-cx) + (float)(ray-cy)*(ray-cy));
          leftOk  = (distL <= safeR);
          rightOk = (distR <= safeR);
        }
        if (leftOk)  drawNum(abs(pp), ladderPx, lax-(0), lay+(0), 1, 1, lblColor);
        if (rightOk) drawNum(abs(pp), ladderPx, rax+(0), ray+(0), 1, 1, lblColor);
      }
    }
  }
  // Roll ticks (fixed bezel scale - does NOT rotate with roll). Their
  // angles never change at runtime, so - like the altimeter's scale -
  // they're computed once and just replayed as plain integers after that.
  if (true) {
    static int16_t _rtx1[13], _rty1[13], _rtx2[13], _rty2[13];
    static bool _rollTicksComputed = false;
    if (!_rollTicksComputed) {
      int idx = 0;
      for (int a = -60; a <= 60; a += 10, idx++) {
        float ang = (-90 + a + rot) * RAD;
        int tLen = (a % 30 == 0) ? 8 : 4;
        int inner = (r - 2) - tLen;
        _rtx1[idx] = cx + cosFast(ang)*(r-2); _rty1[idx] = cy + sinFast(ang)*(r-2);
        _rtx2[idx] = cx + cosFast(ang)*inner; _rty2[idx] = cy + sinFast(ang)*inner;
      }
      _rollTicksComputed = true;
    }
    if (ahDrawLine) for (int idx = 0; idx < 13; idx++) GFX.drawLine(_rtx1[idx], _rty1[idx], _rtx2[idx], _rty2[idx], lineColor);
  }
  // Roll triangle marker - rotates WITH roll around the fixed bezel
  if (true && refColor != C_TRANSPARENT) {
    float triH = max(4.0f, r*0.18f), triW = max(3.0f, r*0.1f);
    float tlx=0, tly=-(r-1), blx=-triW, bly=-(r-1-triH), brx=triW, bry=-(r-1-triH);
    int ttx=fl(cx+tlx*crA+tly*srA), tty=fl(cy+-tlx*srA+tly*crA);
    int tbx=fl(cx+blx*crA+bly*srA), tby=fl(cy+-blx*srA+bly*crA);
    int tcx=fl(cx+brx*crA+bry*srA), tcy=fl(cy+-brx*srA+bry*crA);
    GFX.fillTriangle(ttx,tty, tbx,tby, tcx,tcy, refColor);
  }
  // Center reference (aircraft symbol) - fixed relative to the instrument
  // body (never rotates with live roll), but still needs to rotate along
  // with everything else when the instrument's own static rotation is set -
  // otherwise it stays screen-up while the horizon/ticks rotate around it.
  if (refColor != C_TRANSPARENT) {
  float refRad = -rot * RAD, crR = cosFast(refRad), srR = sinFast(refRad);
    { float lx1=-0.4200f*r, ly1=0.0000f*r, lx2=-0.1200f*r, ly2=0.0000f*r;
      GFX.drawLine(cx+lx1*crR+ly1*srR, cy-lx1*srR+ly1*crR, cx+lx2*crR+ly2*srR, cy-lx2*srR+ly2*crR, refColor); }
    { float lx1=0.1200f*r, ly1=0.0000f*r, lx2=0.4200f*r, ly2=0.0000f*r;
      GFX.drawLine(cx+lx1*crR+ly1*srR, cy-lx1*srR+ly1*crR, cx+lx2*crR+ly2*srR, cy-lx2*srR+ly2*crR, refColor); }
    { float lx1=-0.1200f*r, ly1=0.0000f*r, lx2=-0.1200f*r, ly2=0.1000f*r;
      GFX.drawLine(cx+lx1*crR+ly1*srR, cy-lx1*srR+ly1*crR, cx+lx2*crR+ly2*srR, cy-lx2*srR+ly2*crR, refColor); }
    { float lx1=0.1200f*r, ly1=0.0000f*r, lx2=0.1200f*r, ly2=0.1000f*r;
      GFX.drawLine(cx+lx1*crR+ly1*srR, cy-lx1*srR+ly1*crR, cx+lx2*crR+ly2*srR, cy-lx2*srR+ly2*crR, refColor); }
    GFX.fillCircle(cx, cy, 2.0000f, refColor);
  }
  // Border drawn LAST so the circular clip fill never paints over it
  if (borderColor != C_TRANSPARENT) {
    if (isRect) { for (int bi=0;bi<2;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
    else        { for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor); }
  }
  if (isnan(rollRaw) || isnan(pitchRaw)) {
    int d = r*0.7f;
    thickLine(cx-d, cy-d, cx+d, cy+d, 3, 0xE4);
    thickLine(cx+d, cy-d, cx-d, cy+d, 3, 0xE4);
  }
}

// ---- hud-frame #23:  ----
void draw_hud_frame_17(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x0A;
  uint16_t ladderColor= 0x0A;
  uint16_t ladderColorUp   = 0x0A;
  uint16_t ladderColorDown = 0x0A;
  uint16_t ladderLineColorUp   = 0x0A;
  uint16_t ladderLineColorDown = 0x0A;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = 0x0A;
  uint16_t hfAccent = 0x3F;
  uint16_t hfInner = 0x05;
  uint16_t hfFill = 0x00;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 0 ? 0 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 0 ? 0 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 0, x + 179, y + 0, 1, hfLine);
  if (hfLine != C_TRANSPARENT) thickLine(x + 179, y + 0, x + 179, y + 16, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 16, x + 170, y + 25, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 170, y + 25, x + 9, y + 25, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 25, x + 0, y + 16, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 16, x + 0, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 0, x + 14, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 0, x + 165, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 0, x + 179, y + 8, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 16, x + 179, y + 8, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 170, y + 25, x + 156, y + 25, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 25, x + 23, y + 25, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 16, x + 0, y + 8, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 0, x + 0, y + 8, 2, hfAccent);
}

// ---- heading-tape #24: VFR_HUD.heading ----
void draw_heading_tape_18(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x00;
  uint16_t borderColor = 0x05;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x3F;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;
  uint16_t northColor = 0xE9;


  // --- Heading Tape ---
  float hdgRaw = mav.heading, heading = nz(hdgRaw);
  bool showVal = true;
  bool showLabels = true;
  bool showTicksH = true;
  bool showPtrH = true;
  GFX.fillRect(x, y, w, h, bgColor);
  if (true && borderColor != C_TRANSPARENT) { for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
  float pxPerDeg = w / 90.0f; int midX = x + w/2;
  float startH = floorf((heading - 45) / 10.0f) * 10.0f;
  float hFineStep = 10.0f / 1.0f;
  int hSteps = (int)ceilf(90.0f/hFineStep) + 2;
  float hMajTop = h*0.3f + 0.00f, hMajBottom = hMajTop + (h*0.3f);
  float hMinTop = h*0.42f + 0.00f, hMinBottom = hMinTop + (h*0.18f);
  for (int i = 0; i <= hSteps; i++) {
    float a = startH + i*hFineStep;
    if (a > heading + 45) break;
    int px = fl(midX + (a - heading) * pxPerDeg);
    if (px < x || px >= x + w) continue;
    bool isMajor = (i % 1) == 0;
    int norm = (((int)roundf(a)) % 360 + 360) % 360;
    if (showTicksH) {
      uint16_t tc = isMajor?tickColor:subTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(px, y + (isMajor?hMajTop:hMinTop), px, y + (isMajor?hMajBottom:hMinBottom), tc);
    }
    if (isMajor && norm % 30 == 0 && showLabels) {
      uint16_t lc = norm == 0 ? northColor : txtColor;
      char lb[8]; if (norm % 90 == 0) { lb[0] = "NESW"[norm/90]; lb[1] = 0; } else snprintf(lb, sizeof(lb), "%03d", norm);
      float hlPx = h*0.28f; int hlW = gfxCharW(gfxSizeF(hlPx)) * (int)strlen(lb), hlX = px + (0) - hlW/2;
      if (hlX >= x && hlX + hlW <= x + w) drawTxt(lb, hlPx, px + (0), y + h*0.78f + (0), 1, 1, lc);
    }
  }
  // Center pointer - back at the top, keeping the downward-pointing
  // orientation: flat base at the top edge, apex hanging down into
  // the tick marks.
  if (showPtrH && ptrColor != C_TRANSPARENT) {
    float pw = max(3.0f, w*0.025f);
    GFX.fillTriangle(midX, y+h*0.25f, midX - pw, y, midX + pw, y, ptrColor);
    GFX.fillRect(midX - 1, y, 2, h*0.3f, ptrColor);
  }
  if (showVal) {
    float vPx = h*0.3f; int vSz = gfxSizeF(vPx);
    int vCharW=gfxCharW(vSz), vCharH=gfxCharH(vSz);
    float bw = max(28.0f, (float)(3*vCharW+8)), bh = max((float)(vCharH+4), h*0.33f);
    if (boxBg != C_TRANSPARENT) GFX.fillRect(midX - bw/2 + (0), y + h - bh - 1 + (0), bw, bh, boxBg);
    char hbuf[8]; snprintf(hbuf, sizeof(hbuf), "%03d", (int)((lroundf(heading) % 360 + 360) % 360)); if (isnan(hdgRaw)) strcpy(hbuf, "---");
    drawTxt(hbuf, vPx, midX + (0), fl(y + h - bh - 1) + bh/2 + (0), 1, 1, 0x00);
  }
}

// ---- airspeed-tape #25: VFR_HUD.airspeed ----
void draw_airspeed_tape_19(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x00;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x3F;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Vertical Tape ---
  float valRaw = mav.airspeed, value = nz(valRaw);
  bool showVal    = true;
  bool showUnit   = false;
  bool showLabels = true;
  bool showTicksB = true;
  bool showPtr    = true;
  GFX.fillRect(x, y, w, h, bgColor);
  if (true && borderColor != C_TRANSPARENT) { for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
  float range = 50.00f;
  float pxPerUnit = h / max(1.0f, range * 0.4f);
  int midY = y + h/2;
  float step = range > 500 ? 100 : range > 100 ? 50 : range > 20 ? 5 : 1;
  float startV = floorf((value - range*0.2f) / step) * step;
  float fineStep = step / 1.0f;
  int nSteps = (int)ceilf((range*0.4f)/fineStep) + 2;
  // Index-based stepping (not accumulated float) keeps majors landing exactly
  // on tick boundaries - matches the editor's approach.
  float tPx = w*0.14f; int tCh = gfxCharH(gfxSizeF(tPx));
  for (int i = 0; i <= nSteps; i++) {
    float v = startV + i*fineStep;
    if (v > value + range*0.2f) break;
    int py = fl(midY - (v - value) * pxPerUnit);
    if (py < y || py >= y + h) continue;
    bool isMajor = (i % 1) == 0;
    if (showTicksB) {
      float x0 = w * (isMajor ? 0.6000f : 0.7250f);
      uint16_t tc = isMajor ? tickColor : subTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(x + x0, py, x + w*0.8500f, py, tc);
    }
    int ly = py + (0) - tCh/2;
    if (isMajor && showLabels && ly >= y && ly + tCh <= y + h) {
      char tickBuf[12]; snprintf(tickBuf, sizeof(tickBuf), "%ld", lroundf(v));
      drawTxt(tickBuf, tPx, x + w*0.6000f - w*0.05f + (0), py + (0), 2, 1, txtColor);
    }
  }
  if (showPtr && ptrColor != C_TRANSPARENT) {
    float ph = max(3.0f, h*0.03f);
    GFX.fillTriangle(x+w*0.8500f, midY, x+w*0.9500f, midY-ph, x+w*0.9500f, midY+ph, ptrColor);
  }
  // Value box - sized to the actual printed text, not a fixed
  // fraction of the tape width, so it never looks oversized for a
  // short reading or clipped for a long one.
  if (showVal) {
    float vPx = w*0.16f; int vSz = gfxSizeF(vPx);
    char vbuf[16]; snprintf(vbuf, sizeof(vbuf), "%ld", lroundf(value)); if (isnan(valRaw)) strcpy(vbuf, "--");
    int charW = gfxCharW(vSz), charH = gfxCharH(vSz);
    int vw = strlen(vbuf) * charW;
    float bh = max((float)(charH+4), h*0.09f);
    float boxW = vw + charW;
    float boxX = x + w*0.05f;
    if (boxBg != C_TRANSPARENT) GFX.fillRect(boxX + (0), midY - bh/2 + (0), boxW, bh, boxBg);
    drawTxt(vbuf, vPx, boxX + charW/2 + (0), midY + (0), 0, 1, 0x00);
  }
  if (showUnit) drawTxt("m/s", w*0.12f, x + w/2, y + h - max(6.0f, h*0.04f), 1, 1, tickColor);
}

// ---- altimeter-tape #26: VFR_HUD.alt ----
void draw_altimeter_tape_20(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x00;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x3F;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Vertical Tape ---
  float valRaw = mav.alt, value = nz(valRaw);
  bool showVal    = true;
  bool showUnit   = false;
  bool showLabels = true;
  bool showTicksB = true;
  bool showPtr    = true;
  GFX.fillRect(x, y, w, h, bgColor);
  if (true && borderColor != C_TRANSPARENT) { for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
  float range = 200.00f;
  float pxPerUnit = h / max(1.0f, range * 0.4f);
  int midY = y + h/2;
  float step = range > 500 ? 100 : range > 100 ? 50 : range > 20 ? 5 : 1;
  float startV = floorf((value - range*0.2f) / step) * step;
  float fineStep = step / 1.0f;
  int nSteps = (int)ceilf((range*0.4f)/fineStep) + 2;
  // Index-based stepping (not accumulated float) keeps majors landing exactly
  // on tick boundaries - matches the editor's approach.
  float tPx = w*0.14f; int tCh = gfxCharH(gfxSizeF(tPx));
  for (int i = 0; i <= nSteps; i++) {
    float v = startV + i*fineStep;
    if (v > value + range*0.2f) break;
    int py = fl(midY - (v - value) * pxPerUnit);
    if (py < y || py >= y + h) continue;
    bool isMajor = (i % 1) == 0;
    if (showTicksB) {
      float x0 = w * (isMajor ? 0.6000f : 0.7250f);
      uint16_t tc = isMajor ? tickColor : subTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(x + x0, py, x + w*0.8500f, py, tc);
    }
    int ly = py + (0) - tCh/2;
    if (isMajor && showLabels && ly >= y && ly + tCh <= y + h) {
      char tickBuf[12]; snprintf(tickBuf, sizeof(tickBuf), "%ld", lroundf(v));
      drawTxt(tickBuf, tPx, x + w*0.6000f - w*0.05f + (0), py + (0), 2, 1, txtColor);
    }
  }
  if (showPtr && ptrColor != C_TRANSPARENT) {
    float ph = max(3.0f, h*0.03f);
    GFX.fillTriangle(x+w*0.8500f, midY, x+w*0.9500f, midY-ph, x+w*0.9500f, midY+ph, ptrColor);
  }
  // Value box - sized to the actual printed text, not a fixed
  // fraction of the tape width, so it never looks oversized for a
  // short reading or clipped for a long one.
  if (showVal) {
    float vPx = w*0.16f; int vSz = gfxSizeF(vPx);
    char vbuf[16]; snprintf(vbuf, sizeof(vbuf), "%ld", lroundf(value)); if (isnan(valRaw)) strcpy(vbuf, "--");
    int charW = gfxCharW(vSz), charH = gfxCharH(vSz);
    int vw = strlen(vbuf) * charW;
    float bh = max((float)(charH+4), h*0.09f);
    float boxW = vw + charW;
    float boxX = x + w*0.05f;
    if (boxBg != C_TRANSPARENT) GFX.fillRect(boxX + (0), midY - bh/2 + (0), boxW, bh, boxBg);
    drawTxt(vbuf, vPx, boxX + charW/2 + (0), midY + (0), 0, 1, 0x00);
  }
  if (showUnit) drawTxt("m", w*0.12f, x + w/2, y + h - max(6.0f, h*0.04f), 1, 1, tickColor);
}

// ---- static-text #27:  ----
void draw_static_text_21(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x3F;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x3F;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Static text ---
  ;
  drawTxt("SPD", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #28:  ----
void draw_static_text_22(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x3F;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x3F;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Static text ---
  ;
  drawTxt("ALT", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- segment-ring #29: GS ----
void draw_segment_ring_23(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x3F;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.groundspeed);
  float minV = 0, maxV = 150;
  int digits = 0;
  ;
  static const int16_t SEG[20][4] = {{12,40,8,44},{10,36,4,39},{8,32,2,33},{8,27,2,27},{9,23,3,21},{11,18,5,15},{13,14,9,10},{17,11,14,6},{21,9,19,4},{26,8,25,2},{30,8,31,2},{35,9,37,4},{39,11,42,6},{43,14,47,10},{45,18,51,15},{47,23,53,21},{48,27,54,27},{48,32,54,33},{46,36,52,39},{44,40,48,44}};
  static const uint16_t SEGC[20] = {0x3F,0x3F,0x3B,0x3B,0x3B,0x3B,0x3B,0x3B,0x37,0x37,0x37,0x37,0x37,0x33,0x33,0x33,0x33,0x33,0x33,0x2F};
  uint16_t segTrack = 0x05;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 20 + 0.5f);
  for (int i = 0; i < 20; i++) {
    bool on = (i < lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == lit - 1) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 2, col);
  }
  if (segRing != C_TRANSPARENT) {
  }
  int vSz = gfxSizeF(8.00f);
  int lSz = gfxSizeF(8.00f);
  int vCw = gfxCharW(vSz), vCh = gfxCharH(vSz);
  int lCw = gfxCharW(lSz), lCh = gfxCharH(lSz);
  bool lblOn = true && labelColor != C_TRANSPARENT;
  bool valOn = true && segText != C_TRANSPARENT;
  int vy = cy - vCh/2 - ((lblOn && valOn) ? (lCh + 2)/2 : 0);
  if (valOn) {
    char vbuf[32]; dtostrf(v, 1, digits, vbuf);
    GFX.setTextColor(segText); GFX.setTextSize(vSz);
    GFX.setCursor(cx - ((int)strlen(vbuf) * vCw)/2 + (0), vy + (0)); GFX.print(vbuf);
  }
  if (lblOn) {
    const char* lbl = "GS";
    GFX.setTextColor(labelColor); GFX.setTextSize(lSz);
    GFX.setCursor(cx - ((int)strlen(lbl) * lCw)/2 + (0), (valOn ? vy + vCh + 2 : cy - lCh/2) + (0)); GFX.print(lbl);
  }
}

// ---- segment-ring #30: AMP ----
void draw_segment_ring_24(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x3F;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.current);
  float minV = 0, maxV = 40;
  int digits = 0;
  ;
  static const int16_t SEG[20][4] = {{12,40,8,44},{10,36,4,39},{8,32,2,33},{8,27,2,27},{9,23,3,21},{11,18,5,15},{13,14,9,10},{17,11,14,6},{21,9,19,4},{26,8,25,2},{30,8,31,2},{35,9,37,4},{39,11,42,6},{43,14,47,10},{45,18,51,15},{47,23,53,21},{48,27,54,27},{48,32,54,33},{46,36,52,39},{44,40,48,44}};
  static const uint16_t SEGC[20] = {0x3F,0x5F,0x5F,0x5F,0x7F,0x7F,0x7F,0x9E,0x9E,0x9E,0xBE,0xBA,0xBA,0xD9,0xD9,0xD9,0xF9,0xF9,0xF9,0xF8};
  uint16_t segTrack = 0x05;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 20 + 0.5f);
  for (int i = 0; i < 20; i++) {
    bool on = (i < lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == lit - 1) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 2, col);
  }
  if (segRing != C_TRANSPARENT) {
  }
  int vSz = gfxSizeF(8.00f);
  int lSz = gfxSizeF(8.00f);
  int vCw = gfxCharW(vSz), vCh = gfxCharH(vSz);
  int lCw = gfxCharW(lSz), lCh = gfxCharH(lSz);
  bool lblOn = true && labelColor != C_TRANSPARENT;
  bool valOn = true && segText != C_TRANSPARENT;
  int vy = cy - vCh/2 - ((lblOn && valOn) ? (lCh + 2)/2 : 0);
  if (valOn) {
    char vbuf[32]; dtostrf(v, 1, digits, vbuf);
    GFX.setTextColor(segText); GFX.setTextSize(vSz);
    GFX.setCursor(cx - ((int)strlen(vbuf) * vCw)/2 + (0), vy + (0)); GFX.print(vbuf);
  }
  if (lblOn) {
    const char* lbl = "AMP";
    GFX.setTextColor(labelColor); GFX.setTextSize(lSz);
    GFX.setCursor(cx - ((int)strlen(lbl) * lCw)/2 + (0), (valOn ? vy + vCh + 2 : cy - lCh/2) + (0)); GFX.print(lbl);
  }
}

// ---- segment-ring #31: VLT ----
void draw_segment_ring_25(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xE9;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xE9;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.voltage);
  float minV = 9, maxV = 13;
  int digits = 1;
  ;
  static const int16_t SEG[20][4] = {{12,40,8,44},{10,36,4,39},{8,32,2,33},{8,27,2,27},{9,23,3,21},{11,18,5,15},{13,14,9,10},{17,11,14,6},{21,9,19,4},{26,8,25,2},{30,8,31,2},{35,9,37,4},{39,11,42,6},{43,14,47,10},{45,18,51,15},{47,23,53,21},{48,27,54,27},{48,32,54,33},{46,36,52,39},{44,40,48,44}};
  static const uint16_t SEGC[20] = {0xE9,0xE9,0xE9,0xEE,0xCE,0xCE,0xCE,0xB2,0xB2,0xB2,0x92,0x97,0x97,0x77,0x77,0x7B,0x5B,0x5B,0x5F,0x3F};
  uint16_t segTrack = 0x05;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 20 + 0.5f);
  for (int i = 0; i < 20; i++) {
    bool on = (i < lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == lit - 1) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 2, col);
  }
  if (segRing != C_TRANSPARENT) {
  }
  int vSz = gfxSizeF(8.00f);
  int lSz = gfxSizeF(8.00f);
  int vCw = gfxCharW(vSz), vCh = gfxCharH(vSz);
  int lCw = gfxCharW(lSz), lCh = gfxCharH(lSz);
  bool lblOn = true && labelColor != C_TRANSPARENT;
  bool valOn = true && segText != C_TRANSPARENT;
  int vy = cy - vCh/2 - ((lblOn && valOn) ? (lCh + 2)/2 : 0);
  if (valOn) {
    char vbuf[32]; dtostrf(v, 1, digits, vbuf);
    GFX.setTextColor(segText); GFX.setTextSize(vSz);
    GFX.setCursor(cx - ((int)strlen(vbuf) * vCw)/2 + (0), vy + (0)); GFX.print(vbuf);
  }
  if (lblOn) {
    const char* lbl = "VLT";
    GFX.setTextColor(labelColor); GFX.setTextSize(lSz);
    GFX.setCursor(cx - ((int)strlen(lbl) * lCw)/2 + (0), (valOn ? vy + vCh + 2 : cy - lCh/2) + (0)); GFX.print(lbl);
  }
}

// ---- radar #32:  ----
void draw_radar_26(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x00;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Radar ---
  uint16_t gridColor = 0x0A;
  uint16_t sweepColor = 0x3F;
  uint16_t blobColor = 0x06;
  uint16_t planeColor = 0xF8;
  uint16_t homeColor = 0x3F;
  GFX.fillCircle(cx, cy, r, bgColor);
  // Clouds are stationary in the world - in plane-center mode the plane
  // itself is what's moving, so the cloud field scrolls opposite to the
  // plane's own displacement from home (the only fixed world point this
  // tool has). Exactly home's own unclamped, heading-up, range-normalized
  // offset from the plane - the same direction the home marker itself is
  // plotted in below, just added to each blob's stored position. Unclamped
  // here deliberately (the marker below clamps to the edge; the scroll
  // needs the true, unbounded distance). Home-center mode leaves this at
  // zero: home is the fixed center there, and clouds share that same
  // fixed world reference frame, so nothing needs to move.
  float cloudOffX = 0, cloudOffY = 0;
  {
    float relBU = fmodf(nz(homeBearingDeg()) - nz(mav.heading) + 360.0f, 360.0f);
    float distRatioU = nz(homeDistanceM()) / 500.0f;
    float angU = (relBU - 90.0f) * RAD;
    cloudOffX = cosFast(angU) * distRatioU;
    cloudOffY = sinFast(angU) * distRatioU;
  }
  if (gridColor != C_TRANSPARENT) {
    for (int ri=1;ri<=2;ri++) {
      GFX.drawCircle(cx, cy, (int)(r*ri/2.0f), gridColor);
    }
    rotLine(cx, cy, cx-r, cy, cx+r, cy, rot, gridColor);
    rotLine(cx, cy, cx, cy-r, cx, cy+r, rot, gridColor);
  }
  // Purely decorative motion, not driven by any telemetry value.
  if (sweepColor != C_TRANSPARENT) {
    float sweepDeg;
    sweepDeg = fmodf(millis(), 4000.0f) / 4000.0f * 360.0f;
    float sweepRad = (sweepDeg - 90.0f + rot) * RAD;
    GFX.drawLine(cx, cy, fl(cx+cosFast(sweepRad)*r), fl(cy+sinFast(sweepRad)*r), sweepColor);
  }
  // Off-center point's bearing: plane->home directly in plane-center mode,
  // or the reciprocal (home->plane) bearing in home-center mode, since
  // homeBearingDeg() is always "from the aircraft".
  float radarRawBearing = nz(homeBearingDeg());
  float radarRelBearing = fmodf((radarRawBearing - nz(mav.heading)) + 360.0f, 360.0f);
  bool homeKnown = !isnan(homeDistanceM()) && !isnan(mav.heading);
  float radarDist = min(nz(homeDistanceM()), 500.0f);
  float radarDistRatio = radarDist / 500.0f;
  float radarMarkAng = (radarRelBearing - 90.0f + rot) * RAD;
  int radarMarkX = cx + (int)(cosFast(radarMarkAng)*radarDistRatio*r);
  int radarMarkY = cy + (int)(sinFast(radarMarkAng)*radarDistRatio*r);
  uint16_t offCenterColor = homeColor;
  if (homeKnown && offCenterColor != C_TRANSPARENT) GFX.fillCircle(radarMarkX, radarMarkY, max(2,(int)(r*0.06f)), offCenterColor);
  uint16_t centerColor = planeColor;
  if (centerColor != C_TRANSPARENT) { rotLine(cx, cy, cx-4, cy, cx+4, cy, rot, centerColor); rotLine(cx, cy, cx, cy-4, cx, cy+4, rot, centerColor); }
  if (borderColor != C_TRANSPARENT) {
  for (int bi=0;bi<1;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
  }
}

// ---- text-value #33: GPS_RAW.satellites ----
void draw_text_value_27(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0xFF;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x0A;
  uint16_t color      = 0xFF;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0xFF;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Text value ---
  float valRaw = mav.satellites, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 12.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #34:  ----
void draw_static_text_28(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x77;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Static text ---
  ;
  drawTxt("SATS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #35: RC_CHANNELS.rssi ----
void draw_text_value_29(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0xFF;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x0A;
  uint16_t color      = 0xFF;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0xFF;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Text value ---
  float valRaw = mav.rssi, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 12.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #36:  ----
void draw_static_text_30(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x77;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Static text ---
  ;
  drawTxt("RSSI", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #37: HOME_DISTANCE ----
void draw_text_value_31(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0xFF;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x0A;
  uint16_t color      = 0xFF;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0xFF;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Text value ---
  float valRaw = homeDistanceM(), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 12.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #38:  ----
void draw_static_text_32(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x77;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Static text ---
  ;
  drawTxt("HOME M", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #39: VFR_HUD.climb ----
void draw_text_value_33(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x0A;
  uint16_t ptrColor    = 0xFF;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x0A;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x0A;
  uint16_t color      = 0xFF;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0xFF;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x0A;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Text value ---
  float valRaw = mav.climb, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 12.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #40:  ----
void draw_static_text_34(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x77;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Static text ---
  ;
  drawTxt("CLIMB", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- segment-ring #41: HDG ----
void draw_segment_ring_35(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x3F;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.heading);
  float minV = 0, maxV = 360;
  int digits = 0;
  ;
  static const int16_t SEG[20][4] = {{12,40,8,44},{10,36,4,39},{8,32,2,33},{8,27,2,27},{9,23,3,21},{11,18,5,15},{13,14,9,10},{17,11,14,6},{21,9,19,4},{26,8,25,2},{30,8,31,2},{35,9,37,4},{39,11,42,6},{43,14,47,10},{45,18,51,15},{47,23,53,21},{48,27,54,27},{48,32,54,33},{46,36,52,39},{44,40,48,44}};
  static const uint16_t SEGC[20] = {0x3F,0x3F,0x3B,0x3B,0x3B,0x3B,0x3B,0x3B,0x37,0x37,0x37,0x37,0x37,0x33,0x33,0x33,0x33,0x33,0x33,0x2F};
  uint16_t segTrack = 0x05;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 20 + 0.5f);
  for (int i = 0; i < 20; i++) {
    bool on = (i < lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == lit - 1) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 2, col);
  }
  if (segRing != C_TRANSPARENT) {
  }
  int vSz = gfxSizeF(8.00f);
  int lSz = gfxSizeF(8.00f);
  int vCw = gfxCharW(vSz), vCh = gfxCharH(vSz);
  int lCw = gfxCharW(lSz), lCh = gfxCharH(lSz);
  bool lblOn = true && labelColor != C_TRANSPARENT;
  bool valOn = true && segText != C_TRANSPARENT;
  int vy = cy - vCh/2 - ((lblOn && valOn) ? (lCh + 2)/2 : 0);
  if (valOn) {
    char vbuf[32]; dtostrf(v, 1, digits, vbuf);
    GFX.setTextColor(segText); GFX.setTextSize(vSz);
    GFX.setCursor(cx - ((int)strlen(vbuf) * vCw)/2 + (0), vy + (0)); GFX.print(vbuf);
  }
  if (lblOn) {
    const char* lbl = "HDG";
    GFX.setTextColor(labelColor); GFX.setTextSize(lSz);
    GFX.setCursor(cx - ((int)strlen(lbl) * lCw)/2 + (0), (valOn ? vy + vCh + 2 : cy - lCh/2) + (0)); GFX.print(lbl);
  }
}

// ---- segment-ring #42: VS ----
void draw_segment_ring_36(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0x3F;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x77;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x3F;
  uint16_t trackColor = 0x05;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Segment Ring (segment end-points are fixed at design time) ---
  float value = nz(mav.climb);
  float minV = 0, maxV = 10;
  int digits = 1;
  ;
  static const int16_t SEG[20][4] = {{12,40,8,44},{10,36,4,39},{8,32,2,33},{8,27,2,27},{9,23,3,21},{11,18,5,15},{13,14,9,10},{17,11,14,6},{21,9,19,4},{26,8,25,2},{30,8,31,2},{35,9,37,4},{39,11,42,6},{43,14,47,10},{45,18,51,15},{47,23,53,21},{48,27,54,27},{48,32,54,33},{46,36,52,39},{44,40,48,44}};
  static const uint16_t SEGC[20] = {0x3F,0x5F,0x5F,0x5F,0x7F,0x7F,0x7F,0x9E,0x9E,0x9E,0xBE,0xBA,0xBA,0xD9,0xD9,0xD9,0xF9,0xF9,0xF9,0xF8};
  uint16_t segTrack = 0x05;
  uint16_t segTip   = 0xFF;
  uint16_t segRing  = 0x0A;
  uint16_t segText  = 0xFF;
  float v = constrain(value, minV, maxV);
  float span = maxV - minV; if (span == 0) span = 1;
  int lit = (int)(((v - minV) / span) * 20 + 0.5f);
  for (int i = 0; i < 20; i++) {
    bool on = (i < lit);
    uint16_t col = on ? SEGC[i] : segTrack;
    if (on && lit > 0 && segTip != C_TRANSPARENT && i == lit - 1) col = segTip;
    if (col != C_TRANSPARENT) thickLine(x + SEG[i][0], y + SEG[i][1], x + SEG[i][2], y + SEG[i][3], 2, col);
  }
  if (segRing != C_TRANSPARENT) {
  }
  int vSz = gfxSizeF(8.00f);
  int lSz = gfxSizeF(8.00f);
  int vCw = gfxCharW(vSz), vCh = gfxCharH(vSz);
  int lCw = gfxCharW(lSz), lCh = gfxCharH(lSz);
  bool lblOn = true && labelColor != C_TRANSPARENT;
  bool valOn = true && segText != C_TRANSPARENT;
  int vy = cy - vCh/2 - ((lblOn && valOn) ? (lCh + 2)/2 : 0);
  if (valOn) {
    char vbuf[32]; dtostrf(v, 1, digits, vbuf);
    GFX.setTextColor(segText); GFX.setTextSize(vSz);
    GFX.setCursor(cx - ((int)strlen(vbuf) * vCw)/2 + (0), vy + (0)); GFX.print(vbuf);
  }
  if (lblOn) {
    const char* lbl = "VS";
    GFX.setTextColor(labelColor); GFX.setTextSize(lSz);
    GFX.setCursor(cx - ((int)strlen(lbl) * lCw)/2 + (0), (valOn ? vy + vCh + 2 : cy - lCh/2) + (0)); GFX.print(lbl);
  }
}

// ---- hud-frame #43:  ----
void draw_hud_frame_37(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x29;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0xFF;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0x0A;
  uint16_t ladderColor= 0x0A;
  uint16_t ladderColorUp   = 0x0A;
  uint16_t ladderColorDown = 0x0A;
  uint16_t ladderLineColorUp   = 0x0A;
  uint16_t ladderLineColorDown = 0x0A;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = 0x0A;
  uint16_t hfAccent = 0x3F;
  uint16_t hfInner = 0x05;
  uint16_t hfFill = 0x00;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 10 ? 10 - yy : (yy > h-1-0 ? yy - (h-1-0) : 0);
      int ri = yy < 10 ? 10 - yy : (yy > h-1-0 ? yy - (h-1-0) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 10, x + 10, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 10, y + 0, x + 169, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 169, y + 0, x + 179, y + 10, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 179, y + 10, x + 179, y + 31, 1, hfLine);
  if (hfLine != C_TRANSPARENT) thickLine(x + 179, y + 31, x + 0, y + 31, 1, hfLine);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 31, x + 0, y + 10, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 10, y + 0, x + 24, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 169, y + 0, x + 155, y + 0, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 10, x + 179, y + 20, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 31, x + 179, y + 21, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 179, y + 31, x + 165, y + 31, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 31, x + 14, y + 31, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 31, x + 0, y + 21, 2, hfAccent);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 10, x + 0, y + 20, 2, hfAccent);
}

// ---- mode-indicator #44: HEARTBEAT.custom_mode ----
void draw_mode_indicator_38(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x00;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x3F;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x3F;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x72;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Flight Mode Indicator ---
  float modeVal = (mav.flight_mode < 0 ? NAN : (float)mav.flight_mode);
  const char* modeName = flightModeName(isnan(modeVal) ? -1 : (int)modeVal);
  GFX.fillRect(x, y, w, h, bgColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
  drawTxt(modeName, h*0.4f, cx, cy, 1, 1, txtColor);
}


// ============================================================
// End of generated code - AvionixForge
// ============================================================
