// ============================================================
// AvionixForge - Generated Instrument Cluster Code
// ------------------------------------------------------------
// Panel       : ST7789
// Effective   : 320 x 170 px
// Color depth : 16-bit RGB565
// Rotation    : 90 deg  (setRotation = 1)
// Instruments : 174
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

#define C_BG      0x0844  // canvas background (#0d0826)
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
  {MAVLINK_MSG_ID_GLOBAL_POSITION_INT, 200, 0, 0, 0},  // altitude above home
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
// [0] shape-rectangle @ (0,0) 320x13
#define INST0_X 0
#define INST0_Y 0
#define INST0_W 320
#define INST0_H 13
// [1] shape-rectangle @ (0,13) 320x13
#define INST1_X 0
#define INST1_Y 13
#define INST1_W 320
#define INST1_H 13
// [2] shape-rectangle @ (0,26) 320x13
#define INST2_X 0
#define INST2_Y 26
#define INST2_W 320
#define INST2_H 13
// [3] shape-rectangle @ (0,39) 320x13
#define INST3_X 0
#define INST3_Y 39
#define INST3_W 320
#define INST3_H 13
// [4] shape-rectangle @ (0,52) 320x13
#define INST4_X 0
#define INST4_Y 52
#define INST4_W 320
#define INST4_H 13
// [5] shape-rectangle @ (0,65) 320x13
#define INST5_X 0
#define INST5_Y 65
#define INST5_W 320
#define INST5_H 13
// [6] shape-rectangle @ (0,78) 320x13
#define INST6_X 0
#define INST6_Y 78
#define INST6_W 320
#define INST6_H 13
// [7] shape-rectangle @ (0,91) 320x79
#define INST7_X 0
#define INST7_Y 91
#define INST7_W 320
#define INST7_H 79
// [8] shape-line @ (0,91) 319x4
#define INST8_X 0
#define INST8_Y 91
#define INST8_W 319
#define INST8_H 4
// [9] shape-line @ (0,92) 319x4
#define INST9_X 0
#define INST9_Y 92
#define INST9_W 319
#define INST9_H 4
// [10] shape-line @ (0,96) 319x4
#define INST10_X 0
#define INST10_Y 96
#define INST10_W 319
#define INST10_H 4
// [11] shape-line @ (0,102) 319x4
#define INST11_X 0
#define INST11_Y 102
#define INST11_W 319
#define INST11_H 4
// [12] shape-line @ (0,110) 319x4
#define INST12_X 0
#define INST12_Y 110
#define INST12_W 319
#define INST12_H 4
// [13] shape-line @ (0,120) 319x4
#define INST13_X 0
#define INST13_Y 120
#define INST13_W 319
#define INST13_H 4
// [14] shape-line @ (0,133) 319x4
#define INST14_X 0
#define INST14_Y 133
#define INST14_W 319
#define INST14_H 4
// [15] shape-line @ (0,148) 319x4
#define INST15_X 0
#define INST15_Y 148
#define INST15_W 319
#define INST15_H 4
// [16] shape-line @ (0,166) 319x4
#define INST16_X 0
#define INST16_Y 166
#define INST16_W 319
#define INST16_H 4
// [17] shape-line @ (0,91) 8x4
#define INST17_X 0
#define INST17_Y 91
#define INST17_W 8
#define INST17_H 4
// [18] shape-line @ (0,91) 27x7
#define INST18_X 0
#define INST18_Y 91
#define INST18_W 27
#define INST18_H 7
// [19] shape-line @ (0,91) 46x14
#define INST19_X 0
#define INST19_Y 91
#define INST19_W 46
#define INST19_H 14
// [20] shape-line @ (0,91) 65x24
#define INST20_X 0
#define INST20_Y 91
#define INST20_W 65
#define INST20_H 24
// [21] shape-line @ (0,91) 84x38
#define INST21_X 0
#define INST21_Y 91
#define INST21_W 84
#define INST21_H 38
// [22] shape-line @ (0,91) 103x62
#define INST22_X 0
#define INST22_Y 91
#define INST22_W 103
#define INST22_H 62
// [23] shape-line @ (36,91) 86x78
#define INST23_X 36
#define INST23_Y 91
#define INST23_W 86
#define INST23_H 78
// [24] shape-line @ (98,91) 43x78
#define INST24_X 98
#define INST24_Y 91
#define INST24_W 43
#define INST24_H 78
// [25] shape-line @ (160,91) 4x78
#define INST25_X 160
#define INST25_Y 91
#define INST25_W 4
#define INST25_H 78
// [26] shape-line @ (179,91) 43x78
#define INST26_X 179
#define INST26_Y 91
#define INST26_W 43
#define INST26_H 78
// [27] shape-line @ (198,91) 86x78
#define INST27_X 198
#define INST27_Y 91
#define INST27_W 86
#define INST27_H 78
// [28] shape-line @ (217,91) 102x62
#define INST28_X 217
#define INST28_Y 91
#define INST28_W 102
#define INST28_H 62
// [29] shape-line @ (236,91) 83x38
#define INST29_X 236
#define INST29_Y 91
#define INST29_W 83
#define INST29_H 38
// [30] shape-line @ (255,91) 64x23
#define INST30_X 255
#define INST30_Y 91
#define INST30_W 64
#define INST30_H 23
// [31] shape-line @ (274,91) 45x14
#define INST31_X 274
#define INST31_Y 91
#define INST31_W 45
#define INST31_H 14
// [32] shape-line @ (293,91) 26x7
#define INST32_X 293
#define INST32_Y 91
#define INST32_W 26
#define INST32_H 7
// [33] shape-line @ (312,91) 7x4
#define INST33_X 312
#define INST33_Y 91
#define INST33_W 7
#define INST33_H 4
// [34] shape-rectangle @ (6,151) 42x5
#define INST34_X 6
#define INST34_Y 151
#define INST34_W 42
#define INST34_H 5
// [35] indicator @ (18,136) 24x8
#define INST35_X 18
#define INST35_Y 136
#define INST35_W 24
#define INST35_H 8
// [36] indicator @ (16,137) 24x8
#define INST36_X 16
#define INST36_Y 137
#define INST36_W 24
#define INST36_H 8
// [37] indicator @ (14,138) 24x8
#define INST37_X 14
#define INST37_Y 138
#define INST37_W 24
#define INST37_H 8
// [38] indicator @ (12,139) 24x8
#define INST38_X 12
#define INST38_Y 139
#define INST38_W 24
#define INST38_H 8
// [39] indicator @ (10,140) 24x8
#define INST39_X 10
#define INST39_Y 140
#define INST39_W 24
#define INST39_H 8
// [40] indicator @ (18,124) 24x8
#define INST40_X 18
#define INST40_Y 124
#define INST40_W 24
#define INST40_H 8
// [41] indicator @ (16,125) 24x8
#define INST41_X 16
#define INST41_Y 125
#define INST41_W 24
#define INST41_H 8
// [42] indicator @ (14,126) 24x8
#define INST42_X 14
#define INST42_Y 126
#define INST42_W 24
#define INST42_H 8
// [43] indicator @ (12,127) 24x8
#define INST43_X 12
#define INST43_Y 127
#define INST43_W 24
#define INST43_H 8
// [44] indicator @ (10,128) 24x8
#define INST44_X 10
#define INST44_Y 128
#define INST44_W 24
#define INST44_H 8
// [45] indicator @ (18,112) 24x8
#define INST45_X 18
#define INST45_Y 112
#define INST45_W 24
#define INST45_H 8
// [46] indicator @ (16,113) 24x8
#define INST46_X 16
#define INST46_Y 113
#define INST46_W 24
#define INST46_H 8
// [47] indicator @ (14,114) 24x8
#define INST47_X 14
#define INST47_Y 114
#define INST47_W 24
#define INST47_H 8
// [48] indicator @ (12,115) 24x8
#define INST48_X 12
#define INST48_Y 115
#define INST48_W 24
#define INST48_H 8
// [49] indicator @ (10,116) 24x8
#define INST49_X 10
#define INST49_Y 116
#define INST49_W 24
#define INST49_H 8
// [50] indicator @ (18,100) 24x8
#define INST50_X 18
#define INST50_Y 100
#define INST50_W 24
#define INST50_H 8
// [51] indicator @ (16,101) 24x8
#define INST51_X 16
#define INST51_Y 101
#define INST51_W 24
#define INST51_H 8
// [52] indicator @ (14,102) 24x8
#define INST52_X 14
#define INST52_Y 102
#define INST52_W 24
#define INST52_H 8
// [53] indicator @ (12,103) 24x8
#define INST53_X 12
#define INST53_Y 103
#define INST53_W 24
#define INST53_H 8
// [54] indicator @ (10,104) 24x8
#define INST54_X 10
#define INST54_Y 104
#define INST54_W 24
#define INST54_H 8
// [55] indicator @ (18,88) 24x8
#define INST55_X 18
#define INST55_Y 88
#define INST55_W 24
#define INST55_H 8
// [56] indicator @ (16,89) 24x8
#define INST56_X 16
#define INST56_Y 89
#define INST56_W 24
#define INST56_H 8
// [57] indicator @ (14,90) 24x8
#define INST57_X 14
#define INST57_Y 90
#define INST57_W 24
#define INST57_H 8
// [58] indicator @ (12,91) 24x8
#define INST58_X 12
#define INST58_Y 91
#define INST58_W 24
#define INST58_H 8
// [59] indicator @ (10,92) 24x8
#define INST59_X 10
#define INST59_Y 92
#define INST59_W 24
#define INST59_H 8
// [60] indicator @ (18,76) 24x8
#define INST60_X 18
#define INST60_Y 76
#define INST60_W 24
#define INST60_H 8
// [61] indicator @ (16,77) 24x8
#define INST61_X 16
#define INST61_Y 77
#define INST61_W 24
#define INST61_H 8
// [62] indicator @ (14,78) 24x8
#define INST62_X 14
#define INST62_Y 78
#define INST62_W 24
#define INST62_H 8
// [63] indicator @ (12,79) 24x8
#define INST63_X 12
#define INST63_Y 79
#define INST63_W 24
#define INST63_H 8
// [64] indicator @ (10,80) 24x8
#define INST64_X 10
#define INST64_Y 80
#define INST64_W 24
#define INST64_H 8
// [65] indicator @ (18,64) 24x8
#define INST65_X 18
#define INST65_Y 64
#define INST65_W 24
#define INST65_H 8
// [66] indicator @ (16,65) 24x8
#define INST66_X 16
#define INST66_Y 65
#define INST66_W 24
#define INST66_H 8
// [67] indicator @ (14,66) 24x8
#define INST67_X 14
#define INST67_Y 66
#define INST67_W 24
#define INST67_H 8
// [68] indicator @ (12,67) 24x8
#define INST68_X 12
#define INST68_Y 67
#define INST68_W 24
#define INST68_H 8
// [69] indicator @ (10,68) 24x8
#define INST69_X 10
#define INST69_Y 68
#define INST69_W 24
#define INST69_H 8
// [70] indicator @ (18,52) 24x8
#define INST70_X 18
#define INST70_Y 52
#define INST70_W 24
#define INST70_H 8
// [71] indicator @ (16,53) 24x8
#define INST71_X 16
#define INST71_Y 53
#define INST71_W 24
#define INST71_H 8
// [72] indicator @ (14,54) 24x8
#define INST72_X 14
#define INST72_Y 54
#define INST72_W 24
#define INST72_H 8
// [73] indicator @ (12,55) 24x8
#define INST73_X 12
#define INST73_Y 55
#define INST73_W 24
#define INST73_H 8
// [74] indicator @ (10,56) 24x8
#define INST74_X 10
#define INST74_Y 56
#define INST74_W 24
#define INST74_H 8
// [75] indicator @ (18,40) 24x8
#define INST75_X 18
#define INST75_Y 40
#define INST75_W 24
#define INST75_H 8
// [76] indicator @ (16,41) 24x8
#define INST76_X 16
#define INST76_Y 41
#define INST76_W 24
#define INST76_H 8
// [77] indicator @ (14,42) 24x8
#define INST77_X 14
#define INST77_Y 42
#define INST77_W 24
#define INST77_H 8
// [78] indicator @ (12,43) 24x8
#define INST78_X 12
#define INST78_Y 43
#define INST78_W 24
#define INST78_H 8
// [79] indicator @ (10,44) 24x8
#define INST79_X 10
#define INST79_Y 44
#define INST79_W 24
#define INST79_H 8
// [80] static-text @ (3,158) 44x10
#define INST80_X 3
#define INST80_Y 158
#define INST80_W 44
#define INST80_H 10
// [81] static-text @ (2,157) 44x10
#define INST81_X 2
#define INST81_Y 157
#define INST81_W 44
#define INST81_H 10
// [82] shape-rectangle @ (52,151) 42x5
#define INST82_X 52
#define INST82_Y 151
#define INST82_W 42
#define INST82_H 5
// [83] indicator @ (64,136) 24x8
#define INST83_X 64
#define INST83_Y 136
#define INST83_W 24
#define INST83_H 8
// [84] indicator @ (62,137) 24x8
#define INST84_X 62
#define INST84_Y 137
#define INST84_W 24
#define INST84_H 8
// [85] indicator @ (60,138) 24x8
#define INST85_X 60
#define INST85_Y 138
#define INST85_W 24
#define INST85_H 8
// [86] indicator @ (58,139) 24x8
#define INST86_X 58
#define INST86_Y 139
#define INST86_W 24
#define INST86_H 8
// [87] indicator @ (56,140) 24x8
#define INST87_X 56
#define INST87_Y 140
#define INST87_W 24
#define INST87_H 8
// [88] indicator @ (64,124) 24x8
#define INST88_X 64
#define INST88_Y 124
#define INST88_W 24
#define INST88_H 8
// [89] indicator @ (62,125) 24x8
#define INST89_X 62
#define INST89_Y 125
#define INST89_W 24
#define INST89_H 8
// [90] indicator @ (60,126) 24x8
#define INST90_X 60
#define INST90_Y 126
#define INST90_W 24
#define INST90_H 8
// [91] indicator @ (58,127) 24x8
#define INST91_X 58
#define INST91_Y 127
#define INST91_W 24
#define INST91_H 8
// [92] indicator @ (56,128) 24x8
#define INST92_X 56
#define INST92_Y 128
#define INST92_W 24
#define INST92_H 8
// [93] indicator @ (64,112) 24x8
#define INST93_X 64
#define INST93_Y 112
#define INST93_W 24
#define INST93_H 8
// [94] indicator @ (62,113) 24x8
#define INST94_X 62
#define INST94_Y 113
#define INST94_W 24
#define INST94_H 8
// [95] indicator @ (60,114) 24x8
#define INST95_X 60
#define INST95_Y 114
#define INST95_W 24
#define INST95_H 8
// [96] indicator @ (58,115) 24x8
#define INST96_X 58
#define INST96_Y 115
#define INST96_W 24
#define INST96_H 8
// [97] indicator @ (56,116) 24x8
#define INST97_X 56
#define INST97_Y 116
#define INST97_W 24
#define INST97_H 8
// [98] indicator @ (64,100) 24x8
#define INST98_X 64
#define INST98_Y 100
#define INST98_W 24
#define INST98_H 8
// [99] indicator @ (62,101) 24x8
#define INST99_X 62
#define INST99_Y 101
#define INST99_W 24
#define INST99_H 8
// [100] indicator @ (60,102) 24x8
#define INST100_X 60
#define INST100_Y 102
#define INST100_W 24
#define INST100_H 8
// [101] indicator @ (58,103) 24x8
#define INST101_X 58
#define INST101_Y 103
#define INST101_W 24
#define INST101_H 8
// [102] indicator @ (56,104) 24x8
#define INST102_X 56
#define INST102_Y 104
#define INST102_W 24
#define INST102_H 8
// [103] indicator @ (64,88) 24x8
#define INST103_X 64
#define INST103_Y 88
#define INST103_W 24
#define INST103_H 8
// [104] indicator @ (62,89) 24x8
#define INST104_X 62
#define INST104_Y 89
#define INST104_W 24
#define INST104_H 8
// [105] indicator @ (60,90) 24x8
#define INST105_X 60
#define INST105_Y 90
#define INST105_W 24
#define INST105_H 8
// [106] indicator @ (58,91) 24x8
#define INST106_X 58
#define INST106_Y 91
#define INST106_W 24
#define INST106_H 8
// [107] indicator @ (56,92) 24x8
#define INST107_X 56
#define INST107_Y 92
#define INST107_W 24
#define INST107_H 8
// [108] indicator @ (64,76) 24x8
#define INST108_X 64
#define INST108_Y 76
#define INST108_W 24
#define INST108_H 8
// [109] indicator @ (62,77) 24x8
#define INST109_X 62
#define INST109_Y 77
#define INST109_W 24
#define INST109_H 8
// [110] indicator @ (60,78) 24x8
#define INST110_X 60
#define INST110_Y 78
#define INST110_W 24
#define INST110_H 8
// [111] indicator @ (58,79) 24x8
#define INST111_X 58
#define INST111_Y 79
#define INST111_W 24
#define INST111_H 8
// [112] indicator @ (56,80) 24x8
#define INST112_X 56
#define INST112_Y 80
#define INST112_W 24
#define INST112_H 8
// [113] indicator @ (64,64) 24x8
#define INST113_X 64
#define INST113_Y 64
#define INST113_W 24
#define INST113_H 8
// [114] indicator @ (62,65) 24x8
#define INST114_X 62
#define INST114_Y 65
#define INST114_W 24
#define INST114_H 8
// [115] indicator @ (60,66) 24x8
#define INST115_X 60
#define INST115_Y 66
#define INST115_W 24
#define INST115_H 8
// [116] indicator @ (58,67) 24x8
#define INST116_X 58
#define INST116_Y 67
#define INST116_W 24
#define INST116_H 8
// [117] indicator @ (56,68) 24x8
#define INST117_X 56
#define INST117_Y 68
#define INST117_W 24
#define INST117_H 8
// [118] indicator @ (64,52) 24x8
#define INST118_X 64
#define INST118_Y 52
#define INST118_W 24
#define INST118_H 8
// [119] indicator @ (62,53) 24x8
#define INST119_X 62
#define INST119_Y 53
#define INST119_W 24
#define INST119_H 8
// [120] indicator @ (60,54) 24x8
#define INST120_X 60
#define INST120_Y 54
#define INST120_W 24
#define INST120_H 8
// [121] indicator @ (58,55) 24x8
#define INST121_X 58
#define INST121_Y 55
#define INST121_W 24
#define INST121_H 8
// [122] indicator @ (56,56) 24x8
#define INST122_X 56
#define INST122_Y 56
#define INST122_W 24
#define INST122_H 8
// [123] indicator @ (64,40) 24x8
#define INST123_X 64
#define INST123_Y 40
#define INST123_W 24
#define INST123_H 8
// [124] indicator @ (62,41) 24x8
#define INST124_X 62
#define INST124_Y 41
#define INST124_W 24
#define INST124_H 8
// [125] indicator @ (60,42) 24x8
#define INST125_X 60
#define INST125_Y 42
#define INST125_W 24
#define INST125_H 8
// [126] indicator @ (58,43) 24x8
#define INST126_X 58
#define INST126_Y 43
#define INST126_W 24
#define INST126_H 8
// [127] indicator @ (56,44) 24x8
#define INST127_X 56
#define INST127_Y 44
#define INST127_W 24
#define INST127_H 8
// [128] static-text @ (49,158) 44x10
#define INST128_X 49
#define INST128_Y 158
#define INST128_W 44
#define INST128_H 10
// [129] static-text @ (48,157) 44x10
#define INST129_X 48
#define INST129_Y 157
#define INST129_W 44
#define INST129_H 10
// [130] shape-rectangle @ (114,24) 120x96
#define INST130_X 114
#define INST130_Y 24
#define INST130_W 120
#define INST130_H 96
// [131] shape-rectangle @ (113,25) 120x96
#define INST131_X 113
#define INST131_Y 25
#define INST131_W 120
#define INST131_H 96
// [132] shape-rectangle @ (112,26) 120x96
#define INST132_X 112
#define INST132_Y 26
#define INST132_W 120
#define INST132_H 96
// [133] shape-rectangle @ (111,27) 120x96
#define INST133_X 111
#define INST133_Y 27
#define INST133_W 120
#define INST133_H 96
// [134] shape-rectangle @ (110,28) 120x96
#define INST134_X 110
#define INST134_Y 28
#define INST134_W 120
#define INST134_H 96
// [135] shape-rectangle @ (109,29) 120x96
#define INST135_X 109
#define INST135_Y 29
#define INST135_W 120
#define INST135_H 96
// [136] shape-rectangle @ (108,30) 120x96
#define INST136_X 108
#define INST136_Y 30
#define INST136_W 120
#define INST136_H 96
// [137] shape-rectangle @ (107,31) 120x96
#define INST137_X 107
#define INST137_Y 31
#define INST137_W 120
#define INST137_H 96
// [138] shape-rectangle @ (106,32) 120x96
#define INST138_X 106
#define INST138_Y 32
#define INST138_W 120
#define INST138_H 96
// [139] shape-rectangle @ (105,33) 120x96
#define INST139_X 105
#define INST139_Y 33
#define INST139_W 120
#define INST139_H 96
// [140] shape-rectangle @ (104,34) 120x96
#define INST140_X 104
#define INST140_Y 34
#define INST140_W 120
#define INST140_H 96
// [141] artificial-horizon @ (108,38) 112x88
#define INST141_X 108
#define INST141_Y 38
#define INST141_W 112
#define INST141_H 88
// [142] heading-tape @ (108,3) 112x17
#define INST142_X 108
#define INST142_Y 3
#define INST142_W 112
#define INST142_H 17
// [143] shape-rectangle @ (109,137) 120x20
#define INST143_X 109
#define INST143_Y 137
#define INST143_W 120
#define INST143_H 20
// [144] shape-rectangle @ (108,138) 120x20
#define INST144_X 108
#define INST144_Y 138
#define INST144_W 120
#define INST144_H 20
// [145] shape-rectangle @ (107,139) 120x20
#define INST145_X 107
#define INST145_Y 139
#define INST145_W 120
#define INST145_H 20
// [146] shape-rectangle @ (106,140) 120x20
#define INST146_X 106
#define INST146_Y 140
#define INST146_W 120
#define INST146_H 20
// [147] shape-rectangle @ (105,141) 120x20
#define INST147_X 105
#define INST147_Y 141
#define INST147_W 120
#define INST147_H 20
// [148] shape-rectangle @ (104,142) 120x20
#define INST148_X 104
#define INST148_Y 142
#define INST148_W 120
#define INST148_H 20
// [149] mode-indicator @ (106,144) 116x16
#define INST149_X 106
#define INST149_Y 144
#define INST149_W 116
#define INST149_H 16
// [150] static-text @ (241,7) 76x10
#define INST150_X 241
#define INST150_Y 7
#define INST150_W 76
#define INST150_H 10
// [151] static-text @ (240,6) 76x10
#define INST151_X 240
#define INST151_Y 6
#define INST151_W 76
#define INST151_H 10
// [152] text-value @ (242,22) 76x26
#define INST152_X 242
#define INST152_Y 22
#define INST152_W 76
#define INST152_H 26
// [153] text-value @ (241,21) 76x26
#define INST153_X 241
#define INST153_Y 21
#define INST153_W 76
#define INST153_H 26
// [154] text-value @ (240,20) 76x26
#define INST154_X 240
#define INST154_Y 20
#define INST154_W 76
#define INST154_H 26
// [155] text-value @ (239,19) 76x26
#define INST155_X 239
#define INST155_Y 19
#define INST155_W 76
#define INST155_H 26
// [156] text-value @ (238,18) 76x26
#define INST156_X 238
#define INST156_Y 18
#define INST156_W 76
#define INST156_H 26
// [157] static-text @ (241,51) 76x10
#define INST157_X 241
#define INST157_Y 51
#define INST157_W 76
#define INST157_H 10
// [158] static-text @ (240,50) 76x10
#define INST158_X 240
#define INST158_Y 50
#define INST158_W 76
#define INST158_H 10
// [159] text-value @ (242,66) 76x26
#define INST159_X 242
#define INST159_Y 66
#define INST159_W 76
#define INST159_H 26
// [160] text-value @ (241,65) 76x26
#define INST160_X 241
#define INST160_Y 65
#define INST160_W 76
#define INST160_H 26
// [161] text-value @ (240,64) 76x26
#define INST161_X 240
#define INST161_Y 64
#define INST161_W 76
#define INST161_H 26
// [162] text-value @ (239,63) 76x26
#define INST162_X 239
#define INST162_Y 63
#define INST162_W 76
#define INST162_H 26
// [163] text-value @ (238,62) 76x26
#define INST163_X 238
#define INST163_Y 62
#define INST163_W 76
#define INST163_H 26
// [164] static-text @ (241,97) 76x10
#define INST164_X 241
#define INST164_Y 97
#define INST164_W 76
#define INST164_H 10
// [165] static-text @ (240,96) 76x10
#define INST165_X 240
#define INST165_Y 96
#define INST165_W 76
#define INST165_H 10
// [166] text-value @ (242,109) 74x18
#define INST166_X 242
#define INST166_Y 109
#define INST166_W 74
#define INST166_H 18
// [167] text-value @ (241,108) 74x18
#define INST167_X 241
#define INST167_Y 108
#define INST167_W 74
#define INST167_H 18
// [168] text-value @ (240,107) 74x18
#define INST168_X 240
#define INST168_Y 107
#define INST168_W 74
#define INST168_H 18
// [169] static-text @ (241,131) 76x10
#define INST169_X 241
#define INST169_Y 131
#define INST169_W 76
#define INST169_H 10
// [170] static-text @ (240,130) 76x10
#define INST170_X 240
#define INST170_Y 130
#define INST170_W 76
#define INST170_H 10
// [171] text-value @ (242,143) 74x18
#define INST171_X 242
#define INST171_Y 143
#define INST171_W 74
#define INST171_H 18
// [172] text-value @ (241,142) 74x18
#define INST172_X 241
#define INST172_Y 142
#define INST172_W 74
#define INST172_H 18
// [173] text-value @ (240,141) 74x18
#define INST173_X 240
#define INST173_Y 141
#define INST173_W 74
#define INST173_H 18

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
  draw_shape_rectangle_0(INST0_X, INST0_Y, INST0_W, INST0_H);
  draw_shape_rectangle_1(INST1_X, INST1_Y, INST1_W, INST1_H);
  draw_shape_rectangle_2(INST2_X, INST2_Y, INST2_W, INST2_H);
  draw_shape_rectangle_3(INST3_X, INST3_Y, INST3_W, INST3_H);
  draw_shape_rectangle_4(INST4_X, INST4_Y, INST4_W, INST4_H);
  draw_shape_rectangle_5(INST5_X, INST5_Y, INST5_W, INST5_H);
  draw_shape_rectangle_6(INST6_X, INST6_Y, INST6_W, INST6_H);
  draw_shape_rectangle_7(INST7_X, INST7_Y, INST7_W, INST7_H);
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
  draw_shape_line_26(INST26_X, INST26_Y, INST26_W, INST26_H);
  draw_shape_line_27(INST27_X, INST27_Y, INST27_W, INST27_H);
  draw_shape_line_28(INST28_X, INST28_Y, INST28_W, INST28_H);
  draw_shape_line_29(INST29_X, INST29_Y, INST29_W, INST29_H);
  draw_shape_line_30(INST30_X, INST30_Y, INST30_W, INST30_H);
  draw_shape_line_31(INST31_X, INST31_Y, INST31_W, INST31_H);
  draw_shape_line_32(INST32_X, INST32_Y, INST32_W, INST32_H);
  draw_shape_line_33(INST33_X, INST33_Y, INST33_W, INST33_H);
  draw_shape_rectangle_34(INST34_X, INST34_Y, INST34_W, INST34_H);
  draw_indicator_35(INST35_X, INST35_Y, INST35_W, INST35_H);
  draw_indicator_36(INST36_X, INST36_Y, INST36_W, INST36_H);
  draw_indicator_37(INST37_X, INST37_Y, INST37_W, INST37_H);
  draw_indicator_38(INST38_X, INST38_Y, INST38_W, INST38_H);
  draw_indicator_39(INST39_X, INST39_Y, INST39_W, INST39_H);
  draw_indicator_40(INST40_X, INST40_Y, INST40_W, INST40_H);
  draw_indicator_41(INST41_X, INST41_Y, INST41_W, INST41_H);
  draw_indicator_42(INST42_X, INST42_Y, INST42_W, INST42_H);
  draw_indicator_43(INST43_X, INST43_Y, INST43_W, INST43_H);
  draw_indicator_44(INST44_X, INST44_Y, INST44_W, INST44_H);
  draw_indicator_45(INST45_X, INST45_Y, INST45_W, INST45_H);
  draw_indicator_46(INST46_X, INST46_Y, INST46_W, INST46_H);
  draw_indicator_47(INST47_X, INST47_Y, INST47_W, INST47_H);
  draw_indicator_48(INST48_X, INST48_Y, INST48_W, INST48_H);
  draw_indicator_49(INST49_X, INST49_Y, INST49_W, INST49_H);
  draw_indicator_50(INST50_X, INST50_Y, INST50_W, INST50_H);
  draw_indicator_51(INST51_X, INST51_Y, INST51_W, INST51_H);
  draw_indicator_52(INST52_X, INST52_Y, INST52_W, INST52_H);
  draw_indicator_53(INST53_X, INST53_Y, INST53_W, INST53_H);
  draw_indicator_54(INST54_X, INST54_Y, INST54_W, INST54_H);
  draw_indicator_55(INST55_X, INST55_Y, INST55_W, INST55_H);
  draw_indicator_56(INST56_X, INST56_Y, INST56_W, INST56_H);
  draw_indicator_57(INST57_X, INST57_Y, INST57_W, INST57_H);
  draw_indicator_58(INST58_X, INST58_Y, INST58_W, INST58_H);
  draw_indicator_59(INST59_X, INST59_Y, INST59_W, INST59_H);
  draw_indicator_60(INST60_X, INST60_Y, INST60_W, INST60_H);
  draw_indicator_61(INST61_X, INST61_Y, INST61_W, INST61_H);
  draw_indicator_62(INST62_X, INST62_Y, INST62_W, INST62_H);
  draw_indicator_63(INST63_X, INST63_Y, INST63_W, INST63_H);
  draw_indicator_64(INST64_X, INST64_Y, INST64_W, INST64_H);
  draw_indicator_65(INST65_X, INST65_Y, INST65_W, INST65_H);
  draw_indicator_66(INST66_X, INST66_Y, INST66_W, INST66_H);
  draw_indicator_67(INST67_X, INST67_Y, INST67_W, INST67_H);
  draw_indicator_68(INST68_X, INST68_Y, INST68_W, INST68_H);
  draw_indicator_69(INST69_X, INST69_Y, INST69_W, INST69_H);
  draw_indicator_70(INST70_X, INST70_Y, INST70_W, INST70_H);
  draw_indicator_71(INST71_X, INST71_Y, INST71_W, INST71_H);
  draw_indicator_72(INST72_X, INST72_Y, INST72_W, INST72_H);
  draw_indicator_73(INST73_X, INST73_Y, INST73_W, INST73_H);
  draw_indicator_74(INST74_X, INST74_Y, INST74_W, INST74_H);
  draw_indicator_75(INST75_X, INST75_Y, INST75_W, INST75_H);
  draw_indicator_76(INST76_X, INST76_Y, INST76_W, INST76_H);
  draw_indicator_77(INST77_X, INST77_Y, INST77_W, INST77_H);
  draw_indicator_78(INST78_X, INST78_Y, INST78_W, INST78_H);
  draw_indicator_79(INST79_X, INST79_Y, INST79_W, INST79_H);
  draw_static_text_80(INST80_X, INST80_Y, INST80_W, INST80_H);
  draw_static_text_81(INST81_X, INST81_Y, INST81_W, INST81_H);
  draw_shape_rectangle_82(INST82_X, INST82_Y, INST82_W, INST82_H);
  draw_indicator_83(INST83_X, INST83_Y, INST83_W, INST83_H);
  draw_indicator_84(INST84_X, INST84_Y, INST84_W, INST84_H);
  draw_indicator_85(INST85_X, INST85_Y, INST85_W, INST85_H);
  draw_indicator_86(INST86_X, INST86_Y, INST86_W, INST86_H);
  draw_indicator_87(INST87_X, INST87_Y, INST87_W, INST87_H);
  draw_indicator_88(INST88_X, INST88_Y, INST88_W, INST88_H);
  draw_indicator_89(INST89_X, INST89_Y, INST89_W, INST89_H);
  draw_indicator_90(INST90_X, INST90_Y, INST90_W, INST90_H);
  draw_indicator_91(INST91_X, INST91_Y, INST91_W, INST91_H);
  draw_indicator_92(INST92_X, INST92_Y, INST92_W, INST92_H);
  draw_indicator_93(INST93_X, INST93_Y, INST93_W, INST93_H);
  draw_indicator_94(INST94_X, INST94_Y, INST94_W, INST94_H);
  draw_indicator_95(INST95_X, INST95_Y, INST95_W, INST95_H);
  draw_indicator_96(INST96_X, INST96_Y, INST96_W, INST96_H);
  draw_indicator_97(INST97_X, INST97_Y, INST97_W, INST97_H);
  draw_indicator_98(INST98_X, INST98_Y, INST98_W, INST98_H);
  draw_indicator_99(INST99_X, INST99_Y, INST99_W, INST99_H);
  draw_indicator_100(INST100_X, INST100_Y, INST100_W, INST100_H);
  draw_indicator_101(INST101_X, INST101_Y, INST101_W, INST101_H);
  draw_indicator_102(INST102_X, INST102_Y, INST102_W, INST102_H);
  draw_indicator_103(INST103_X, INST103_Y, INST103_W, INST103_H);
  draw_indicator_104(INST104_X, INST104_Y, INST104_W, INST104_H);
  draw_indicator_105(INST105_X, INST105_Y, INST105_W, INST105_H);
  draw_indicator_106(INST106_X, INST106_Y, INST106_W, INST106_H);
  draw_indicator_107(INST107_X, INST107_Y, INST107_W, INST107_H);
  draw_indicator_108(INST108_X, INST108_Y, INST108_W, INST108_H);
  draw_indicator_109(INST109_X, INST109_Y, INST109_W, INST109_H);
  draw_indicator_110(INST110_X, INST110_Y, INST110_W, INST110_H);
  draw_indicator_111(INST111_X, INST111_Y, INST111_W, INST111_H);
  draw_indicator_112(INST112_X, INST112_Y, INST112_W, INST112_H);
  draw_indicator_113(INST113_X, INST113_Y, INST113_W, INST113_H);
  draw_indicator_114(INST114_X, INST114_Y, INST114_W, INST114_H);
  draw_indicator_115(INST115_X, INST115_Y, INST115_W, INST115_H);
  draw_indicator_116(INST116_X, INST116_Y, INST116_W, INST116_H);
  draw_indicator_117(INST117_X, INST117_Y, INST117_W, INST117_H);
  draw_indicator_118(INST118_X, INST118_Y, INST118_W, INST118_H);
  draw_indicator_119(INST119_X, INST119_Y, INST119_W, INST119_H);
  draw_indicator_120(INST120_X, INST120_Y, INST120_W, INST120_H);
  draw_indicator_121(INST121_X, INST121_Y, INST121_W, INST121_H);
  draw_indicator_122(INST122_X, INST122_Y, INST122_W, INST122_H);
  draw_indicator_123(INST123_X, INST123_Y, INST123_W, INST123_H);
  draw_indicator_124(INST124_X, INST124_Y, INST124_W, INST124_H);
  draw_indicator_125(INST125_X, INST125_Y, INST125_W, INST125_H);
  draw_indicator_126(INST126_X, INST126_Y, INST126_W, INST126_H);
  draw_indicator_127(INST127_X, INST127_Y, INST127_W, INST127_H);
  draw_static_text_128(INST128_X, INST128_Y, INST128_W, INST128_H);
  draw_static_text_129(INST129_X, INST129_Y, INST129_W, INST129_H);
  draw_shape_rectangle_130(INST130_X, INST130_Y, INST130_W, INST130_H);
  draw_shape_rectangle_131(INST131_X, INST131_Y, INST131_W, INST131_H);
  draw_shape_rectangle_132(INST132_X, INST132_Y, INST132_W, INST132_H);
  draw_shape_rectangle_133(INST133_X, INST133_Y, INST133_W, INST133_H);
  draw_shape_rectangle_134(INST134_X, INST134_Y, INST134_W, INST134_H);
  draw_shape_rectangle_135(INST135_X, INST135_Y, INST135_W, INST135_H);
  draw_shape_rectangle_136(INST136_X, INST136_Y, INST136_W, INST136_H);
  draw_shape_rectangle_137(INST137_X, INST137_Y, INST137_W, INST137_H);
  draw_shape_rectangle_138(INST138_X, INST138_Y, INST138_W, INST138_H);
  draw_shape_rectangle_139(INST139_X, INST139_Y, INST139_W, INST139_H);
  draw_shape_rectangle_140(INST140_X, INST140_Y, INST140_W, INST140_H);
  draw_artificial_horizon_141(INST141_X, INST141_Y, INST141_W, INST141_H);
  draw_heading_tape_142(INST142_X, INST142_Y, INST142_W, INST142_H);
  draw_shape_rectangle_143(INST143_X, INST143_Y, INST143_W, INST143_H);
  draw_shape_rectangle_144(INST144_X, INST144_Y, INST144_W, INST144_H);
  draw_shape_rectangle_145(INST145_X, INST145_Y, INST145_W, INST145_H);
  draw_shape_rectangle_146(INST146_X, INST146_Y, INST146_W, INST146_H);
  draw_shape_rectangle_147(INST147_X, INST147_Y, INST147_W, INST147_H);
  draw_shape_rectangle_148(INST148_X, INST148_Y, INST148_W, INST148_H);
  draw_mode_indicator_149(INST149_X, INST149_Y, INST149_W, INST149_H);
  draw_static_text_150(INST150_X, INST150_Y, INST150_W, INST150_H);
  draw_static_text_151(INST151_X, INST151_Y, INST151_W, INST151_H);
  draw_text_value_152(INST152_X, INST152_Y, INST152_W, INST152_H);
  draw_text_value_153(INST153_X, INST153_Y, INST153_W, INST153_H);
  draw_text_value_154(INST154_X, INST154_Y, INST154_W, INST154_H);
  draw_text_value_155(INST155_X, INST155_Y, INST155_W, INST155_H);
  draw_text_value_156(INST156_X, INST156_Y, INST156_W, INST156_H);
  draw_static_text_157(INST157_X, INST157_Y, INST157_W, INST157_H);
  draw_static_text_158(INST158_X, INST158_Y, INST158_W, INST158_H);
  draw_text_value_159(INST159_X, INST159_Y, INST159_W, INST159_H);
  draw_text_value_160(INST160_X, INST160_Y, INST160_W, INST160_H);
  draw_text_value_161(INST161_X, INST161_Y, INST161_W, INST161_H);
  draw_text_value_162(INST162_X, INST162_Y, INST162_W, INST162_H);
  draw_text_value_163(INST163_X, INST163_Y, INST163_W, INST163_H);
  draw_static_text_164(INST164_X, INST164_Y, INST164_W, INST164_H);
  draw_static_text_165(INST165_X, INST165_Y, INST165_W, INST165_H);
  draw_text_value_166(INST166_X, INST166_Y, INST166_W, INST166_H);
  draw_text_value_167(INST167_X, INST167_Y, INST167_W, INST167_H);
  draw_text_value_168(INST168_X, INST168_Y, INST168_W, INST168_H);
  draw_static_text_169(INST169_X, INST169_Y, INST169_W, INST169_H);
  draw_static_text_170(INST170_X, INST170_Y, INST170_W, INST170_H);
  draw_text_value_171(INST171_X, INST171_Y, INST171_W, INST171_H);
  draw_text_value_172(INST172_X, INST172_Y, INST172_W, INST172_H);
  draw_text_value_173(INST173_X, INST173_Y, INST173_W, INST173_H);
  if (showNoData()) drawTxt("NO DATA", 16, 320/2, 170/2, 1, 1, 0xFFFF, 0xC000, 8, 4);
  pushFrame(fb.getBuffer());
}

// ============================================================
// Section 9 : Per-instrument draw functions
// ============================================================
// ---- shape-rectangle #6:  ----
void draw_shape_rectangle_0(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0844;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #7:  ----
void draw_shape_rectangle_1(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x1046;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #8:  ----
void draw_shape_rectangle_2(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2067;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #9:  ----
void draw_shape_rectangle_3(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2869;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #10:  ----
void draw_shape_rectangle_4(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x308A;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #11:  ----
void draw_shape_rectangle_5(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x408C;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #12:  ----
void draw_shape_rectangle_6(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x48AE;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #13:  ----
void draw_shape_rectangle_7(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x1047;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-line #14:  ----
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
  uint16_t lineColor  = 0x58F3;
  uint16_t ladderColor= 0x58F3;
  uint16_t ladderColorUp   = 0x58F3;
  uint16_t ladderColorDown = 0x58F3;
  uint16_t ladderLineColorUp   = 0x58F3;
  uint16_t ladderLineColorDown = 0x58F3;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x58F3;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #15:  ----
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
  uint16_t lineColor  = 0x6914;
  uint16_t ladderColor= 0x6914;
  uint16_t ladderColorUp   = 0x6914;
  uint16_t ladderColorDown = 0x6914;
  uint16_t ladderLineColorUp   = 0x6914;
  uint16_t ladderLineColorDown = 0x6914;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x6914;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #16:  ----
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
  uint16_t lineColor  = 0x7935;
  uint16_t ladderColor= 0x7935;
  uint16_t ladderColorUp   = 0x7935;
  uint16_t ladderColorDown = 0x7935;
  uint16_t ladderLineColorUp   = 0x7935;
  uint16_t ladderLineColorDown = 0x7935;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x7935;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #17:  ----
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
  uint16_t lineColor  = 0x8955;
  uint16_t ladderColor= 0x8955;
  uint16_t ladderColorUp   = 0x8955;
  uint16_t ladderColorDown = 0x8955;
  uint16_t ladderLineColorUp   = 0x8955;
  uint16_t ladderLineColorDown = 0x8955;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8955;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #18:  ----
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
  uint16_t lineColor  = 0x9976;
  uint16_t ladderColor= 0x9976;
  uint16_t ladderColorUp   = 0x9976;
  uint16_t ladderColorDown = 0x9976;
  uint16_t ladderLineColorUp   = 0x9976;
  uint16_t ladderLineColorDown = 0x9976;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x9976;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #19:  ----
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
  uint16_t lineColor  = 0xA997;
  uint16_t ladderColor= 0xA997;
  uint16_t ladderColorUp   = 0xA997;
  uint16_t ladderColorDown = 0xA997;
  uint16_t ladderLineColorUp   = 0xA997;
  uint16_t ladderLineColorDown = 0xA997;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xA997;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #20:  ----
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
  uint16_t lineColor  = 0xB9B8;
  uint16_t ladderColor= 0xB9B8;
  uint16_t ladderColorUp   = 0xB9B8;
  uint16_t ladderColorDown = 0xB9B8;
  uint16_t ladderLineColorUp   = 0xB9B8;
  uint16_t ladderLineColorDown = 0xB9B8;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB9B8;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #21:  ----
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
  uint16_t lineColor  = 0xC9D9;
  uint16_t ladderColor= 0xC9D9;
  uint16_t ladderColorUp   = 0xC9D9;
  uint16_t ladderColorDown = 0xC9D9;
  uint16_t ladderLineColorUp   = 0xC9D9;
  uint16_t ladderLineColorDown = 0xC9D9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC9D9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #22:  ----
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
  uint16_t lineColor  = 0xE1FA;
  uint16_t ladderColor= 0xE1FA;
  uint16_t ladderColorUp   = 0xE1FA;
  uint16_t ladderColorDown = 0xE1FA;
  uint16_t ladderLineColorUp   = 0xE1FA;
  uint16_t ladderLineColorDown = 0xE1FA;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xE1FA;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #23:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #24:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #25:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #26:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #27:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #28:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #29:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #30:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #31:  ----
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #32:  ----
void draw_shape_line_26(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #33:  ----
void draw_shape_line_27(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #34:  ----
void draw_shape_line_28(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #35:  ----
void draw_shape_line_29(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #36:  ----
void draw_shape_line_30(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #37:  ----
void draw_shape_line_31(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #38:  ----
void draw_shape_line_32(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #39:  ----
void draw_shape_line_33(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8977;
  uint16_t ladderColor= 0x8977;
  uint16_t ladderColorUp   = 0x8977;
  uint16_t ladderColorDown = 0x8977;
  uint16_t ladderLineColorUp   = 0x8977;
  uint16_t ladderLineColorDown = 0x8977;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8977;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-rectangle #40:  ----
void draw_shape_rectangle_34(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0001;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- indicator #41:  ----
void draw_indicator_35(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x120B : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #42:  ----
void draw_indicator_36(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x12EE : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #43:  ----
void draw_indicator_37(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x13B2 : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #44:  ----
void draw_indicator_38(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x1C95 : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #45:  ----
void draw_indicator_39(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x1413;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x273F : 0x09AA;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #46:  ----
void draw_indicator_40(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x120B : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #47:  ----
void draw_indicator_41(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x12EE : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #48:  ----
void draw_indicator_42(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x13B2 : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #49:  ----
void draw_indicator_43(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x1C95 : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #50:  ----
void draw_indicator_44(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x1413;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x273F : 0x09AA;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #51:  ----
void draw_indicator_45(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x120B : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #52:  ----
void draw_indicator_46(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x12EE : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #53:  ----
void draw_indicator_47(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x13B2 : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #54:  ----
void draw_indicator_48(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x1C95 : 0x0927;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #55:  ----
void draw_indicator_49(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x1413;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x273F : 0x09AA;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #56:  ----
void draw_indicator_50(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x194B : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #57:  ----
void draw_indicator_51(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x19CE : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #58:  ----
void draw_indicator_52(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x2252 : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #59:  ----
void draw_indicator_53(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x2AD5 : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #60:  ----
void draw_indicator_54(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x2273;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x3C5F : 0x110A;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #61:  ----
void draw_indicator_55(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x194B : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #62:  ----
void draw_indicator_56(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x19CE : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #63:  ----
void draw_indicator_57(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x2252 : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #64:  ----
void draw_indicator_58(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x2AD5 : 0x10A7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #65:  ----
void draw_indicator_59(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x2273;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x3C5F : 0x110A;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #66:  ----
void draw_indicator_60(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x28EB : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #67:  ----
void draw_indicator_61(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x392E : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #68:  ----
void draw_indicator_62(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x4992 : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #69:  ----
void draw_indicator_63(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x59D5 : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #70:  ----
void draw_indicator_64(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x51B3;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x8AFF : 0x20AA;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #71:  ----
void draw_indicator_65(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x28EB : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #72:  ----
void draw_indicator_66(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x392E : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #73:  ----
void draw_indicator_67(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x4992 : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #74:  ----
void draw_indicator_68(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x59D5 : 0x1887;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #75:  ----
void draw_indicator_69(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x51B3;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x8AFF : 0x20AA;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #76:  ----
void draw_indicator_70(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x4867 : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #77:  ----
void draw_indicator_71(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x68A9 : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #78:  ----
void draw_indicator_72(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x80CA : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #79:  ----
void draw_indicator_73(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0xA0EC : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #80:  ----
void draw_indicator_74(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x90CB;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0xF971 : 0x4066;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #81:  ----
void draw_indicator_75(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x4867 : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #82:  ----
void draw_indicator_76(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x68A9 : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #83:  ----
void draw_indicator_77(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x80CA : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #84:  ----
void draw_indicator_78(int x, int y, int w, int h) {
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0xA0EC : 0x2845;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #85:  ----
void draw_indicator_79(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x90CB;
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
  float _val = mav.throttle;
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0xF971 : 0x4066;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- static-text #86:  ----
void draw_static_text_80(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x2124;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2124;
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
  drawTxt("THR", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #87:  ----
void draw_static_text_81(int x, int y, int w, int h) {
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


  // --- Static text ---
  ;
  drawTxt("THR", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #88:  ----
void draw_shape_rectangle_82(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0001;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- indicator #89:  ----
void draw_indicator_83(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x4885 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #90:  ----
void draw_indicator_84(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x68C6 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #91:  ----
void draw_indicator_85(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0x8106 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #92:  ----
void draw_indicator_86(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0xA127 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #93:  ----
void draw_indicator_87(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x9107;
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
  bool _cond = !isnan(_val) && (_val > 5.6000f);
  uint16_t _indColor = _cond ? 0xF9C9 : 0x4085;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #94:  ----
void draw_indicator_88(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x4885 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #95:  ----
void draw_indicator_89(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x68C6 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #96:  ----
void draw_indicator_90(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0x8106 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #97:  ----
void draw_indicator_91(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0xA127 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #98:  ----
void draw_indicator_92(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x9107;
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
  bool _cond = !isnan(_val) && (_val > 16.7000f);
  uint16_t _indColor = _cond ? 0xF9C9 : 0x4085;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #99:  ----
void draw_indicator_93(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x4885 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #100:  ----
void draw_indicator_94(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x68C6 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #101:  ----
void draw_indicator_95(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0x8106 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #102:  ----
void draw_indicator_96(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0xA127 : 0x2864;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #103:  ----
void draw_indicator_97(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x9107;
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
  bool _cond = !isnan(_val) && (_val > 27.8000f);
  uint16_t _indColor = _cond ? 0xF9C9 : 0x4085;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #104:  ----
void draw_indicator_98(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x4963 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #105:  ----
void draw_indicator_99(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x6A03 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #106:  ----
void draw_indicator_100(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0x8283 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #107:  ----
void draw_indicator_101(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0xA323 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #108:  ----
void draw_indicator_102(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x92C3;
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
  bool _cond = !isnan(_val) && (_val > 38.9000f);
  uint16_t _indColor = _cond ? 0xFCE3 : 0x4123;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #109:  ----
void draw_indicator_103(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x4963 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #110:  ----
void draw_indicator_104(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x6A03 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #111:  ----
void draw_indicator_105(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0x8283 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #112:  ----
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
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0xA323 : 0x28C3;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #113:  ----
void draw_indicator_107(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x92C3;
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
  bool _cond = !isnan(_val) && (_val > 50.0000f);
  uint16_t _indColor = _cond ? 0xFCE3 : 0x4123;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #114:  ----
void draw_indicator_108(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x4A05 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #115:  ----
void draw_indicator_109(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x6AC6 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #116:  ----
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
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0x83A6 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #117:  ----
void draw_indicator_111(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0xA467 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #118:  ----
void draw_indicator_112(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x93E7;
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
  bool _cond = !isnan(_val) && (_val > 61.1000f);
  uint16_t _indColor = _cond ? 0xFF09 : 0x41A5;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #119:  ----
void draw_indicator_113(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x4A05 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #120:  ----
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
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x6AC6 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #121:  ----
void draw_indicator_115(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0x83A6 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #122:  ----
void draw_indicator_116(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0xA467 : 0x2904;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #123:  ----
void draw_indicator_117(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x93E7;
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
  bool _cond = !isnan(_val) && (_val > 72.2000f);
  uint16_t _indColor = _cond ? 0xFF09 : 0x41A5;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #124:  ----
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
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x1A48 : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #125:  ----
void draw_indicator_119(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x232A : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #126:  ----
void draw_indicator_120(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x2C2C : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #127:  ----
void draw_indicator_121(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x350E : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #128:  ----
void draw_indicator_122(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x2C6C;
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
  bool _cond = !isnan(_val) && (_val > 83.3000f);
  uint16_t _indColor = _cond ? 0x4FF4 : 0x19C7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- indicator #129:  ----
void draw_indicator_123(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x1A48 : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #130:  ----
void draw_indicator_124(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x232A : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #131:  ----
void draw_indicator_125(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x2C2C : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #132:  ----
void draw_indicator_126(int x, int y, int w, int h) {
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
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x350E : 0x1126;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- indicator #133:  ----
void draw_indicator_127(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x2C6C;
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
  bool _cond = !isnan(_val) && (_val > 94.4000f);
  uint16_t _indColor = _cond ? 0x4FF4 : 0x19C7;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, _indColor);
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
}

// ---- static-text #134:  ----
void draw_static_text_128(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x2124;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2124;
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
  drawTxt("BAT", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #135:  ----
void draw_static_text_129(int x, int y, int w, int h) {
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


  // --- Static text ---
  ;
  drawTxt("BAT", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #136:  ----
void draw_shape_rectangle_130(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x48C8;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #137:  ----
void draw_shape_rectangle_131(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x50C9;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #138:  ----
void draw_shape_rectangle_132(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x58EA;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #139:  ----
void draw_shape_rectangle_133(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x610A;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #140:  ----
void draw_shape_rectangle_134(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x710B;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #141:  ----
void draw_shape_rectangle_135(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x792C;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #142:  ----
void draw_shape_rectangle_136(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x814D;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #143:  ----
void draw_shape_rectangle_137(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x894E;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #144:  ----
void draw_shape_rectangle_138(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x916F;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #145:  ----
void draw_shape_rectangle_139(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x9990;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #146:  ----
void draw_shape_rectangle_140(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0001;
  uint16_t outlineColor = 0xFCDC;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- artificial-horizon #147: ATTITUDE.roll ----
void draw_artificial_horizon_141(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x2DDF;
  uint16_t borderColor = 0x0001;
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
  uint16_t gndColor   = 0xFAC9;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFF09;


  // --- Artificial Horizon (attitude indicator) ---
  // roll/pitch are already in DEGREES (converted from MAVLink radians on decode).
  float rollRaw = mav.roll, roll = nz(rollRaw);
  float pitchRaw = mav.pitch, pitch = nz(pitchRaw);
  bool isRect = true;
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
  if (false) {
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
  if (false && refColor != C_TRANSPARENT) {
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
    if (isRect) { for (int bi=0;bi<1;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor); }
    else        { for (int bi=0;bi<1;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor); }
  }
  if (isnan(rollRaw) || isnan(pitchRaw)) {
    int d = r*0.7f;
    thickLine(cx-d, cy-d, cx+d, cy+d, 3, 0xF986);
    thickLine(cx+d, cy-d, cx-d, cy+d, 3, 0xF986);
  }
}

// ---- heading-tape #148: VFR_HUD.heading ----
void draw_heading_tape_142(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x0844;
  uint16_t borderColor = 0xFA7B;
  uint16_t ptrColor    = 0xFF09;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xFA7B;
  uint16_t labelColor  = 0xFFFF;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xFF09;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xFA7B;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t northColor = 0xFAEB;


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
    drawTxt(hbuf, vPx, midX + (0), fl(y + h - bh - 1) + bh/2 + (0), 1, 1, 0x0844);
  }
}

// ---- shape-rectangle #149:  ----
void draw_shape_rectangle_143(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0A29;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #150:  ----
void draw_shape_rectangle_144(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0AAB;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #151:  ----
void draw_shape_rectangle_145(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0B2E;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #152:  ----
void draw_shape_rectangle_146(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x13B0;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #153:  ----
void draw_shape_rectangle_147(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x1432;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #154:  ----
void draw_shape_rectangle_148(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x1045;
  uint16_t outlineColor = 0x8FBF;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 1, y + 1, w - 2, h - 2, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<1;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- mode-indicator #155: HEARTBEAT.custom_mode ----
void draw_mode_indicator_149(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFF09;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFF09;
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
  drawTxt(modeName, 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #156:  ----
void draw_static_text_150(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x2124;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2124;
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
  drawTxt("SPEED", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #157:  ----
void draw_static_text_151(int x, int y, int w, int h) {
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


  // --- Static text ---
  ;
  drawTxt("SPEED", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #158: VFR_HUD.groundspeed ----
void draw_text_value_152(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x1379;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x1379;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x1379;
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


  // --- Text value ---
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #159: VFR_HUD.groundspeed ----
void draw_text_value_153(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x13B9;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x13B9;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x13B9;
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


  // --- Text value ---
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #160: VFR_HUD.groundspeed ----
void draw_text_value_154(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x13DA;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x13DA;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x13DA;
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


  // --- Text value ---
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #161: VFR_HUD.groundspeed ----
void draw_text_value_155(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x13FA;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x13FA;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x13FA;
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


  // --- Text value ---
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #162: VFR_HUD.groundspeed ----
void draw_text_value_156(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x273F;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x273F;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x273F;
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


  // --- Text value ---
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #163:  ----
void draw_static_text_157(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x2124;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2124;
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
  drawTxt("ALTITUDE", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #164:  ----
void draw_static_text_158(int x, int y, int w, int h) {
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


  // --- Static text ---
  ;
  drawTxt("ALTITUDE", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #165: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_159(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xD3A3;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xD3A3;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xD3A3;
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


  // --- Text value ---
  float valRaw = mav.relAlt, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #166: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_160(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xDBC3;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xDBC3;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xDBC3;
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


  // --- Text value ---
  float valRaw = mav.relAlt, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #167: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_161(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xDBE3;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xDBE3;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xDBE3;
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


  // --- Text value ---
  float valRaw = mav.relAlt, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #168: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_162(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xDC04;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xDC04;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xDC04;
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


  // --- Text value ---
  float valRaw = mav.relAlt, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #169: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_163(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFF09;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFF09;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFF09;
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


  // --- Text value ---
  float valRaw = mav.relAlt, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 24.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #170:  ----
void draw_static_text_164(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x2124;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2124;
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
  drawTxt("CLIMB", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #171:  ----
void draw_static_text_165(int x, int y, int w, int h) {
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


  // --- Static text ---
  ;
  drawTxt("CLIMB", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #172: VFR_HUD.climb ----
void draw_text_value_166(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x5989;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x5989;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x5989;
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


  // --- Text value ---
  float valRaw = mav.climb, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #173: VFR_HUD.climb ----
void draw_text_value_167(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x61AA;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x61AA;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x61AA;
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


  // --- Text value ---
  float valRaw = mav.climb, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #174: VFR_HUD.climb ----
void draw_text_value_168(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFC5B;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFC5B;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFC5B;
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


  // --- Text value ---
  float valRaw = mav.climb, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #175:  ----
void draw_static_text_169(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x2124;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2124;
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
  drawTxt("VOLTS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #176:  ----
void draw_static_text_170(int x, int y, int w, int h) {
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


  // --- Static text ---
  ;
  drawTxt("VOLTS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- text-value #177: SYS_STATUS.voltage ----
void draw_text_value_171(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x2AC8;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x2AC8;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x2AC8;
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


  // --- Text value ---
  float valRaw = mav.voltage, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #178: SYS_STATUS.voltage ----
void draw_text_value_172(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x3329;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x3329;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x3329;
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


  // --- Text value ---
  float valRaw = mav.voltage, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- text-value #179: SYS_STATUS.voltage ----
void draw_text_value_173(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x7FF7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x7FF7;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0x7FF7;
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


  // --- Text value ---
  float valRaw = mav.voltage, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}


// ============================================================
// End of generated code - AvionixForge
// ============================================================
