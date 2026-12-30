// ============================================================
// AvionixForge - Generated Instrument Cluster Code
// ------------------------------------------------------------
// Panel       : ST7789
// Effective   : 320 x 170 px
// Color depth : 16-bit RGB565
// Rotation    : 90 deg  (setRotation = 1)
// Instruments : 202
// Generated   : 2026-12-30
// ============================================================

// ------------------------------------------------------------
// Section 1 : Includes & driver setup
// ------------------------------------------------------------
// Suppress -Waddress-of-packed-member warnings from MAVLink library headers.
// These are harmless alignment warnings inside the library itself, not in this code.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Waddress-of-packed-member"
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include "hardware/clocks.h"  // for the clk_peri re-tie fix in setup()
#include <Fonts/TomThumb.h>  // compact font for small instruments
#include <Adafruit_NeoPixel.h>
#include <MAVLink.h>
#pragma GCC diagnostic pop
// ST7789 uses init(w,h) — begin() is protected in Adafruit_ST77xx.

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
#define SCREEN_W 320
#define SCREEN_H 170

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

Adafruit_ST7789 tft = Adafruit_ST7789(TFT_CS, TFT_DC, TFT_RST);

// ------------------------------------------------------------
// Off-screen framebuffer (double buffering)
// ------------------------------------------------------------
// All drawing goes into RAM, then one bulk transfer pushes the finished
// frame - or rather the parts of it that changed. This removes flicker entirely
// and means a primitive costs a memory write instead of an SPI transaction.
//   320 x 170 @ 16bpp = 106.3 KB of 264 KB SRAM
// Same canvas and same pixels as GFXcanvas16, but the operations the instruments
// live on (fills, lines, single pixels) write straight into memory.
typedef uint16_t Px;
class FastCanvas : public GFXcanvas16 {
 public:
  FastCanvas(uint16_t w, uint16_t h) : GFXcanvas16(w, h) {}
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
  uint32_t v = c * 0x10001u;
  for (; rows; rows--, p += SCREEN_W) {
    Px *q = p; int k = n;
    while (((uintptr_t)q & 3) && k) { *q++ = c; k--; }
    uint32_t *d = (uint32_t *)q;
    for (; k >= 16; k -= 16, d += 8) { d[0] = v; d[1] = v; d[2] = v; d[3] = v; d[4] = v; d[5] = v; d[6] = v; d[7] = v; }
    for (; k >= 2; k -= 2) *d++ = v;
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

#define C_BG      0x7CCE  // canvas background (#7e9a74)
// "Skip drawing" marker. Deliberately NOT the background colour, or anything
// set to the same colour as the background would silently not be drawn.
#define C_TRANSPARENT 0x0002  // reserved, never emitted as a real colour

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
const int TILES_X = (SCREEN_W + 15) / 16, TILES_Y = (SCREEN_H + 7) / 8, ROW_BYTES = 640;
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
void pushFrame(const uint16_t *buf) {
  static uint32_t shown[TILES_X * TILES_Y];
  static bool first = true;
  static int refresh = 0;
  tft.startWrite();
  for (int ty = 0; ty < TILES_Y; ty++) {
    int y = ty * 8, rows = min(8, SCREEN_H - y), from = -1;
    const uint8_t *band = (const uint8_t *)buf + y * ROW_BYTES;
    for (int tx = 0; tx <= TILES_X; tx++) {
      bool send = false;
      if (tx < TILES_X) {
        uint32_t &old = shown[ty * TILES_X + tx];
        uint32_t sum = tileSum(band + tx * 32, min(32, ROW_BYTES - tx * 32), rows);
        send = first || ty == refresh || sum != old;
        old = sum;
      }
      if (send) { if (from < 0) from = tx; continue; }
      if (from < 0) continue;
      int x = from * 16, n = min(tx * 16, SCREEN_W) - x;   // neighbouring tiles go out together
      tft.setAddrWindow(x, y, n, rows);
      for (int r = 0; r < rows; r++) {
        tft.writePixels((uint16_t *)buf + (y + r) * SCREEN_W + x, n);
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
  {MAVLINK_MSG_ID_GLOBAL_POSITION_INT, 200, 0, 0, 0},  // altitude above home
  {MAVLINK_MSG_ID_SCALED_IMU, 100, 0, 0, 0},  // side force for the slip ball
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
// [0] shape-line @ (8,2) 4x4
#define INST0_X 8
#define INST0_Y 2
#define INST0_W 4
#define INST0_H 4
// [1] shape-line @ (8,167) 4x4
#define INST1_X 8
#define INST1_Y 167
#define INST1_W 4
#define INST1_H 4
// [2] shape-line @ (32,2) 4x4
#define INST2_X 32
#define INST2_Y 2
#define INST2_W 4
#define INST2_H 4
// [3] shape-line @ (32,167) 4x4
#define INST3_X 32
#define INST3_Y 167
#define INST3_W 4
#define INST3_H 4
// [4] shape-line @ (56,2) 4x4
#define INST4_X 56
#define INST4_Y 2
#define INST4_W 4
#define INST4_H 4
// [5] shape-line @ (56,167) 4x4
#define INST5_X 56
#define INST5_Y 167
#define INST5_W 4
#define INST5_H 4
// [6] shape-line @ (80,2) 4x4
#define INST6_X 80
#define INST6_Y 2
#define INST6_W 4
#define INST6_H 4
// [7] shape-line @ (80,167) 4x4
#define INST7_X 80
#define INST7_Y 167
#define INST7_W 4
#define INST7_H 4
// [8] shape-line @ (104,2) 4x4
#define INST8_X 104
#define INST8_Y 2
#define INST8_W 4
#define INST8_H 4
// [9] shape-line @ (104,167) 4x4
#define INST9_X 104
#define INST9_Y 167
#define INST9_W 4
#define INST9_H 4
// [10] shape-line @ (128,2) 4x4
#define INST10_X 128
#define INST10_Y 2
#define INST10_W 4
#define INST10_H 4
// [11] shape-line @ (128,167) 4x4
#define INST11_X 128
#define INST11_Y 167
#define INST11_W 4
#define INST11_H 4
// [12] shape-line @ (152,2) 4x4
#define INST12_X 152
#define INST12_Y 2
#define INST12_W 4
#define INST12_H 4
// [13] shape-line @ (152,167) 4x4
#define INST13_X 152
#define INST13_Y 167
#define INST13_W 4
#define INST13_H 4
// [14] shape-line @ (176,2) 4x4
#define INST14_X 176
#define INST14_Y 2
#define INST14_W 4
#define INST14_H 4
// [15] shape-line @ (176,167) 4x4
#define INST15_X 176
#define INST15_Y 167
#define INST15_W 4
#define INST15_H 4
// [16] shape-line @ (200,2) 4x4
#define INST16_X 200
#define INST16_Y 2
#define INST16_W 4
#define INST16_H 4
// [17] shape-line @ (200,167) 4x4
#define INST17_X 200
#define INST17_Y 167
#define INST17_W 4
#define INST17_H 4
// [18] shape-line @ (224,2) 4x4
#define INST18_X 224
#define INST18_Y 2
#define INST18_W 4
#define INST18_H 4
// [19] shape-line @ (224,167) 4x4
#define INST19_X 224
#define INST19_Y 167
#define INST19_W 4
#define INST19_H 4
// [20] shape-line @ (248,2) 4x4
#define INST20_X 248
#define INST20_Y 2
#define INST20_W 4
#define INST20_H 4
// [21] shape-line @ (248,167) 4x4
#define INST21_X 248
#define INST21_Y 167
#define INST21_W 4
#define INST21_H 4
// [22] shape-line @ (272,2) 4x4
#define INST22_X 272
#define INST22_Y 2
#define INST22_W 4
#define INST22_H 4
// [23] shape-line @ (272,167) 4x4
#define INST23_X 272
#define INST23_Y 167
#define INST23_W 4
#define INST23_H 4
// [24] shape-line @ (296,2) 4x4
#define INST24_X 296
#define INST24_Y 2
#define INST24_W 4
#define INST24_H 4
// [25] shape-line @ (296,167) 4x4
#define INST25_X 296
#define INST25_Y 167
#define INST25_W 4
#define INST25_H 4
// [26] hud-frame @ (3,5) 314x161
#define INST26_X 3
#define INST26_Y 5
#define INST26_W 314
#define INST26_H 161
// [27] hud-frame @ (4,4) 312x160
#define INST27_X 4
#define INST27_Y 4
#define INST27_W 312
#define INST27_H 160
// [28] shape-rectangle @ (4,95) 312x69
#define INST28_X 4
#define INST28_Y 95
#define INST28_W 312
#define INST28_H 69
// [29] hud-frame @ (80,28) 162x125
#define INST29_X 80
#define INST29_Y 28
#define INST29_W 162
#define INST29_H 125
// [30] hud-frame @ (79,27) 162x123
#define INST30_X 79
#define INST30_Y 27
#define INST30_W 162
#define INST30_H 123
// [31] hud-frame @ (80,28) 160x121
#define INST31_X 80
#define INST31_Y 28
#define INST31_W 160
#define INST31_H 121
// [32] shape-rectangle @ (133,0) 54x9
#define INST32_X 133
#define INST32_Y 0
#define INST32_W 54
#define INST32_H 9
// [33] hud-frame @ (128,7) 64x10
#define INST33_X 128
#define INST33_Y 7
#define INST33_W 64
#define INST33_H 10
// [34] shape-circle @ (127,9) 7x7
#define INST34_X 127
#define INST34_Y 9
#define INST34_W 7
#define INST34_H 7
// [35] shape-circle @ (187,9) 7x7
#define INST35_X 187
#define INST35_Y 9
#define INST35_W 7
#define INST35_H 7
// [36] shape-rectangle @ (134,18) 4x5
#define INST36_X 134
#define INST36_Y 18
#define INST36_W 4
#define INST36_H 5
// [37] shape-rectangle @ (138,18) 4x5
#define INST37_X 138
#define INST37_Y 18
#define INST37_W 4
#define INST37_H 5
// [38] shape-rectangle @ (143,18) 4x5
#define INST38_X 143
#define INST38_Y 18
#define INST38_W 4
#define INST38_H 5
// [39] shape-rectangle @ (147,18) 4x5
#define INST39_X 147
#define INST39_Y 18
#define INST39_W 4
#define INST39_H 5
// [40] shape-rectangle @ (151,18) 4x5
#define INST40_X 151
#define INST40_Y 18
#define INST40_W 4
#define INST40_H 5
// [41] shape-rectangle @ (156,18) 4x5
#define INST41_X 156
#define INST41_Y 18
#define INST41_W 4
#define INST41_H 5
// [42] shape-rectangle @ (160,18) 4x5
#define INST42_X 160
#define INST42_Y 18
#define INST42_W 4
#define INST42_H 5
// [43] shape-rectangle @ (164,18) 4x5
#define INST43_X 164
#define INST43_Y 18
#define INST43_W 4
#define INST43_H 5
// [44] shape-rectangle @ (169,18) 4x5
#define INST44_X 169
#define INST44_Y 18
#define INST44_W 4
#define INST44_H 5
// [45] shape-rectangle @ (173,18) 4x5
#define INST45_X 173
#define INST45_Y 18
#define INST45_W 4
#define INST45_H 5
// [46] shape-rectangle @ (177,18) 4x5
#define INST46_X 177
#define INST46_Y 18
#define INST46_W 4
#define INST46_H 5
// [47] shape-rectangle @ (182,18) 4x5
#define INST47_X 182
#define INST47_Y 18
#define INST47_W 4
#define INST47_H 5
// [48] shape-circle @ (82,34) 53x53
#define INST48_X 82
#define INST48_Y 34
#define INST48_W 53
#define INST48_H 53
// [49] shape-circle @ (81,32) 53x53
#define INST49_X 81
#define INST49_Y 32
#define INST49_W 53
#define INST49_H 53
// [50] shape-circle @ (82,33) 51x51
#define INST50_X 82
#define INST50_Y 33
#define INST50_W 51
#define INST50_H 51
// [51] shape-circle @ (82,33) 51x51
#define INST51_X 82
#define INST51_Y 33
#define INST51_W 51
#define INST51_H 51
// [52] shape-circle @ (84,35) 49x49
#define INST52_X 84
#define INST52_Y 35
#define INST52_W 49
#define INST52_H 49
// [53] shape-circle @ (84,35) 47x47
#define INST53_X 84
#define INST53_Y 35
#define INST53_W 47
#define INST53_H 47
// [54] shape-circle @ (82,92) 53x53
#define INST54_X 82
#define INST54_Y 92
#define INST54_W 53
#define INST54_H 53
// [55] shape-circle @ (81,90) 53x53
#define INST55_X 81
#define INST55_Y 90
#define INST55_W 53
#define INST55_H 53
// [56] shape-circle @ (82,91) 51x51
#define INST56_X 82
#define INST56_Y 91
#define INST56_W 51
#define INST56_H 51
// [57] shape-circle @ (82,91) 51x51
#define INST57_X 82
#define INST57_Y 91
#define INST57_W 51
#define INST57_H 51
// [58] shape-circle @ (84,93) 49x49
#define INST58_X 84
#define INST58_Y 93
#define INST58_W 49
#define INST58_H 49
// [59] shape-circle @ (84,93) 47x47
#define INST59_X 84
#define INST59_Y 93
#define INST59_W 47
#define INST59_H 47
// [60] shape-circle @ (135,34) 53x53
#define INST60_X 135
#define INST60_Y 34
#define INST60_W 53
#define INST60_H 53
// [61] shape-circle @ (134,32) 53x53
#define INST61_X 134
#define INST61_Y 32
#define INST61_W 53
#define INST61_H 53
// [62] shape-circle @ (135,33) 51x51
#define INST62_X 135
#define INST62_Y 33
#define INST62_W 51
#define INST62_H 51
// [63] shape-circle @ (135,33) 51x51
#define INST63_X 135
#define INST63_Y 33
#define INST63_W 51
#define INST63_H 51
// [64] shape-circle @ (137,35) 49x49
#define INST64_X 137
#define INST64_Y 35
#define INST64_W 49
#define INST64_H 49
// [65] shape-circle @ (137,35) 47x47
#define INST65_X 137
#define INST65_Y 35
#define INST65_W 47
#define INST65_H 47
// [66] shape-circle @ (135,92) 53x53
#define INST66_X 135
#define INST66_Y 92
#define INST66_W 53
#define INST66_H 53
// [67] shape-circle @ (134,90) 53x53
#define INST67_X 134
#define INST67_Y 90
#define INST67_W 53
#define INST67_H 53
// [68] shape-circle @ (135,91) 51x51
#define INST68_X 135
#define INST68_Y 91
#define INST68_W 51
#define INST68_H 51
// [69] shape-circle @ (135,91) 51x51
#define INST69_X 135
#define INST69_Y 91
#define INST69_W 51
#define INST69_H 51
// [70] shape-circle @ (137,93) 49x49
#define INST70_X 137
#define INST70_Y 93
#define INST70_W 49
#define INST70_H 49
// [71] shape-circle @ (137,93) 47x47
#define INST71_X 137
#define INST71_Y 93
#define INST71_W 47
#define INST71_H 47
// [72] shape-circle @ (188,34) 53x53
#define INST72_X 188
#define INST72_Y 34
#define INST72_W 53
#define INST72_H 53
// [73] shape-circle @ (187,32) 53x53
#define INST73_X 187
#define INST73_Y 32
#define INST73_W 53
#define INST73_H 53
// [74] shape-circle @ (188,33) 51x51
#define INST74_X 188
#define INST74_Y 33
#define INST74_W 51
#define INST74_H 51
// [75] shape-circle @ (188,33) 51x51
#define INST75_X 188
#define INST75_Y 33
#define INST75_W 51
#define INST75_H 51
// [76] shape-circle @ (190,35) 49x49
#define INST76_X 190
#define INST76_Y 35
#define INST76_W 49
#define INST76_H 49
// [77] shape-circle @ (190,35) 47x47
#define INST77_X 190
#define INST77_Y 35
#define INST77_W 47
#define INST77_H 47
// [78] shape-circle @ (188,92) 53x53
#define INST78_X 188
#define INST78_Y 92
#define INST78_W 53
#define INST78_H 53
// [79] shape-circle @ (187,90) 53x53
#define INST79_X 187
#define INST79_Y 90
#define INST79_W 53
#define INST79_H 53
// [80] shape-circle @ (188,91) 51x51
#define INST80_X 188
#define INST80_Y 91
#define INST80_W 51
#define INST80_H 51
// [81] shape-circle @ (188,91) 51x51
#define INST81_X 188
#define INST81_Y 91
#define INST81_W 51
#define INST81_H 51
// [82] shape-circle @ (190,93) 49x49
#define INST82_X 190
#define INST82_Y 93
#define INST82_W 49
#define INST82_H 49
// [83] shape-circle @ (190,93) 47x47
#define INST83_X 190
#define INST83_Y 93
#define INST83_W 47
#define INST83_H 47
// [84] dial @ (82,33) 50x50
#define INST84_X 82
#define INST84_Y 33
#define INST84_W 50
#define INST84_H 50
// [85] static-text @ (84,72) 47x8
#define INST85_X 84
#define INST85_Y 72
#define INST85_W 47
#define INST85_H 8
// [86] dial @ (83,33) 50x50
#define INST86_X 83
#define INST86_Y 33
#define INST86_W 50
#define INST86_H 50
// [87] dial @ (82,33) 50x50
#define INST87_X 82
#define INST87_Y 33
#define INST87_W 50
#define INST87_H 50
// [88] artificial-horizon @ (135,33) 50x50
#define INST88_X 135
#define INST88_Y 33
#define INST88_W 50
#define INST88_H 50
// [89] vsi @ (187,32) 52x52
#define INST89_X 187
#define INST89_Y 32
#define INST89_W 52
#define INST89_H 52
// [90] static-text @ (219,55) 15x8
#define INST90_X 219
#define INST90_Y 55
#define INST90_W 15
#define INST90_H 8
// [91] altimeter-dial @ (82,91) 50x50
#define INST91_X 82
#define INST91_Y 91
#define INST91_W 50
#define INST91_H 50
// [92] shape-rectangle @ (141,106) 39x20
#define INST92_X 141
#define INST92_Y 106
#define INST92_W 39
#define INST92_H 20
// [93] heading-tape @ (142,107) 37x18
#define INST93_X 142
#define INST93_Y 107
#define INST93_W 37
#define INST93_H 18
// [94] shape-line @ (198,101) 4x4
#define INST94_X 198
#define INST94_Y 101
#define INST94_W 4
#define INST94_H 4
// [95] shape-line @ (205,97) 4x4
#define INST95_X 205
#define INST95_Y 97
#define INST95_W 4
#define INST95_H 4
// [96] shape-line @ (213,95) 4x6
#define INST96_X 213
#define INST96_Y 95
#define INST96_W 4
#define INST96_H 6
// [97] shape-line @ (220,97) 4x4
#define INST97_X 220
#define INST97_Y 97
#define INST97_W 4
#define INST97_H 4
// [98] shape-line @ (224,101) 4x4
#define INST98_X 224
#define INST98_Y 101
#define INST98_W 4
#define INST98_H 4
// [99] static-text @ (193,113) 8x8
#define INST99_X 193
#define INST99_Y 113
#define INST99_W 8
#define INST99_H 8
// [100] static-text @ (227,113) 8x8
#define INST100_X 227
#define INST100_Y 113
#define INST100_W 8
#define INST100_H 8
// [101] turn-coordinator @ (188,91) 50x50
#define INST101_X 188
#define INST101_Y 91
#define INST101_W 50
#define INST101_H 50
// [102] dial @ (189,91) 50x50
#define INST102_X 189
#define INST102_Y 91
#define INST102_W 50
#define INST102_H 50
// [103] dial @ (188,91) 50x50
#define INST103_X 188
#define INST103_Y 91
#define INST103_W 50
#define INST103_H 50
// [104] shape-circle @ (95,151) 11x11
#define INST104_X 95
#define INST104_Y 151
#define INST104_W 11
#define INST104_H 11
// [105] shape-circle @ (96,152) 9x9
#define INST105_X 96
#define INST105_Y 152
#define INST105_W 9
#define INST105_H 9
// [106] indicator @ (97,153) 7x7
#define INST106_X 97
#define INST106_Y 153
#define INST106_W 7
#define INST106_H 7
// [107] static-text @ (106,153) 20x8
#define INST107_X 106
#define INST107_Y 153
#define INST107_W 20
#define INST107_H 8
// [108] shape-circle @ (135,151) 11x11
#define INST108_X 135
#define INST108_Y 151
#define INST108_W 11
#define INST108_H 11
// [109] shape-circle @ (136,152) 9x9
#define INST109_X 136
#define INST109_Y 152
#define INST109_W 9
#define INST109_H 9
// [110] indicator @ (137,153) 7x7
#define INST110_X 137
#define INST110_Y 153
#define INST110_W 7
#define INST110_H 7
// [111] static-text @ (146,153) 20x8
#define INST111_X 146
#define INST111_Y 153
#define INST111_W 20
#define INST111_H 8
// [112] shape-circle @ (175,151) 11x11
#define INST112_X 175
#define INST112_Y 151
#define INST112_W 11
#define INST112_H 11
// [113] shape-circle @ (176,152) 9x9
#define INST113_X 176
#define INST113_Y 152
#define INST113_W 9
#define INST113_H 9
// [114] indicator @ (177,153) 7x7
#define INST114_X 177
#define INST114_Y 153
#define INST114_W 7
#define INST114_H 7
// [115] static-text @ (186,153) 20x8
#define INST115_X 186
#define INST115_Y 153
#define INST115_W 20
#define INST115_H 8
// [116] shape-circle @ (215,151) 11x11
#define INST116_X 215
#define INST116_Y 151
#define INST116_W 11
#define INST116_H 11
// [117] shape-circle @ (216,152) 9x9
#define INST117_X 216
#define INST117_Y 152
#define INST117_W 9
#define INST117_H 9
// [118] indicator @ (217,153) 7x7
#define INST118_X 217
#define INST118_Y 153
#define INST118_W 7
#define INST118_H 7
// [119] static-text @ (226,153) 20x8
#define INST119_X 226
#define INST119_Y 153
#define INST119_W 20
#define INST119_H 8
// [120] shape-circle @ (251,24) 45x45
#define INST120_X 251
#define INST120_Y 24
#define INST120_W 45
#define INST120_H 45
// [121] shape-circle @ (250,22) 45x45
#define INST121_X 250
#define INST121_Y 22
#define INST121_W 45
#define INST121_H 45
// [122] shape-circle @ (251,23) 43x43
#define INST122_X 251
#define INST122_Y 23
#define INST122_W 43
#define INST122_H 43
// [123] shape-circle @ (250,22) 45x45
#define INST123_X 250
#define INST123_Y 22
#define INST123_W 45
#define INST123_H 45
// [124] shape-circle @ (252,24) 43x43
#define INST124_X 252
#define INST124_Y 24
#define INST124_W 43
#define INST124_H 43
// [125] shape-circle @ (252,24) 41x41
#define INST125_X 252
#define INST125_Y 24
#define INST125_W 41
#define INST125_H 41
// [126] dial @ (250,22) 44x44
#define INST126_X 250
#define INST126_Y 22
#define INST126_W 44
#define INST126_H 44
// [127] static-text @ (252,56) 41x8
#define INST127_X 252
#define INST127_Y 56
#define INST127_W 41
#define INST127_H 8
// [128] dial @ (251,22) 44x44
#define INST128_X 251
#define INST128_Y 22
#define INST128_W 44
#define INST128_H 44
// [129] dial @ (250,22) 44x44
#define INST129_X 250
#define INST129_Y 22
#define INST129_W 44
#define INST129_H 44
// [130] shape-circle @ (282,66) 33x33
#define INST130_X 282
#define INST130_Y 66
#define INST130_W 33
#define INST130_H 33
// [131] shape-circle @ (281,64) 33x33
#define INST131_X 281
#define INST131_Y 64
#define INST131_W 33
#define INST131_H 33
// [132] shape-circle @ (282,65) 31x31
#define INST132_X 282
#define INST132_Y 65
#define INST132_W 31
#define INST132_H 31
// [133] shape-circle @ (281,64) 33x33
#define INST133_X 281
#define INST133_Y 64
#define INST133_W 33
#define INST133_H 33
// [134] shape-circle @ (283,66) 31x31
#define INST134_X 283
#define INST134_Y 66
#define INST134_W 31
#define INST134_H 31
// [135] shape-circle @ (283,66) 29x29
#define INST135_X 283
#define INST135_Y 66
#define INST135_W 29
#define INST135_H 29
// [136] shape-circle @ (281,64) 33x33
#define INST136_X 281
#define INST136_Y 64
#define INST136_W 33
#define INST136_H 33
// [137] dial @ (281,64) 32x32
#define INST137_X 281
#define INST137_Y 64
#define INST137_W 32
#define INST137_H 32
// [138] static-text @ (283,87) 29x8
#define INST138_X 283
#define INST138_Y 87
#define INST138_W 29
#define INST138_H 8
// [139] dial @ (281,64) 32x32
#define INST139_X 281
#define INST139_Y 64
#define INST139_W 32
#define INST139_H 32
// [140] shape-circle @ (244,82) 33x33
#define INST140_X 244
#define INST140_Y 82
#define INST140_W 33
#define INST140_H 33
// [141] shape-circle @ (243,80) 33x33
#define INST141_X 243
#define INST141_Y 80
#define INST141_W 33
#define INST141_H 33
// [142] shape-circle @ (244,81) 31x31
#define INST142_X 244
#define INST142_Y 81
#define INST142_W 31
#define INST142_H 31
// [143] shape-circle @ (243,80) 33x33
#define INST143_X 243
#define INST143_Y 80
#define INST143_W 33
#define INST143_H 33
// [144] shape-circle @ (245,82) 31x31
#define INST144_X 245
#define INST144_Y 82
#define INST144_W 31
#define INST144_H 31
// [145] shape-circle @ (245,82) 29x29
#define INST145_X 245
#define INST145_Y 82
#define INST145_W 29
#define INST145_H 29
// [146] shape-circle @ (243,80) 33x33
#define INST146_X 243
#define INST146_Y 80
#define INST146_W 33
#define INST146_H 33
// [147] dial @ (243,80) 32x32
#define INST147_X 243
#define INST147_Y 80
#define INST147_W 32
#define INST147_H 32
// [148] static-text @ (245,103) 29x8
#define INST148_X 245
#define INST148_Y 103
#define INST148_W 29
#define INST148_H 8
// [149] dial @ (243,80) 32x32
#define INST149_X 243
#define INST149_Y 80
#define INST149_W 32
#define INST149_H 32
// [150] shape-circle @ (279,104) 33x33
#define INST150_X 279
#define INST150_Y 104
#define INST150_W 33
#define INST150_H 33
// [151] shape-circle @ (278,102) 33x33
#define INST151_X 278
#define INST151_Y 102
#define INST151_W 33
#define INST151_H 33
// [152] shape-circle @ (279,103) 31x31
#define INST152_X 279
#define INST152_Y 103
#define INST152_W 31
#define INST152_H 31
// [153] shape-circle @ (278,102) 33x33
#define INST153_X 278
#define INST153_Y 102
#define INST153_W 33
#define INST153_H 33
// [154] shape-circle @ (280,104) 31x31
#define INST154_X 280
#define INST154_Y 104
#define INST154_W 31
#define INST154_H 31
// [155] shape-circle @ (280,104) 29x29
#define INST155_X 280
#define INST155_Y 104
#define INST155_W 29
#define INST155_H 29
// [156] shape-circle @ (278,102) 33x33
#define INST156_X 278
#define INST156_Y 102
#define INST156_W 33
#define INST156_H 33
// [157] dial @ (278,102) 32x32
#define INST157_X 278
#define INST157_Y 102
#define INST157_W 32
#define INST157_H 32
// [158] static-text @ (280,125) 29x8
#define INST158_X 280
#define INST158_Y 125
#define INST158_W 29
#define INST158_H 8
// [159] dial @ (278,102) 32x32
#define INST159_X 278
#define INST159_Y 102
#define INST159_W 32
#define INST159_H 32
// [160] shape-rectangle @ (247,133) 58x18
#define INST160_X 247
#define INST160_Y 133
#define INST160_W 58
#define INST160_H 18
// [161] static-text @ (247,135) 58x8
#define INST161_X 247
#define INST161_Y 135
#define INST161_W 58
#define INST161_H 8
// [162] indicator @ (250,143) 4x6
#define INST162_X 250
#define INST162_Y 143
#define INST162_W 4
#define INST162_H 6
// [163] indicator @ (255,143) 4x6
#define INST163_X 255
#define INST163_Y 143
#define INST163_W 4
#define INST163_H 6
// [164] indicator @ (261,143) 4x6
#define INST164_X 261
#define INST164_Y 143
#define INST164_W 4
#define INST164_H 6
// [165] indicator @ (266,143) 4x6
#define INST165_X 266
#define INST165_Y 143
#define INST165_W 4
#define INST165_H 6
// [166] indicator @ (271,143) 4x6
#define INST166_X 271
#define INST166_Y 143
#define INST166_W 4
#define INST166_H 6
// [167] indicator @ (276,143) 4x6
#define INST167_X 276
#define INST167_Y 143
#define INST167_W 4
#define INST167_H 6
// [168] indicator @ (282,143) 4x6
#define INST168_X 282
#define INST168_Y 143
#define INST168_W 4
#define INST168_H 6
// [169] indicator @ (287,143) 4x6
#define INST169_X 287
#define INST169_Y 143
#define INST169_W 4
#define INST169_H 6
// [170] indicator @ (292,143) 4x6
#define INST170_X 292
#define INST170_Y 143
#define INST170_W 4
#define INST170_H 6
// [171] indicator @ (298,143) 4x6
#define INST171_X 298
#define INST171_Y 143
#define INST171_W 4
#define INST171_H 6
// [172] shape-rectangle @ (36,26) 4x18
#define INST172_X 36
#define INST172_Y 26
#define INST172_W 4
#define INST172_H 18
// [173] shape-circle @ (33,21) 11x11
#define INST173_X 33
#define INST173_Y 21
#define INST173_W 11
#define INST173_H 11
// [174] static-text @ (28,23) 20x8
#define INST174_X 28
#define INST174_Y 23
#define INST174_W 20
#define INST174_H 8
// [175] shape-rectangle @ (31,42) 14x9
#define INST175_X 31
#define INST175_Y 42
#define INST175_W 14
#define INST175_H 9
// [176] shape-rectangle @ (44,48) 30x12
#define INST176_X 44
#define INST176_Y 48
#define INST176_W 30
#define INST176_H 12
// [177] static-text @ (44,49) 30x8
#define INST177_X 44
#define INST177_Y 49
#define INST177_W 30
#define INST177_H 8
// [178] shape-rectangle @ (19,68) 50x11
#define INST178_X 19
#define INST178_Y 68
#define INST178_W 50
#define INST178_H 11
// [179] mode-indicator @ (20,69) 48x9
#define INST179_X 20
#define INST179_Y 69
#define INST179_W 48
#define INST179_H 9
// [180] static-text @ (20,80) 48x8
#define INST180_X 20
#define INST180_Y 80
#define INST180_W 48
#define INST180_H 8
// [181] shape-circle @ (14,95) 35x35
#define INST181_X 14
#define INST181_Y 95
#define INST181_W 35
#define INST181_H 35
// [182] shape-circle @ (13,93) 35x35
#define INST182_X 13
#define INST182_Y 93
#define INST182_W 35
#define INST182_H 35
// [183] shape-circle @ (14,94) 33x33
#define INST183_X 14
#define INST183_Y 94
#define INST183_W 33
#define INST183_H 33
// [184] shape-circle @ (13,93) 35x35
#define INST184_X 13
#define INST184_Y 93
#define INST184_W 35
#define INST184_H 35
// [185] shape-circle @ (15,95) 33x33
#define INST185_X 15
#define INST185_Y 95
#define INST185_W 33
#define INST185_H 33
// [186] shape-circle @ (15,95) 31x31
#define INST186_X 15
#define INST186_Y 95
#define INST186_W 31
#define INST186_H 31
// [187] dial @ (13,93) 34x34
#define INST187_X 13
#define INST187_Y 93
#define INST187_W 34
#define INST187_H 34
// [188] static-text @ (15,118) 31x8
#define INST188_X 15
#define INST188_Y 118
#define INST188_W 31
#define INST188_H 8
// [189] dial @ (13,93) 34x34
#define INST189_X 13
#define INST189_Y 93
#define INST189_W 34
#define INST189_H 34
// [190] shape-circle @ (48,103) 31x31
#define INST190_X 48
#define INST190_Y 103
#define INST190_W 31
#define INST190_H 31
// [191] shape-circle @ (47,101) 31x31
#define INST191_X 47
#define INST191_Y 101
#define INST191_W 31
#define INST191_H 31
// [192] shape-circle @ (48,102) 29x29
#define INST192_X 48
#define INST192_Y 102
#define INST192_W 29
#define INST192_H 29
// [193] shape-circle @ (47,101) 31x31
#define INST193_X 47
#define INST193_Y 101
#define INST193_W 31
#define INST193_H 31
// [194] shape-circle @ (49,103) 29x29
#define INST194_X 49
#define INST194_Y 103
#define INST194_W 29
#define INST194_H 29
// [195] shape-circle @ (49,103) 27x27
#define INST195_X 49
#define INST195_Y 103
#define INST195_W 27
#define INST195_H 27
// [196] dial @ (47,101) 30x30
#define INST196_X 47
#define INST196_Y 101
#define INST196_W 30
#define INST196_H 30
// [197] static-text @ (49,123) 27x8
#define INST197_X 49
#define INST197_Y 123
#define INST197_W 27
#define INST197_H 8
// [198] dial @ (47,101) 30x30
#define INST198_X 47
#define INST198_Y 101
#define INST198_W 30
#define INST198_H 30
// [199] shape-rectangle @ (18,133) 42x14
#define INST199_X 18
#define INST199_Y 133
#define INST199_W 42
#define INST199_H 14
// [200] static-text @ (18,134) 42x8
#define INST200_X 18
#define INST200_Y 134
#define INST200_W 42
#define INST200_H 8
// [201] static-text @ (18,140) 42x8
#define INST201_X 18
#define INST201_Y 140
#define INST201_W 42
#define INST201_H 8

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
  tft.init(170, 320);  // NATIVE panel resolution, not SCREEN_W/H (those are post-rotation)
  tft.setSPISpeed(spiClock());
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
  draw_shape_line_12(INST12_X, INST12_Y, INST12_W, INST12_H);
  draw_shape_line_13(INST13_X, INST13_Y, INST13_W, INST13_H);
  draw_shape_line_14(INST14_X, INST14_Y, INST14_W, INST14_H);
  draw_shape_line_15(INST15_X, INST15_Y, INST15_W, INST15_H);
  draw_shape_line_16(INST16_X, INST16_Y, INST16_W, INST16_H);
  draw_shape_line_17(INST17_X, INST17_Y, INST17_W, INST17_H);
  draw_shape_line_18(INST18_X, INST18_Y, INST18_W, INST18_H);
  draw_shape_line_19(INST19_X, INST19_Y, INST19_W, INST19_H);
  draw_shape_line_20(INST20_X, INST20_Y, INST20_W, INST20_H);
  draw_shape_line_21(INST21_X, INST21_Y, INST21_W, INST21_H);
  draw_shape_line_22(INST22_X, INST22_Y, INST22_W, INST22_H);
  draw_shape_line_23(INST23_X, INST23_Y, INST23_W, INST23_H);
  draw_shape_line_24(INST24_X, INST24_Y, INST24_W, INST24_H);
  draw_shape_line_25(INST25_X, INST25_Y, INST25_W, INST25_H);
  draw_hud_frame_26(INST26_X, INST26_Y, INST26_W, INST26_H);
  draw_hud_frame_27(INST27_X, INST27_Y, INST27_W, INST27_H);
  draw_shape_rectangle_28(INST28_X, INST28_Y, INST28_W, INST28_H);
  draw_hud_frame_29(INST29_X, INST29_Y, INST29_W, INST29_H);
  draw_hud_frame_30(INST30_X, INST30_Y, INST30_W, INST30_H);
  draw_hud_frame_31(INST31_X, INST31_Y, INST31_W, INST31_H);
  draw_shape_rectangle_32(INST32_X, INST32_Y, INST32_W, INST32_H);
  draw_hud_frame_33(INST33_X, INST33_Y, INST33_W, INST33_H);
  draw_shape_circle_34(INST34_X, INST34_Y, INST34_W, INST34_H);
  draw_shape_circle_35(INST35_X, INST35_Y, INST35_W, INST35_H);
  draw_shape_rectangle_36(INST36_X, INST36_Y, INST36_W, INST36_H);
  draw_shape_rectangle_37(INST37_X, INST37_Y, INST37_W, INST37_H);
  draw_shape_rectangle_38(INST38_X, INST38_Y, INST38_W, INST38_H);
  draw_shape_rectangle_39(INST39_X, INST39_Y, INST39_W, INST39_H);
  draw_shape_rectangle_40(INST40_X, INST40_Y, INST40_W, INST40_H);
  draw_shape_rectangle_41(INST41_X, INST41_Y, INST41_W, INST41_H);
  draw_shape_rectangle_42(INST42_X, INST42_Y, INST42_W, INST42_H);
  draw_shape_rectangle_43(INST43_X, INST43_Y, INST43_W, INST43_H);
  draw_shape_rectangle_44(INST44_X, INST44_Y, INST44_W, INST44_H);
  draw_shape_rectangle_45(INST45_X, INST45_Y, INST45_W, INST45_H);
  draw_shape_rectangle_46(INST46_X, INST46_Y, INST46_W, INST46_H);
  draw_shape_rectangle_47(INST47_X, INST47_Y, INST47_W, INST47_H);
  draw_shape_circle_48(INST48_X, INST48_Y, INST48_W, INST48_H);
  draw_shape_circle_49(INST49_X, INST49_Y, INST49_W, INST49_H);
  draw_shape_circle_50(INST50_X, INST50_Y, INST50_W, INST50_H);
  draw_shape_circle_51(INST51_X, INST51_Y, INST51_W, INST51_H);
  draw_shape_circle_52(INST52_X, INST52_Y, INST52_W, INST52_H);
  draw_shape_circle_53(INST53_X, INST53_Y, INST53_W, INST53_H);
  draw_shape_circle_54(INST54_X, INST54_Y, INST54_W, INST54_H);
  draw_shape_circle_55(INST55_X, INST55_Y, INST55_W, INST55_H);
  draw_shape_circle_56(INST56_X, INST56_Y, INST56_W, INST56_H);
  draw_shape_circle_57(INST57_X, INST57_Y, INST57_W, INST57_H);
  draw_shape_circle_58(INST58_X, INST58_Y, INST58_W, INST58_H);
  draw_shape_circle_59(INST59_X, INST59_Y, INST59_W, INST59_H);
  draw_shape_circle_60(INST60_X, INST60_Y, INST60_W, INST60_H);
  draw_shape_circle_61(INST61_X, INST61_Y, INST61_W, INST61_H);
  draw_shape_circle_62(INST62_X, INST62_Y, INST62_W, INST62_H);
  draw_shape_circle_63(INST63_X, INST63_Y, INST63_W, INST63_H);
  draw_shape_circle_64(INST64_X, INST64_Y, INST64_W, INST64_H);
  draw_shape_circle_65(INST65_X, INST65_Y, INST65_W, INST65_H);
  draw_shape_circle_66(INST66_X, INST66_Y, INST66_W, INST66_H);
  draw_shape_circle_67(INST67_X, INST67_Y, INST67_W, INST67_H);
  draw_shape_circle_68(INST68_X, INST68_Y, INST68_W, INST68_H);
  draw_shape_circle_69(INST69_X, INST69_Y, INST69_W, INST69_H);
  draw_shape_circle_70(INST70_X, INST70_Y, INST70_W, INST70_H);
  draw_shape_circle_71(INST71_X, INST71_Y, INST71_W, INST71_H);
  draw_shape_circle_72(INST72_X, INST72_Y, INST72_W, INST72_H);
  draw_shape_circle_73(INST73_X, INST73_Y, INST73_W, INST73_H);
  draw_shape_circle_74(INST74_X, INST74_Y, INST74_W, INST74_H);
  draw_shape_circle_75(INST75_X, INST75_Y, INST75_W, INST75_H);
  draw_shape_circle_76(INST76_X, INST76_Y, INST76_W, INST76_H);
  draw_shape_circle_77(INST77_X, INST77_Y, INST77_W, INST77_H);
  draw_shape_circle_78(INST78_X, INST78_Y, INST78_W, INST78_H);
  draw_shape_circle_79(INST79_X, INST79_Y, INST79_W, INST79_H);
  draw_shape_circle_80(INST80_X, INST80_Y, INST80_W, INST80_H);
  draw_shape_circle_81(INST81_X, INST81_Y, INST81_W, INST81_H);
  draw_shape_circle_82(INST82_X, INST82_Y, INST82_W, INST82_H);
  draw_shape_circle_83(INST83_X, INST83_Y, INST83_W, INST83_H);
  draw_dial_84(INST84_X, INST84_Y, INST84_W, INST84_H);
  draw_static_text_85(INST85_X, INST85_Y, INST85_W, INST85_H);
  draw_dial_86(INST86_X, INST86_Y, INST86_W, INST86_H);
  draw_dial_87(INST87_X, INST87_Y, INST87_W, INST87_H);
  draw_artificial_horizon_88(INST88_X, INST88_Y, INST88_W, INST88_H);
  draw_vsi_89(INST89_X, INST89_Y, INST89_W, INST89_H);
  draw_static_text_90(INST90_X, INST90_Y, INST90_W, INST90_H);
  draw_altimeter_dial_91(INST91_X, INST91_Y, INST91_W, INST91_H);
  draw_shape_rectangle_92(INST92_X, INST92_Y, INST92_W, INST92_H);
  draw_heading_tape_93(INST93_X, INST93_Y, INST93_W, INST93_H);
  draw_shape_line_94(INST94_X, INST94_Y, INST94_W, INST94_H);
  draw_shape_line_95(INST95_X, INST95_Y, INST95_W, INST95_H);
  draw_shape_line_96(INST96_X, INST96_Y, INST96_W, INST96_H);
  draw_shape_line_97(INST97_X, INST97_Y, INST97_W, INST97_H);
  draw_shape_line_98(INST98_X, INST98_Y, INST98_W, INST98_H);
  draw_static_text_99(INST99_X, INST99_Y, INST99_W, INST99_H);
  draw_static_text_100(INST100_X, INST100_Y, INST100_W, INST100_H);
  draw_turn_coordinator_101(INST101_X, INST101_Y, INST101_W, INST101_H);
  draw_dial_102(INST102_X, INST102_Y, INST102_W, INST102_H);
  draw_dial_103(INST103_X, INST103_Y, INST103_W, INST103_H);
  draw_shape_circle_104(INST104_X, INST104_Y, INST104_W, INST104_H);
  draw_shape_circle_105(INST105_X, INST105_Y, INST105_W, INST105_H);
  draw_indicator_106(INST106_X, INST106_Y, INST106_W, INST106_H);
  draw_static_text_107(INST107_X, INST107_Y, INST107_W, INST107_H);
  draw_shape_circle_108(INST108_X, INST108_Y, INST108_W, INST108_H);
  draw_shape_circle_109(INST109_X, INST109_Y, INST109_W, INST109_H);
  draw_indicator_110(INST110_X, INST110_Y, INST110_W, INST110_H);
  draw_static_text_111(INST111_X, INST111_Y, INST111_W, INST111_H);
  draw_shape_circle_112(INST112_X, INST112_Y, INST112_W, INST112_H);
  draw_shape_circle_113(INST113_X, INST113_Y, INST113_W, INST113_H);
  draw_indicator_114(INST114_X, INST114_Y, INST114_W, INST114_H);
  draw_static_text_115(INST115_X, INST115_Y, INST115_W, INST115_H);
  draw_shape_circle_116(INST116_X, INST116_Y, INST116_W, INST116_H);
  draw_shape_circle_117(INST117_X, INST117_Y, INST117_W, INST117_H);
  draw_indicator_118(INST118_X, INST118_Y, INST118_W, INST118_H);
  draw_static_text_119(INST119_X, INST119_Y, INST119_W, INST119_H);
  draw_shape_circle_120(INST120_X, INST120_Y, INST120_W, INST120_H);
  draw_shape_circle_121(INST121_X, INST121_Y, INST121_W, INST121_H);
  draw_shape_circle_122(INST122_X, INST122_Y, INST122_W, INST122_H);
  draw_shape_circle_123(INST123_X, INST123_Y, INST123_W, INST123_H);
  draw_shape_circle_124(INST124_X, INST124_Y, INST124_W, INST124_H);
  draw_shape_circle_125(INST125_X, INST125_Y, INST125_W, INST125_H);
  draw_dial_126(INST126_X, INST126_Y, INST126_W, INST126_H);
  draw_static_text_127(INST127_X, INST127_Y, INST127_W, INST127_H);
  draw_dial_128(INST128_X, INST128_Y, INST128_W, INST128_H);
  draw_dial_129(INST129_X, INST129_Y, INST129_W, INST129_H);
  draw_shape_circle_130(INST130_X, INST130_Y, INST130_W, INST130_H);
  draw_shape_circle_131(INST131_X, INST131_Y, INST131_W, INST131_H);
  draw_shape_circle_132(INST132_X, INST132_Y, INST132_W, INST132_H);
  draw_shape_circle_133(INST133_X, INST133_Y, INST133_W, INST133_H);
  draw_shape_circle_134(INST134_X, INST134_Y, INST134_W, INST134_H);
  draw_shape_circle_135(INST135_X, INST135_Y, INST135_W, INST135_H);
  draw_shape_circle_136(INST136_X, INST136_Y, INST136_W, INST136_H);
  draw_dial_137(INST137_X, INST137_Y, INST137_W, INST137_H);
  draw_static_text_138(INST138_X, INST138_Y, INST138_W, INST138_H);
  draw_dial_139(INST139_X, INST139_Y, INST139_W, INST139_H);
  draw_shape_circle_140(INST140_X, INST140_Y, INST140_W, INST140_H);
  draw_shape_circle_141(INST141_X, INST141_Y, INST141_W, INST141_H);
  draw_shape_circle_142(INST142_X, INST142_Y, INST142_W, INST142_H);
  draw_shape_circle_143(INST143_X, INST143_Y, INST143_W, INST143_H);
  draw_shape_circle_144(INST144_X, INST144_Y, INST144_W, INST144_H);
  draw_shape_circle_145(INST145_X, INST145_Y, INST145_W, INST145_H);
  draw_shape_circle_146(INST146_X, INST146_Y, INST146_W, INST146_H);
  draw_dial_147(INST147_X, INST147_Y, INST147_W, INST147_H);
  draw_static_text_148(INST148_X, INST148_Y, INST148_W, INST148_H);
  draw_dial_149(INST149_X, INST149_Y, INST149_W, INST149_H);
  draw_shape_circle_150(INST150_X, INST150_Y, INST150_W, INST150_H);
  draw_shape_circle_151(INST151_X, INST151_Y, INST151_W, INST151_H);
  draw_shape_circle_152(INST152_X, INST152_Y, INST152_W, INST152_H);
  draw_shape_circle_153(INST153_X, INST153_Y, INST153_W, INST153_H);
  draw_shape_circle_154(INST154_X, INST154_Y, INST154_W, INST154_H);
  draw_shape_circle_155(INST155_X, INST155_Y, INST155_W, INST155_H);
  draw_shape_circle_156(INST156_X, INST156_Y, INST156_W, INST156_H);
  draw_dial_157(INST157_X, INST157_Y, INST157_W, INST157_H);
  draw_static_text_158(INST158_X, INST158_Y, INST158_W, INST158_H);
  draw_dial_159(INST159_X, INST159_Y, INST159_W, INST159_H);
  draw_shape_rectangle_160(INST160_X, INST160_Y, INST160_W, INST160_H);
  draw_static_text_161(INST161_X, INST161_Y, INST161_W, INST161_H);
  draw_indicator_162(INST162_X, INST162_Y, INST162_W, INST162_H);
  draw_indicator_163(INST163_X, INST163_Y, INST163_W, INST163_H);
  draw_indicator_164(INST164_X, INST164_Y, INST164_W, INST164_H);
  draw_indicator_165(INST165_X, INST165_Y, INST165_W, INST165_H);
  draw_indicator_166(INST166_X, INST166_Y, INST166_W, INST166_H);
  draw_indicator_167(INST167_X, INST167_Y, INST167_W, INST167_H);
  draw_indicator_168(INST168_X, INST168_Y, INST168_W, INST168_H);
  draw_indicator_169(INST169_X, INST169_Y, INST169_W, INST169_H);
  draw_indicator_170(INST170_X, INST170_Y, INST170_W, INST170_H);
  draw_indicator_171(INST171_X, INST171_Y, INST171_W, INST171_H);
  draw_shape_rectangle_172(INST172_X, INST172_Y, INST172_W, INST172_H);
  draw_shape_circle_173(INST173_X, INST173_Y, INST173_W, INST173_H);
  draw_static_text_174(INST174_X, INST174_Y, INST174_W, INST174_H);
  draw_shape_rectangle_175(INST175_X, INST175_Y, INST175_W, INST175_H);
  draw_shape_rectangle_176(INST176_X, INST176_Y, INST176_W, INST176_H);
  draw_static_text_177(INST177_X, INST177_Y, INST177_W, INST177_H);
  draw_shape_rectangle_178(INST178_X, INST178_Y, INST178_W, INST178_H);
  draw_mode_indicator_179(INST179_X, INST179_Y, INST179_W, INST179_H);
  draw_static_text_180(INST180_X, INST180_Y, INST180_W, INST180_H);
  draw_shape_circle_181(INST181_X, INST181_Y, INST181_W, INST181_H);
  draw_shape_circle_182(INST182_X, INST182_Y, INST182_W, INST182_H);
  draw_shape_circle_183(INST183_X, INST183_Y, INST183_W, INST183_H);
  draw_shape_circle_184(INST184_X, INST184_Y, INST184_W, INST184_H);
  draw_shape_circle_185(INST185_X, INST185_Y, INST185_W, INST185_H);
  draw_shape_circle_186(INST186_X, INST186_Y, INST186_W, INST186_H);
  draw_dial_187(INST187_X, INST187_Y, INST187_W, INST187_H);
  draw_static_text_188(INST188_X, INST188_Y, INST188_W, INST188_H);
  draw_dial_189(INST189_X, INST189_Y, INST189_W, INST189_H);
  draw_shape_circle_190(INST190_X, INST190_Y, INST190_W, INST190_H);
  draw_shape_circle_191(INST191_X, INST191_Y, INST191_W, INST191_H);
  draw_shape_circle_192(INST192_X, INST192_Y, INST192_W, INST192_H);
  draw_shape_circle_193(INST193_X, INST193_Y, INST193_W, INST193_H);
  draw_shape_circle_194(INST194_X, INST194_Y, INST194_W, INST194_H);
  draw_shape_circle_195(INST195_X, INST195_Y, INST195_W, INST195_H);
  draw_dial_196(INST196_X, INST196_Y, INST196_W, INST196_H);
  draw_static_text_197(INST197_X, INST197_Y, INST197_W, INST197_H);
  draw_dial_198(INST198_X, INST198_Y, INST198_W, INST198_H);
  draw_shape_rectangle_199(INST199_X, INST199_Y, INST199_W, INST199_H);
  draw_static_text_200(INST200_X, INST200_Y, INST200_W, INST200_H);
  draw_static_text_201(INST201_X, INST201_Y, INST201_W, INST201_H);
  if (showNoData()) drawTxt("NO DATA", 16, 320/2, 170/2, 1, 1, 0xFFFF, 0xC000, 8, 4);
  pushFrame(fb.getBuffer());
}

// ============================================================
// Section 9 : Per-instrument draw functions
// ============================================================
// ---- shape-line #2089:  ----
void draw_shape_line_0(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2090:  ----
void draw_shape_line_1(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2091:  ----
void draw_shape_line_2(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2092:  ----
void draw_shape_line_3(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2093:  ----
void draw_shape_line_4(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2094:  ----
void draw_shape_line_5(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2095:  ----
void draw_shape_line_6(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2096:  ----
void draw_shape_line_7(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2097:  ----
void draw_shape_line_8(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2098:  ----
void draw_shape_line_9(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2099:  ----
void draw_shape_line_10(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2100:  ----
void draw_shape_line_11(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2101:  ----
void draw_shape_line_12(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2102:  ----
void draw_shape_line_13(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2103:  ----
void draw_shape_line_14(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2104:  ----
void draw_shape_line_15(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2105:  ----
void draw_shape_line_16(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2106:  ----
void draw_shape_line_17(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2107:  ----
void draw_shape_line_18(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2108:  ----
void draw_shape_line_19(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2109:  ----
void draw_shape_line_20(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2110:  ----
void draw_shape_line_21(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2111:  ----
void draw_shape_line_22(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2112:  ----
void draw_shape_line_23(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2113:  ----
void draw_shape_line_24(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #2114:  ----
void draw_shape_line_25(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x4AE8;
  uint16_t ladderColor= 0x4AE8;
  uint16_t ladderColorUp   = 0x4AE8;
  uint16_t ladderColorDown = 0x4AE8;
  uint16_t ladderLineColorUp   = 0x4AE8;
  uint16_t ladderLineColorDown = 0x4AE8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x4AE8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- hud-frame #2115:  ----
void draw_hud_frame_26(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xFCE7;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x3A26;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 34 ? 34 - yy : (yy > h-1-34 ? yy - (h-1-34) : 0);
      int ri = yy < 34 ? 34 - yy : (yy > h-1-34 ? yy - (h-1-34) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 34, x + 34, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 34, y + 0, x + 279, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 279, y + 0, x + 313, y + 34, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 313, y + 34, x + 313, y + 126, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 313, y + 126, x + 279, y + 160, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 279, y + 160, x + 34, y + 160, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 34, y + 160, x + 0, y + 126, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 126, x + 0, y + 34, 1, hfLine);
}

// ---- hud-frame #2116:  ----
void draw_hud_frame_27(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xFCE7;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x2104;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 34 ? 34 - yy : (yy > h-1-34 ? yy - (h-1-34) : 0);
      int ri = yy < 34 ? 34 - yy : (yy > h-1-34 ? yy - (h-1-34) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 34, x + 34, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 34, y + 0, x + 277, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 277, y + 0, x + 311, y + 34, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 311, y + 34, x + 311, y + 125, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 311, y + 125, x + 277, y + 159, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 277, y + 159, x + 34, y + 159, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 34, y + 159, x + 0, y + 125, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 125, x + 0, y + 34, 1, hfLine);
}

// ---- shape-rectangle #2117:  ----
void draw_shape_rectangle_28(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- hud-frame #2118:  ----
void draw_hud_frame_29(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xFCE7;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x0841;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 149, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 149, y + 0, x + 161, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 161, y + 12, x + 161, y + 112, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 161, y + 112, x + 149, y + 124, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 149, y + 124, x + 12, y + 124, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 124, x + 0, y + 112, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 112, x + 0, y + 12, 1, hfLine);
}

// ---- hud-frame #2119:  ----
void draw_hud_frame_30(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xFCE7;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x3A08;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 149, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 149, y + 0, x + 161, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 161, y + 12, x + 161, y + 110, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 161, y + 110, x + 149, y + 122, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 149, y + 122, x + 12, y + 122, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 122, x + 0, y + 110, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 110, x + 0, y + 12, 1, hfLine);
}

// ---- hud-frame #2120:  ----
void draw_hud_frame_31(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xFCE7;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x10C3;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 147, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 147, y + 0, x + 159, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 159, y + 12, x + 159, y + 108, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 159, y + 108, x + 147, y + 120, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 147, y + 120, x + 12, y + 120, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 120, x + 0, y + 108, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 108, x + 0, y + 12, 1, hfLine);
}

// ---- shape-rectangle #2121:  ----
void draw_shape_rectangle_32(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0862;
  uint16_t outlineColor = 0x39E8;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- hud-frame #2122:  ----
void draw_hud_frame_33(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xFCE7;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x2966;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 3 ? 3 - yy : (yy > h-1-3 ? yy - (h-1-3) : 0);
      int ri = yy < 3 ? 3 - yy : (yy > h-1-3 ? yy - (h-1-3) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 3, x + 3, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 3, y + 0, x + 60, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 60, y + 0, x + 63, y + 3, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 63, y + 3, x + 63, y + 6, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 63, y + 6, x + 60, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 60, y + 9, x + 3, y + 9, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 3, y + 9, x + 0, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 0, y + 3, 1, hfLine);
}

// ---- shape-circle #2123:  ----
void draw_shape_circle_34(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xBDF7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2124:  ----
void draw_shape_circle_35(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xBDF7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-rectangle #2125:  ----
void draw_shape_rectangle_36(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18E3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2126:  ----
void draw_shape_rectangle_37(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2127:  ----
void draw_shape_rectangle_38(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18E3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2128:  ----
void draw_shape_rectangle_39(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2129:  ----
void draw_shape_rectangle_40(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18E3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2130:  ----
void draw_shape_rectangle_41(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2131:  ----
void draw_shape_rectangle_42(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18E3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2132:  ----
void draw_shape_rectangle_43(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2133:  ----
void draw_shape_rectangle_44(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18E3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2134:  ----
void draw_shape_rectangle_45(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2135:  ----
void draw_shape_rectangle_46(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18E3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2136:  ----
void draw_shape_rectangle_47(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-circle #2137:  ----
void draw_shape_circle_48(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2138:  ----
void draw_shape_circle_49(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2139:  ----
void draw_shape_circle_50(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2140:  ----
void draw_shape_circle_51(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2141:  ----
void draw_shape_circle_52(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2142:  ----
void draw_shape_circle_53(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2143:  ----
void draw_shape_circle_54(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2144:  ----
void draw_shape_circle_55(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2145:  ----
void draw_shape_circle_56(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2146:  ----
void draw_shape_circle_57(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2147:  ----
void draw_shape_circle_58(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2148:  ----
void draw_shape_circle_59(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2149:  ----
void draw_shape_circle_60(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2150:  ----
void draw_shape_circle_61(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2151:  ----
void draw_shape_circle_62(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2152:  ----
void draw_shape_circle_63(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2153:  ----
void draw_shape_circle_64(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2154:  ----
void draw_shape_circle_65(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2155:  ----
void draw_shape_circle_66(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2156:  ----
void draw_shape_circle_67(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2157:  ----
void draw_shape_circle_68(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2158:  ----
void draw_shape_circle_69(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2159:  ----
void draw_shape_circle_70(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2160:  ----
void draw_shape_circle_71(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2161:  ----
void draw_shape_circle_72(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2162:  ----
void draw_shape_circle_73(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2163:  ----
void draw_shape_circle_74(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2164:  ----
void draw_shape_circle_75(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2165:  ----
void draw_shape_circle_76(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2166:  ----
void draw_shape_circle_77(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2167:  ----
void draw_shape_circle_78(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2168:  ----
void draw_shape_circle_79(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2169:  ----
void draw_shape_circle_80(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2170:  ----
void draw_shape_circle_81(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2171:  ----
void draw_shape_circle_82(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2172:  ----
void draw_shape_circle_83(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2173: VFR_HUD.airspeed ----
void draw_dial_84(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = (mav.airspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 150;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= true;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 50; float minorTick = 10;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 2;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 4 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2174:  ----
void draw_static_text_85(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("KM/H", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2175: VFR_HUD.airspeed ----
void draw_dial_86(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xB593;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = 0xB593;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = (mav.airspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 150;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 150; float minorTick = 150;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #2176: VFR_HUD.airspeed ----
void draw_dial_87(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = (mav.airspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 150;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 150; float minorTick = 150;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- artificial-horizon #2177: ATTITUDE.roll ----
void draw_artificial_horizon_88(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x31C7;
  uint16_t borderColor = 0x28C1;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t gndColor   = 0x1082;
  uint16_t lineColor  = 0xF75A;
  uint16_t ladderColor= 0xF75A;
  uint16_t ladderColorUp   = 0xF75A;
  uint16_t ladderColorDown = 0xF75A;
  uint16_t ladderLineColorUp   = 0xF75A;
  uint16_t ladderLineColorDown = 0xF75A;
  uint16_t refColor   = 0xF75A;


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
      if (false && lblColor != C_TRANSPARENT) {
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
    if (isRect) { for (int bi=0;bi<0;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
    else        { for (int bi=0;bi<0;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor); }
  }
  if (isnan(rollRaw) || isnan(pitchRaw)) {
    int d = r*0.7f;
    thickLine(cx-d, cy-d, cx+d, cy+d, 3, 0xF986);
    thickLine(cx+d, cy-d, cx-d, cy+d, 3, 0xF986);
  }
}

// ---- vsi #2178: VFR_HUD.climb ----
void draw_vsi_89(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xF75A;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Vertical Speed Indicator ---
  float valRaw = mav.climb, value = nz(valRaw);
  int labelInset = -4;
  bool showHub = true;
  bool showLabels = true;
  float vmin = -6.00f, vmax = 6.00f;
  float range = max(fabsf(vmin), fabsf(vmax)); if (range <= 0) range = 1;
  float divisions = 3.0f;
  int subDiv = 4;
  float fineStep = (range/divisions) / subDiv;
  int totalSteps = (int)(divisions * subDiv);
  float sweepRad = 270.00f * RAD;
  float startRad = (180.00f + rot) * RAD;
  // Redrawn in full every frame - see the note on Turn Coordinator for why
  // the earlier cache-background/sprite-needle approach was removed.
  ;
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<0;bi++) GFX.drawCircle(cx, cy, r-4-bi, borderColor);
  for (int i = -totalSteps; i <= totalSteps; i++) {
    float v = i * fineStep;
    bool isMajor = (i % subDiv) == 0;
    float ang = startRad + (v/range) * (sweepRad/2.0f);
    int tLen = isMajor ? 5 : 2;
    uint16_t tc = isMajor ? tickColor : subTickColor;
    if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(ang)*(r-4), cy + sinFast(ang)*(r-4), cx + cosFast(ang)*(r-4-tLen), cy + sinFast(ang)*(r-4-tLen), tc);
    if (isMajor && showLabels && lroundf(v) != 0) {
      char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(v));
      drawTxt(lb, 6.00f, cx + cosFast(ang) * (r - 16 - labelInset), cy + sinFast(ang) * (r - 16 - labelInset), 1, 1, labelColor);
    }
  }
  float vClamped = constrain(value, vmin, vmax);
  float ang = startRad + (vClamped/range) * (sweepRad/2.0f);
  float needleLen = ((82.00f/100.0f)*(r-4));
  if (ptrColor != C_TRANSPARENT) GFX.drawLine(cx - cosFast(ang)*10, cy - sinFast(ang)*10, cx + cosFast(ang)*needleLen, cy + sinFast(ang)*needleLen, ptrColor);
  if (showHub && hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, 3, hubColor);
}

// ---- static-text #2179:  ----
void draw_static_text_90(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("M/S", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- altimeter-dial #2180: GLOBAL_POSITION_INT.relative_alt ----
void draw_altimeter_dial_91(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t digColor   = 0xF75A;


  // --- Altimeter (analog dial): hands for 1, 10 and 100 per number ---
  float altRaw = mav.relAlt, altitude = nz(altRaw);
  int edgeDist = 0;
  int labelInset = -15;
  bool showHub    = true;
  bool showDigital= false;
  bool showLabels = true;
  // Background redrawn in full every frame - see the note on Turn
  // Coordinator for why the earlier cache-background/sprite-hand-erase
  // approach was removed. A fresh background naturally covers the
  // previous frame's hand positions with no separate erase step needed.
  ;
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<0;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
  // Tick coordinates precomputed once - the trig behind each tick's
  // position never changes at runtime, only whether they get redrawn
  // (every frame, unconditionally, since the background above is fresh).
  static int16_t _tx1[50], _ty1[50], _tx2[50], _ty2[50];
  static int16_t _lx[10], _ly[10];
  static bool _ticksComputed = false;
  if (!_ticksComputed) {
    for (int i = 0; i < 50; i++) {
      float angle = (-90 + (i / 50.0f) * 360 + rot) * RAD;
      bool major = (i % 5 == 0);
      int inner = major ? r - 2 - edgeDist - 4 : r - 2 - edgeDist - 2;
      _tx1[i] = cx + cosFast(angle) * (r - 2 - edgeDist); _ty1[i] = cy + sinFast(angle) * (r - 2 - edgeDist);
      _tx2[i] = cx + cosFast(angle) * inner;              _ty2[i] = cy + sinFast(angle) * inner;
      if (major) { _lx[i/5] = cx + cosFast(angle)*(r-26-edgeDist-labelInset); _ly[i/5] = cy + sinFast(angle)*(r-26-edgeDist-labelInset); }
    }
    _ticksComputed = true;
  }
  uint16_t minorTickColor = 0xF75A;
  for (int i = 0; i < 50; i++) { uint16_t tc = (i % 5 == 0) ? tickColor : minorTickColor; if (tc != C_TRANSPARENT) GFX.drawLine(_tx1[i], _ty1[i], _tx2[i], _ty2[i], tc); }
  if (showLabels) for (int i = 0; i < 10; i++) { char lb[2] = {(char)('0'+i), 0}; drawTxt(lb, 6.00f, _lx[i], _ly[i], 1, 1, labelColor); }
  // turn: altitude of one full turn, wid: hand width in pixels
  auto altHand = [&](float turn, float len, float back, int wid, uint16_t col) {
    if (col == C_TRANSPARENT) return;
    float a = (-90 + (fmodf(altitude, turn) / turn) * 360 + rot) * RAD, ca = cosFast(a), sa = sinFast(a);
    bool steep = fabsf(sa) > fabsf(ca);
    for (int k = -((wid-1)/2), n = 0; n < wid; k++, n++) {
      int ox = steep ? k : 0, oy = steep ? 0 : k;
      GFX.drawLine(cx+ox-ca*back, cy+oy-sa*back, cx+ox+ca*len, cy+oy+sa*len, col);
    }
  };
  altHand(1000.0f, fmaxf(10.0f, r*0.42f), 0.0f, 3, 0xF75A);
  altHand(100.0f, fmaxf(14.0f, r*0.64f), 0.0f, 2, 0xF75A);
  altHand(10.0f, r-10.0f, r*0.12f, 1, 0xF75A);
  if (showHub) { int hr = constrain((int)(r*0.16f), 3, 5); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hr, hubColor); if (0xF75A != C_TRANSPARENT) GFX.drawCircle(cx, cy, hr, 0xF75A); }
  if (showDigital) { char dbuf[16]; snprintf(dbuf, sizeof(dbuf), "%ld %s", lroundf(altitude), "m"); if (isnan(altRaw)) strcpy(dbuf, "--"); drawTxt(dbuf, r*0.14f, cx, cy + r*0.55f, 1, 1, digColor, C_TRANSPARENT, 3, 2); }
}

// ---- shape-rectangle #2181:  ----
void draw_shape_rectangle_92(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0020;
  uint16_t outlineColor = 0x4A6A;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- heading-tape #2182: VFR_HUD.heading ----
void draw_heading_tape_93(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x0020;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xF75A;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t northColor = 0xEA25;


  // --- Heading Tape ---
  float hdgRaw = mav.heading, heading = nz(hdgRaw);
  bool showVal = false;
  bool showLabels = true;
  bool showTicksH = true;
  bool showPtrH = true;
  GFX.fillRect(x, y, w, h, bgColor);
  if (false && borderColor != C_TRANSPARENT) { for (int bi=0;bi<0;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
  float pxPerDeg = w / 90.0f; int midX = x + w/2;
  float startH = floorf((heading - 45) / 10.0f) * 10.0f;
  float hFineStep = 10.0f / 1.0f;
  int hSteps = (int)ceilf(90.0f/hFineStep) + 2;
  float hMajTop = h*0.3f + 0.00f, hMajBottom = hMajTop + (5.00f);
  float hMinTop = h*0.42f + 0.00f, hMinBottom = hMinTop + (3.00f);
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
      float hlPx = 6.00f; int hlW = gfxCharW(gfxSizeF(hlPx)) * (int)strlen(lb), hlX = px + (0) - hlW/2;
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
    drawTxt(hbuf, vPx, midX + (0), fl(y + h - bh - 1) + bh/2 + (0), 1, 1, 0x0042);
  }
}

// ---- shape-line #2183:  ----
void draw_shape_line_94(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xF75A;
  uint16_t ladderColor= 0xF75A;
  uint16_t ladderColorUp   = 0xF75A;
  uint16_t ladderColorDown = 0xF75A;
  uint16_t ladderLineColorUp   = 0xF75A;
  uint16_t ladderLineColorDown = 0xF75A;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF75A;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 2, lnColor);
}

// ---- shape-line #2184:  ----
void draw_shape_line_95(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xF75A;
  uint16_t ladderColor= 0xF75A;
  uint16_t ladderColorUp   = 0xF75A;
  uint16_t ladderColorDown = 0xF75A;
  uint16_t ladderLineColorUp   = 0xF75A;
  uint16_t ladderLineColorDown = 0xF75A;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF75A;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #2185:  ----
void draw_shape_line_96(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xF75A;
  uint16_t ladderColor= 0xF75A;
  uint16_t ladderColorUp   = 0xF75A;
  uint16_t ladderColorDown = 0xF75A;
  uint16_t ladderLineColorUp   = 0xF75A;
  uint16_t ladderLineColorDown = 0xF75A;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF75A;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 2, lnColor);
}

// ---- shape-line #2186:  ----
void draw_shape_line_97(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xF75A;
  uint16_t ladderColor= 0xF75A;
  uint16_t ladderColorUp   = 0xF75A;
  uint16_t ladderColorDown = 0xF75A;
  uint16_t ladderLineColorUp   = 0xF75A;
  uint16_t ladderLineColorDown = 0xF75A;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF75A;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.2500f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #2187:  ----
void draw_shape_line_98(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xF75A;
  uint16_t ladderColor= 0xF75A;
  uint16_t ladderColorUp   = 0xF75A;
  uint16_t ladderColorDown = 0xF75A;
  uint16_t ladderLineColorUp   = 0xF75A;
  uint16_t ladderLineColorDown = 0xF75A;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF75A;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 2, lnColor);
}

// ---- static-text #2188:  ----
void draw_static_text_99(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("L", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #2189:  ----
void draw_static_text_100(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("R", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- turn-coordinator #2190: ATTITUDE.roll ----
void draw_turn_coordinator_101(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = C_TRANSPARENT;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t markColor  = C_TRANSPARENT;
  uint16_t tubeColor  = 0xDEB8;
  uint16_t ballColor  = 0x1082;


  // --- Turn Coordinator ---
  float roll = nz(mav.roll);
  float slip = nz(mav.slip);
  int tubeW = r*0.8f; int tubeH = r*0.15f;
  // Redrawn in full every frame. An earlier version cached the
  // background/border and only "sprited" the erase-and-redraw of the
  // moving pointer to save CPU - but that erase, and every other
  // sprite-based needle erase in this file, proved to be a persistent,
  // hard-to-fully-close source of smearing on real hardware. A full
  // redraw is simpler and unconditionally correct.
  ;
  // Wing-tip reference marks - fixed relative to the instrument body
  // (never move with live roll), but still need to rotate along with
  // everything else when the instrument's own static rotation is set.
  { float wr = -rot * RAD, wc = cosFast(wr), ws = sinFast(wr);
    float wp[4][2] = {{-r*0.8f,0},{-r*0.5f,0},{r*0.5f,0},{r*0.8f,0}};
    float wx[4], wy[4];
    for (int i=0;i<4;i++) { wx[i]=cx+wp[i][0]*wc+wp[i][1]*ws; wy[i]=cy-wp[i][0]*ws+wp[i][1]*wc; }
    if (markColor != C_TRANSPARENT) { GFX.drawLine(wx[0],wy[0], wx[1],wy[1], markColor);
    GFX.drawLine(wx[2],wy[2], wx[3],wy[3], markColor); } }
  float rad = (roll + rot) * RAD;
  if (ptrColor != C_TRANSPARENT) {
    rotLine(cx, cy, cx-r*0.6f*cosFast(rad), cy-r*0.6f*sinFast(rad), cx-r*0.2f*cosFast(rad), cy-r*0.2f*sinFast(rad), 0, ptrColor);
    rotLine(cx, cy, cx+r*0.2f*cosFast(rad), cy+r*0.2f*sinFast(rad), cx+r*0.6f*cosFast(rad), cy+r*0.6f*sinFast(rad), 0, ptrColor);
    rotLine(cx, cy, cx-r*0.2f*sinFast(rad), cy+r*0.2f*cosFast(rad), cx+r*0.2f*sinFast(rad), cy-r*0.2f*cosFast(rad), 0, ptrColor);
  }
  // Slip ball tube - orbits around the instrument centre and rotates its
  // own orientation with the instrument's static rotation, so it stays
  // "below" the instrument body (in body-relative terms) rather than
  // always literally below centre on screen regardless of rotation.
  { float ttr = -rot * RAD, ttc = cosFast(ttr), tts = sinFast(ttr);
    float tubeCx = cx + (r*0.65f)*tts, tubeCy = cy + (r*0.65f)*ttc;
    if (tubeColor != C_TRANSPARENT) fillRotatedRect(tubeCx, tubeCy, tubeW, tubeH, rot, tubeColor);
    if (markColor != C_TRANSPARENT) drawRotatedRectOutline(tubeCx, tubeCy, tubeW, tubeH, rot, markColor);
    float slipLocal = slip * (tubeW/2 - tubeH);
    int slipX = tubeCx + slipLocal*ttc, slipY = tubeCy - slipLocal*tts;
    if (ballColor != C_TRANSPARENT) GFX.fillCircle(slipX, slipY, tubeH*0.7f, ballColor); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<0;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #2191: ATTITUDE.roll ----
void draw_dial_102(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xB593;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = 0xB593;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.roll, value = nz(valRaw);
  float minV = -60, maxV = 60;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 120; float minorTick = 120;
  float range = maxV - minV;
  float sweep = 180;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.7800f - 5, needleB = r * 0.0000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #2192: ATTITUDE.roll ----
void draw_dial_103(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.roll, value = nz(valRaw);
  float minV = -60, maxV = 60;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 120; float minorTick = 120;
  float range = maxV - minV;
  float sweep = 180;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.7800f - 5, needleB = r * 0.0000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #2193:  ----
void draw_shape_circle_104(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2194:  ----
void draw_shape_circle_105(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x8431;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #2195:  ----
void draw_indicator_106(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val < 25.0000f);
  uint16_t _indColor = _cond ? 0xF943 : 0x4861;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- static-text #2196:  ----
void draw_static_text_107(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("BATT", 6.00f, x + 4, cy, 0, 1, txtColor);
}

// ---- shape-circle #2197:  ----
void draw_shape_circle_108(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2198:  ----
void draw_shape_circle_109(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x8431;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #2199:  ----
void draw_indicator_110(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.rssi;
  bool _cond = !isnan(_val) && (_val < 40.0000f);
  uint16_t _indColor = _cond ? 0xFCC3 : 0x4961;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- static-text #2200:  ----
void draw_static_text_111(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("LINK", 6.00f, x + 4, cy, 0, 1, txtColor);
}

// ---- shape-circle #2201:  ----
void draw_shape_circle_112(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2202:  ----
void draw_shape_circle_113(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x8431;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #2203:  ----
void draw_indicator_114(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.satellites;
  bool _cond = !isnan(_val) && (_val < 6.0000f);
  uint16_t _indColor = _cond ? 0xFE83 : 0x49E1;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- static-text #2204:  ----
void draw_static_text_115(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("GPS", 6.00f, x + 4, cy, 0, 1, txtColor);
}

// ---- shape-circle #2205:  ----
void draw_shape_circle_116(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2206:  ----
void draw_shape_circle_117(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x8431;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #2207:  ----
void draw_indicator_118(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.relAlt;
  bool _cond = !isnan(_val) && (_val > 120.0000f);
  uint16_t _indColor = _cond ? 0x2CDF : 0x0969;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- static-text #2208:  ----
void draw_static_text_119(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("HIGH", 6.00f, x + 4, cy, 0, 1, txtColor);
}

// ---- shape-circle #2209:  ----
void draw_shape_circle_120(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2210:  ----
void draw_shape_circle_121(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2211:  ----
void draw_shape_circle_122(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2212:  ----
void draw_shape_circle_123(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2213:  ----
void draw_shape_circle_124(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2214:  ----
void draw_shape_circle_125(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2215: VFR_HUD.throttle ----
void draw_dial_126(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.throttle, value = nz(valRaw);
  float minV = 0, maxV = 100;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= true;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 20; float minorTick = 10;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 2;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 4 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2216:  ----
void draw_static_text_127(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("POWER", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2217: VFR_HUD.throttle ----
void draw_dial_128(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xB593;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = 0xB593;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.throttle, value = nz(valRaw);
  float minV = 0, maxV = 100;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 100; float minorTick = 100;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #2218: VFR_HUD.throttle ----
void draw_dial_129(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.throttle, value = nz(valRaw);
  float minV = 0, maxV = 100;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 100; float minorTick = 100;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #2219:  ----
void draw_shape_circle_130(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2220:  ----
void draw_shape_circle_131(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2221:  ----
void draw_shape_circle_132(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2222:  ----
void draw_shape_circle_133(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2223:  ----
void draw_shape_circle_134(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2224:  ----
void draw_shape_circle_135(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2225:  ----
void draw_shape_circle_136(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = C_TRANSPARENT;
  uint16_t outlineColor = 0xAA05;
  float scR = min(w,h)/2.0f - 2/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 2/2.0f), fillColor);
  if (2 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<2;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2226: SYS_STATUS.current ----
void draw_dial_137(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.current, value = nz(valRaw);
  float minV = 0, maxV = 60;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 20; float minorTick = 10;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 0;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 3 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2227:  ----
void draw_static_text_138(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("AMPS", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2228: SYS_STATUS.current ----
void draw_dial_139(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.current, value = nz(valRaw);
  float minV = 0, maxV = 60;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 60; float minorTick = 60;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #2229:  ----
void draw_shape_circle_140(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2230:  ----
void draw_shape_circle_141(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2231:  ----
void draw_shape_circle_142(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2232:  ----
void draw_shape_circle_143(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2233:  ----
void draw_shape_circle_144(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2234:  ----
void draw_shape_circle_145(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2235:  ----
void draw_shape_circle_146(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = C_TRANSPARENT;
  uint16_t outlineColor = 0xAA05;
  float scR = min(w,h)/2.0f - 2/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 2/2.0f), fillColor);
  if (2 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<2;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2236: SYS_STATUS.voltage ----
void draw_dial_147(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.voltage, value = nz(valRaw);
  float minV = 0, maxV = 26;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 13; float minorTick = 2;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 0;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 3 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2237:  ----
void draw_static_text_148(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("VOLT", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2238: SYS_STATUS.voltage ----
void draw_dial_149(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.voltage, value = nz(valRaw);
  float minV = 0, maxV = 26;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 26; float minorTick = 26;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #2239:  ----
void draw_shape_circle_150(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2240:  ----
void draw_shape_circle_151(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2241:  ----
void draw_shape_circle_152(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2242:  ----
void draw_shape_circle_153(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2243:  ----
void draw_shape_circle_154(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2244:  ----
void draw_shape_circle_155(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2245:  ----
void draw_shape_circle_156(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = C_TRANSPARENT;
  uint16_t outlineColor = 0xAA05;
  float scR = min(w,h)/2.0f - 2/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 2/2.0f), fillColor);
  if (2 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<2;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2246: RC_CHANNELS.rssi ----
void draw_dial_157(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.rssi, value = nz(valRaw);
  float minV = 0, maxV = 100;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 50; float minorTick = 10;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 0;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 3 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2247:  ----
void draw_static_text_158(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("LINK", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2248: RC_CHANNELS.rssi ----
void draw_dial_159(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.rssi, value = nz(valRaw);
  float minV = 0, maxV = 100;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 100; float minorTick = 100;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-rectangle #2249:  ----
void draw_shape_rectangle_160(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = 0x5AEC;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- static-text #2250:  ----
void draw_static_text_161(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF77C;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("MAIN TANKS %", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- indicator #2251:  ----
void draw_indicator_162(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 5.0000f);
  uint16_t _indColor = _cond ? 0xEA25 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2252:  ----
void draw_indicator_163(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 15.0000f);
  uint16_t _indColor = _cond ? 0xEA25 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2253:  ----
void draw_indicator_164(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 25.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2254:  ----
void draw_indicator_165(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 35.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2255:  ----
void draw_indicator_166(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 45.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2256:  ----
void draw_indicator_167(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 55.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2257:  ----
void draw_indicator_168(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 65.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2258:  ----
void draw_indicator_169(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 75.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2259:  ----
void draw_indicator_170(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 85.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #2260:  ----
void draw_indicator_171(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 95.0000f);
  uint16_t _indColor = _cond ? 0xEF39 : 0x2965;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- shape-rectangle #2261:  ----
void draw_shape_rectangle_172(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xC658;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-circle #2262:  ----
void draw_shape_circle_173(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD6DA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- static-text #2263:  ----
void draw_static_text_174(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xD983;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xD983;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("UP", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #2264:  ----
void draw_shape_rectangle_175(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xA554;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #2265:  ----
void draw_shape_rectangle_176(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = 0x5AEC;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- static-text #2266:  ----
void draw_static_text_177(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("FLAPS", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #2267:  ----
void draw_shape_rectangle_178(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0020;
  uint16_t outlineColor = 0x52EC;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- mode-indicator #2268: HEARTBEAT.custom_mode ----
void draw_mode_indicator_179(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x5EC9;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x5EC9;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Flight Mode Indicator ---
  float modeVal = (mav.flight_mode < 0 ? NAN : (float)mav.flight_mode);
  const char* modeName = flightModeName(isnan(modeVal) ? -1 : (int)modeVal);
  ;
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<0;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
  drawTxt(modeName, 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #2269:  ----
void draw_static_text_180(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF77C;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("CHASSIS", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-circle #2270:  ----
void draw_shape_circle_181(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2271:  ----
void draw_shape_circle_182(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2272:  ----
void draw_shape_circle_183(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2273:  ----
void draw_shape_circle_184(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2274:  ----
void draw_shape_circle_185(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2275:  ----
void draw_shape_circle_186(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2276: HOME_DISTANCE ----
void draw_dial_187(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = (homeDistanceM() * 0.010000f), value = nz(valRaw);
  float minV = 0, maxV = 10;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 5; float minorTick = 1;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 0;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 4 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2277:  ----
void draw_static_text_188(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("HOME", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2278: HOME_DISTANCE ----
void draw_dial_189(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = (homeDistanceM() * 0.010000f), value = nz(valRaw);
  float minV = 0, maxV = 10;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 10; float minorTick = 10;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #2279:  ----
void draw_shape_circle_190(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2280:  ----
void draw_shape_circle_191(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x5AEC;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2281:  ----
void draw_shape_circle_192(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x18C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2282:  ----
void draw_shape_circle_193(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x52CB;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2283:  ----
void draw_shape_circle_194(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x1082;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #2284:  ----
void draw_shape_circle_195(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- dial #2285: ATTITUDE.pitch ----
void draw_dial_196(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF75A;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3186;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF75A;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.pitch, value = nz(valRaw);
  float minV = -45, maxV = 45;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 45; float minorTick = 15;
  float range = maxV - minV;
  float sweep = 180;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 0;
  int labelInset = 0;
  float needleR = r * 0.8000f - 5, needleB = r * 0.1000f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = 0xF75A;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 3 : 2;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 6.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x3186); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- static-text #2286:  ----
void draw_static_text_197(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF75A;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF75A;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("NOSE", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #2287: ATTITUDE.pitch ----
void draw_dial_198(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF75A;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x31A7;
  uint16_t color      = 0xF75A;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.pitch, value = nz(valRaw);
  float minV = -45, maxV = 45;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 90; float minorTick = 90;
  float range = maxV - minV;
  float sweep = 180;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8400f - 5, needleB = r * 0.1600f;
  ;
  // Background + value arcs
  if (showArc && trackColor != C_TRANSPARENT) {
    drawArc(cx, cy, r-4, arcStart + rot, arcEnd + rot, trackColor);
    if (color != C_TRANSPARENT) {
      float v = constrain(value, minV, maxV); float pct = (v - minV) / range; float endA = arcStart + pct * arcRange;
      drawArc(cx, cy, r-4, arcStart + rot, endA + rot, color);
    }
  }
  uint16_t minorTickColor = C_TRANSPARENT;
  // Ticks + labels
  if (showTicks) {
    // Clamped to a minimum of 1, matching the editor preview - without
    // this, a Major Tick smaller than Minor Tick computes
    // ticksPerMajor=0 via integer truncation, and "i % ticksPerMajor"
    // a few lines down is a modulo-by-zero. This chip has no hardware
    // integer divider (division is emulated in software) and no fault
    // recovery configured, so that reliably hangs the core forever -
    // not a crash-and-reboot, a silent, permanent freeze.
    int numMinor = constrain((int)roundf(range / minorTick), 1, 720); int ticksPerMajor = max(1, (int)roundf(majorTick / minorTick));
    for (int i = 0; i <= numMinor; i++) {
      float pct = (float)i / numMinor; float angle = (arcStart + pct * arcRange + rot) * RAD;
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 9 : 4;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, r*0.12f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = 2; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x31A7); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-rectangle #2288:  ----
void draw_shape_rectangle_199(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xDEB7;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- static-text #2289:  ----
void draw_static_text_200(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x18C3;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x18C3;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("SPITFIRE", 6.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #2290:  ----
void draw_static_text_201(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x18C3;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x18C3;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;


  // --- Static text ---
  ;
  drawTxt("MK IX", 6.00f, cx, cy, 1, 1, txtColor);
}


// ============================================================
// End of generated code - AvionixForge
// ============================================================
