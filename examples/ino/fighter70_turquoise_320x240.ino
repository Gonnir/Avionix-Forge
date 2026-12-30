// ============================================================
// AvionixForge - Generated Instrument Cluster Code
// ------------------------------------------------------------
// Panel       : ILI9341
// Effective   : 320 x 240 px
// Color depth : 16-bit RGB565
// Rotation    : 0 deg  (setRotation = 1)
// Instruments : 323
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
#include <Adafruit_ILI9341.h>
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
#define SCREEN_W 320
#define SCREEN_H 240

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

Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC, TFT_RST);

// ------------------------------------------------------------
// Off-screen framebuffer (double buffering)
// ------------------------------------------------------------
// All drawing goes into RAM, then one bulk transfer pushes the finished
// frame - or rather the parts of it that changed. This removes flicker entirely
// and means a primitive costs a memory write instead of an SPI transaction.
//   320 x 240 @ 16bpp = 150.0 KB of 264 KB SRAM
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

#define C_BG      0x2CF3  // canvas background (#2f9c98)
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

#define ATT_MAX_R 43
// ---- Attitude Sphere: a globe that turns with yaw, pitch and roll ----
struct AttSphere {
  int r, H, R, strip, vCh;              // globe, yaw ring, outer ring, height of the values
  bool yawRing, ladder, rollScale;
  uint16_t yawC, yawDim, northC, pitchC, rollC, ringC, refC, labelC;
  float valuePx; int valueDX, valueDY;
  void drawYawRing(int cx, int cy, const float* Rt, const float* F, float yaw, bool front) const;
  void draw(int x, int y, int w, int h, float yawRaw, float pitchRaw, float rollRaw, const uint16_t* pal) const;
};
#define ATT_LEVELS 12   // shades from the dark side to the highlight
static inline int attIsqrt(uint32_t v) {
  uint32_t res = 0, bit = 1UL << 30;
  while (bit > v) bit >>= 2;
  while (bit) { if (v >= res + bit) { v -= res + bit; res = (res >> 1) + bit; } else res >>= 1; bit >>= 2; }
  return (int)res;
}
static uint8_t attRow[2*ATT_MAX_R + 1];
static int16_t attDepth[ATT_MAX_R + 2];
// Whole numbers only; M holds north, east and up in 1/4096. pal: 6 x ATT_LEVELS
// colours (sky, ground, grid on sky, grid on ground, horizon, north).
void HOT attSphereBody(int cx, int cy, int r, const int32_t* M, const uint16_t* pal) {
  const int32_t s30 = r*32768L, s60 = r*56756L, s75 = r*63303L;
  const int32_t KL = (ATT_LEVELS*256 + (r >> 1)) / r, KD = 32768 / r;
  int32_t lw[9];
  for (int i = 0; i < 9; i++) lw[i] = 16 * (r < 40 ? 45875L : 58982L) / max(2*i + 1, 9);
  for (int dy = -r; dy <= r; dy++) {
    const int32_t rem = r*r - dy*dy;
    const int half = attIsqrt(rem);
    int32_t dz = attIsqrt((uint32_t)rem * 256);       // depth, 1/16 pixel
    const int32_t n0 = dy*M[1]*16, e0 = dy*M[4]*16, u0 = dy*M[7]*16, l0 = dy*-2150L*16;
    for (int odd = 0; odd < 2; odd++) for (int dx = odd; dx <= half; dx += 2) {
      if (odd) {                                      // between two equal pixels: the same
        uint8_t *a = attRow + r + dx, *b = attRow + r - dx;
        if (dx < half && a[-1] == a[1] && b[-1] == b[1]) { *a = a[1]; *b = b[1]; continue; }
        dz = (attDepth[dx-1] + (dx < half ? attDepth[dx+1] : 0)) >> 1;
      }
      if (dx) {                                       // square root from the neighbour's (Newton)
        const int32_t t = (rem - dx*dx) * 256;
        if (dz < 1) dz = 1;
        dz = (dz + t/dz) >> 1;
        if (dz < r*8) { if (dz < 1) dz = 1; dz = (dz + t/dz) >> 1; }
      }
      if (!odd) attDepth[dx] = dz;
      const int32_t nz = n0 + dz*M[2], ez = e0 + dz*M[5], uz = u0 + dz*M[8], lz = l0 + dz*2990;
      const int32_t wi = (dz*KD) >> 16, w = lw[wi > 8 ? 8 : wi];
      for (int side = dx ? -1 : 1; side <= 1; side += 2) {
        const int32_t d = side*dx*16, n = nz + d*M[0], e = ez + d*M[3], u = uz + d*M[6], a = u < 0 ? -u : u;
        int k = u < 0 ? 1 : 0;
        if (a < w) k = 4;
        else if (abs(a - s30) < w || abs(a - s60) < (w >> 1)) k += 2;
        else if (a < s75) {
          int32_t p = n < 0 ? -n : n, q = e < 0 ? -e : e;
          if (q < w && n > 0) k = 5;
          else {
            if (p < q) { int32_t t = p; p = q; q = t; }
            if (q < w || abs((q >> 6)*443 - (p >> 6)*256) < (w >> 6)*512) k += 2;
          }
        }
        int32_t lev = (((lz - d*1840) >> 8) * KL) >> 16;
        lev = lev < 0 ? 0 : lev > ATT_LEVELS-1 ? ATT_LEVELS-1 : lev;
        attRow[r + side*dx] = k*ATT_LEVELS + lev;
      }
    }
    for (int x = r - half; x <= r + half; ) {         // runs of one colour
      const uint16_t col = pal[attRow[x]];
      const int from = x;
      do x++; while (x <= r + half && pal[attRow[x]] == col);
      if (col != C_TRANSPARENT) GFX.drawFastHLine(cx - r + from, cy + dy, x - from, col);
    }
  }
}
static void attLine(float x0, float y0, float x1, float y1, uint16_t col) {
  if (col != C_TRANSPARENT) GFX.drawLine(fl(x0 + 0.01f), fl(y0 + 0.01f), fl(x1 + 0.01f), fl(y1 + 0.01f), col);
}
// Ring in the plane of the horizon with the compass points; the far half is
// drawn before the globe, the near half after it.
void AttSphere::drawYawRing(int cx, int cy, const float* Rt, const float* F, float yaw, bool front) const {
  if (!yawRing || yawC == C_TRANSPARENT) return;
  const uint16_t col = front ? yawC : yawDim;
  float px = cx + F[0]*H, py = cy + F[1]*H, pz = F[2]*H;
  for (int i = 1; i <= 60; i++) {
    float a = i*6*PI/180.0f, sn = sinFast(a)*H, cs = cosFast(a)*H;
    float x = cx + Rt[0]*sn + F[0]*cs, y = cy + Rt[1]*sn + F[1]*cs, z = F[2]*cs;
    if ((pz + z >= 0) == front) { attLine(px, py, x, y, col); if (front) attLine(px, py + 1, x, y + 1, col); }
    px = x; py = y; pz = z;
  }
  for (int i = 0; i < 12; i++) {
    float a = (i*30 - yaw)*PI/180.0f, sn = sinFast(a)*H, cs = cosFast(a)*H;
    if ((F[2]*cs >= 0) != front) continue;
    float x = cx + Rt[0]*sn + F[0]*cs, y = cy + Rt[1]*sn + F[1]*cs;
    if (i % 3 == 0) { char t[2] = {"NESW"[i/3], 0}; drawTxt(t, R < 46 ? 6 : 8, x, y, 1, 1, i == 0 ? northC : col, 0x0000, 1, 0); }
    else GFX.fillRect(fl(x) - 1, fl(y) - 1, 3, 4, col);
  }
}
void AttSphere::draw(int x, int y, int w, int h, float yawRaw, float pitchRaw, float rollRaw, const uint16_t* pal) const {
  const float yaw = nz(yawRaw), pitch = nz(pitchRaw), roll = nz(rollRaw), rad = PI/180.0f;
  const int cx = x + w/2, cy = y + max(12, h - strip)/2, tpx = R < 46 ? 6 : 8;
  const float sr = sinFast(roll*rad), cr = cosFast(roll*rad), sp = sinFast(pitch*rad), cp = cosFast(pitch*rad), sy = sinFast(yaw*rad), cyw = cosFast(yaw*rad);
  // Right, forward (level) and up as seen on the screen: x right, y down, z towards the viewer.
  const float Rt[3] = {cr, -sr, 0}, F[3] = {sp*sr, sp*cr, cp}, U[3] = {-cp*sr, -cp*cr, sp};
  int32_t M[9];
  for (int k = 0; k < 3; k++) {
    M[k]     = fl((F[k]*cyw - Rt[k]*sy)*4096 + 0.5f);
    M[k + 3] = fl((F[k]*sy + Rt[k]*cyw)*4096 + 0.5f);
    M[k + 6] = fl(U[k]*4096 + 0.5f);
  }
  drawYawRing(cx, cy, Rt, F, yaw, false);
  attSphereBody(cx, cy, r, M, pal);
  if (ladder && pitchC != C_TRANSPARENT) for (int e = -80; e <= 80; e += 10) {
    if (e == 0) continue;
    float sn = sinFast(e*rad)*r, cs = cosFast(e*rad)*r;
    if (F[2]*cs + U[2]*sn < r*0.3f) continue;
    float lx = cx + F[0]*cs + U[0]*sn, ly = cy + F[1]*cs + U[1]*sn, len = r*(e % 30 ? 0.07f : 0.17f);
    attLine(lx - Rt[0]*len, ly - Rt[1]*len, lx + Rt[0]*len, ly + Rt[1]*len, pitchC);
    if (e % 30 == 0) drawNum(abs(e), tpx, lx + Rt[0]*(len + tpx), ly + Rt[1]*(len + tpx), 1, 1, pitchC);
  }
  drawYawRing(cx, cy, Rt, F, yaw, true);
  const float bank = roll - 360*floorf((roll + 180)/360);
  if (rollScale) {
    if (ringC != C_TRANSPARENT) GFX.drawCircle(cx, cy, R, ringC);
    const int steps = (int)ceilf(fabsf(bank)/5);
    if (rollC != C_TRANSPARENT) for (int i = 0; i < steps; i++) {   // lit arc from the top to the pointer
      float a0 = -bank*i/steps*rad, a1 = -bank*(i + 1)/steps*rad, s0 = sinFast(a0), c0 = cosFast(a0), s1 = sinFast(a1), c1 = cosFast(a1);
      for (int k = 0; k < 3; k++) attLine(cx + s0*(R-k), cy - c0*(R-k), cx + s1*(R-k), cy - c1*(R-k), rollC);
    }
    static const int8_t TICKS[11] = {-60, -45, -30, -20, -10, 0, 10, 20, 30, 45, 60};
    for (int i = 0; i < 11; i++) {
      float sn = sinFast(TICKS[i]*rad), cs = cosFast(TICKS[i]*rad); int len = TICKS[i] % 30 ? 3 : 6;
      attLine(cx + sn*R, cy - cs*R, cx + sn*(R-len), cy - cs*(R-len), rollC);
    }
    if (rollC != C_TRANSPARENT) {
      float bx = cx - sr*(r+1), by = cy - cr*(r+1), hw = R*0.07f;
      GFX.fillTriangle(fl(cx - sr*(R-4)), fl(cy - cr*(R-4)), fl(bx - cr*hw), fl(by + sr*hw), fl(bx + cr*hw), fl(by - sr*hw), rollC);
    }
  }
  if (refC != C_TRANSPARENT) {
    const int a = fl(r*0.52f), b = fl(r*0.22f), t = fl(r*0.12f);
    GFX.fillRect(cx-a, cy-1, a-b+1, 2, refC); GFX.fillRect(cx+b, cy-1, a-b+1, 2, refC);
    GFX.fillRect(cx-b-1, cy-1, 2, t+1, refC); GFX.fillRect(cx+b, cy-1, 2, t+1, refC); GFX.fillRect(cx-1, cy-1, 3, 3, refC);
  }
  if (strip) {
    char v[3][8] = {"---", "---", "---"};
    const char* const names[3] = {"YAW", "PITCH", "ROLL"};
    const uint16_t cols[3] = {yawC, pitchC, rollC};
    if (!isnan(yawRaw))   snprintf(v[0], 8, "%03d", ((fl(yaw + 0.5f) % 360) + 360) % 360);
    const int p = constrain(fl(pitch + 0.5f), -999, 999), b = fl(bank + 0.5f);
    if (!isnan(pitchRaw)) snprintf(v[1], 8, p > 0 ? "+%d" : "%d", p);
    if (!isnan(rollRaw))  snprintf(v[2], 8, b > 0 ? "+%d" : "%d", b);
    for (int i = 0; i < 3; i++) {
      int tx = x + w*(2*i + 1)/6;
      drawTxt(names[i], w < 96 ? 6 : 8, tx, y + h - strip + 1, 1, 0, labelC);
      drawTxt(v[i], valuePx, tx + valueDX, y + h - vCh - 1 + valueDY, 1, 0, cols[i]);
    }
  }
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
// [0] shape-line @ (131,190) 4x4
#define INST0_X 131
#define INST0_Y 190
#define INST0_W 4
#define INST0_H 4
// [1] shape-line @ (239,199) 4x4
#define INST1_X 239
#define INST1_Y 199
#define INST1_W 4
#define INST1_H 4
// [2] shape-line @ (81,29) 4x4
#define INST2_X 81
#define INST2_Y 29
#define INST2_W 4
#define INST2_H 4
// [3] shape-line @ (127,98) 4x4
#define INST3_X 127
#define INST3_Y 98
#define INST3_W 4
#define INST3_H 4
// [4] shape-line @ (7,188) 4x4
#define INST4_X 7
#define INST4_Y 188
#define INST4_W 4
#define INST4_H 4
// [5] shape-line @ (144,47) 4x4
#define INST5_X 144
#define INST5_Y 47
#define INST5_W 4
#define INST5_H 4
// [6] shape-line @ (37,36) 4x4
#define INST6_X 37
#define INST6_Y 36
#define INST6_W 4
#define INST6_H 4
// [7] shape-line @ (68,1) 4x4
#define INST7_X 68
#define INST7_Y 1
#define INST7_W 4
#define INST7_H 4
// [8] shape-line @ (111,43) 4x4
#define INST8_X 111
#define INST8_Y 43
#define INST8_W 4
#define INST8_H 4
// [9] shape-line @ (161,51) 4x4
#define INST9_X 161
#define INST9_Y 51
#define INST9_W 4
#define INST9_H 4
// [10] shape-line @ (101,229) 4x4
#define INST10_X 101
#define INST10_Y 229
#define INST10_W 4
#define INST10_H 4
// [11] shape-line @ (12,93) 4x4
#define INST11_X 12
#define INST11_Y 93
#define INST11_W 4
#define INST11_H 4
// [12] shape-line @ (75,68) 4x4
#define INST12_X 75
#define INST12_Y 68
#define INST12_W 4
#define INST12_H 4
// [13] shape-line @ (155,210) 4x4
#define INST13_X 155
#define INST13_Y 210
#define INST13_W 4
#define INST13_H 4
// [14] shape-line @ (34,80) 4x4
#define INST14_X 34
#define INST14_Y 80
#define INST14_W 4
#define INST14_H 4
// [15] shape-line @ (247,179) 4x4
#define INST15_X 247
#define INST15_Y 179
#define INST15_W 4
#define INST15_H 4
// [16] shape-line @ (247,121) 4x4
#define INST16_X 247
#define INST16_Y 121
#define INST16_W 4
#define INST16_H 4
// [17] shape-line @ (132,6) 4x4
#define INST17_X 132
#define INST17_Y 6
#define INST17_W 4
#define INST17_H 4
// [18] shape-line @ (10,141) 4x4
#define INST18_X 10
#define INST18_Y 141
#define INST18_W 4
#define INST18_H 4
// [19] shape-line @ (193,149) 4x4
#define INST19_X 193
#define INST19_Y 149
#define INST19_W 4
#define INST19_H 4
// [20] shape-line @ (24,182) 4x4
#define INST20_X 24
#define INST20_Y 182
#define INST20_W 4
#define INST20_H 4
// [21] shape-line @ (61,194) 4x4
#define INST21_X 61
#define INST21_Y 194
#define INST21_W 4
#define INST21_H 4
// [22] shape-line @ (177,132) 4x4
#define INST22_X 177
#define INST22_Y 132
#define INST22_W 4
#define INST22_H 4
// [23] shape-line @ (237,28) 4x4
#define INST23_X 237
#define INST23_Y 28
#define INST23_W 4
#define INST23_H 4
// [24] shape-line @ (19,111) 4x4
#define INST24_X 19
#define INST24_Y 111
#define INST24_W 4
#define INST24_H 4
// [25] shape-line @ (175,132) 4x4
#define INST25_X 175
#define INST25_Y 132
#define INST25_W 4
#define INST25_H 4
// [26] shape-line @ (175,71) 4x4
#define INST26_X 175
#define INST26_Y 71
#define INST26_W 4
#define INST26_H 4
// [27] shape-line @ (163,79) 4x4
#define INST27_X 163
#define INST27_Y 79
#define INST27_W 4
#define INST27_H 4
// [28] shape-line @ (77,185) 4x4
#define INST28_X 77
#define INST28_Y 185
#define INST28_W 4
#define INST28_H 4
// [29] shape-line @ (83,185) 4x4
#define INST29_X 83
#define INST29_Y 185
#define INST29_W 4
#define INST29_H 4
// [30] shape-line @ (308,137) 4x4
#define INST30_X 308
#define INST30_Y 137
#define INST30_W 4
#define INST30_H 4
// [31] shape-line @ (122,190) 4x4
#define INST31_X 122
#define INST31_Y 190
#define INST31_W 4
#define INST31_H 4
// [32] shape-line @ (234,167) 4x4
#define INST32_X 234
#define INST32_Y 167
#define INST32_W 4
#define INST32_H 4
// [33] shape-line @ (29,235) 4x4
#define INST33_X 29
#define INST33_Y 235
#define INST33_W 4
#define INST33_H 4
// [34] shape-line @ (172,215) 4x4
#define INST34_X 172
#define INST34_Y 215
#define INST34_W 4
#define INST34_H 4
// [35] shape-line @ (289,34) 4x4
#define INST35_X 289
#define INST35_Y 34
#define INST35_W 4
#define INST35_H 4
// [36] shape-line @ (87,112) 4x4
#define INST36_X 87
#define INST36_Y 112
#define INST36_W 4
#define INST36_H 4
// [37] shape-line @ (31,217) 4x4
#define INST37_X 31
#define INST37_Y 217
#define INST37_W 4
#define INST37_H 4
// [38] shape-line @ (73,117) 4x4
#define INST38_X 73
#define INST38_Y 117
#define INST38_W 4
#define INST38_H 4
// [39] shape-line @ (250,177) 4x4
#define INST39_X 250
#define INST39_Y 177
#define INST39_W 4
#define INST39_H 4
// [40] shape-rectangle @ (158,0) 4x240
#define INST40_X 158
#define INST40_Y 0
#define INST40_W 4
#define INST40_H 240
// [41] hud-frame @ (97,8) 132x134
#define INST41_X 97
#define INST41_Y 8
#define INST41_W 132
#define INST41_H 134
// [42] hud-frame @ (94,4) 132x134
#define INST42_X 94
#define INST42_Y 4
#define INST42_W 132
#define INST42_H 134
// [43] hud-frame @ (94,4) 131x133
#define INST43_X 94
#define INST43_Y 4
#define INST43_W 131
#define INST43_H 133
// [44] hud-frame @ (95,5) 130x132
#define INST44_X 95
#define INST44_Y 5
#define INST44_W 130
#define INST44_H 132
// [45] shape-circle @ (99,10) 125x125
#define INST45_X 99
#define INST45_Y 10
#define INST45_W 125
#define INST45_H 125
// [46] shape-circle @ (97,8) 125x125
#define INST46_X 97
#define INST46_Y 8
#define INST46_W 125
#define INST46_H 125
// [47] shape-circle @ (99,10) 123x123
#define INST47_X 99
#define INST47_Y 10
#define INST47_W 123
#define INST47_H 123
// [48] shape-circle @ (101,12) 119x119
#define INST48_X 101
#define INST48_Y 12
#define INST48_W 119
#define INST48_H 119
// [49] shape-circle @ (103,14) 115x115
#define INST49_X 103
#define INST49_Y 14
#define INST49_W 115
#define INST49_H 115
// [50] shape-circle @ (98,8) 13x13
#define INST50_X 98
#define INST50_Y 8
#define INST50_W 13
#define INST50_H 13
// [51] shape-circle @ (99,9) 11x11
#define INST51_X 99
#define INST51_Y 9
#define INST51_W 11
#define INST51_H 11
// [52] shape-circle @ (100,10) 7x7
#define INST52_X 100
#define INST52_Y 10
#define INST52_W 7
#define INST52_H 7
// [53] shape-line @ (102,11) 4x6
#define INST53_X 102
#define INST53_Y 11
#define INST53_W 4
#define INST53_H 6
// [54] shape-circle @ (209,8) 13x13
#define INST54_X 209
#define INST54_Y 8
#define INST54_W 13
#define INST54_H 13
// [55] shape-circle @ (210,9) 11x11
#define INST55_X 210
#define INST55_Y 9
#define INST55_W 11
#define INST55_H 11
// [56] shape-circle @ (211,10) 7x7
#define INST56_X 211
#define INST56_Y 10
#define INST56_W 7
#define INST56_H 7
// [57] shape-line @ (215,10) 4x8
#define INST57_X 215
#define INST57_Y 10
#define INST57_W 4
#define INST57_H 8
// [58] shape-circle @ (98,121) 13x13
#define INST58_X 98
#define INST58_Y 121
#define INST58_W 13
#define INST58_H 13
// [59] shape-circle @ (99,122) 11x11
#define INST59_X 99
#define INST59_Y 122
#define INST59_W 11
#define INST59_H 11
// [60] shape-circle @ (100,123) 7x7
#define INST60_X 100
#define INST60_Y 123
#define INST60_W 7
#define INST60_H 7
// [61] shape-line @ (103,123) 4x8
#define INST61_X 103
#define INST61_Y 123
#define INST61_W 4
#define INST61_H 8
// [62] shape-circle @ (209,121) 13x13
#define INST62_X 209
#define INST62_Y 121
#define INST62_W 13
#define INST62_H 13
// [63] shape-circle @ (210,122) 11x11
#define INST63_X 210
#define INST63_Y 122
#define INST63_W 11
#define INST63_H 11
// [64] shape-circle @ (211,123) 7x7
#define INST64_X 211
#define INST64_Y 123
#define INST64_W 7
#define INST64_H 7
// [65] shape-line @ (214,123) 4x8
#define INST65_X 214
#define INST65_Y 123
#define INST65_W 4
#define INST65_H 8
// [66] attitude-sphere @ (101,12) 118x118
#define INST66_X 101
#define INST66_Y 12
#define INST66_W 118
#define INST66_H 118
// [67] shape-line @ (105,42) 5x9
#define INST67_X 105
#define INST67_Y 42
#define INST67_W 5
#define INST67_H 9
// [68] shape-line @ (110,34) 6x8
#define INST68_X 110
#define INST68_Y 34
#define INST68_W 6
#define INST68_H 8
// [69] shape-line @ (116,27) 7x7
#define INST69_X 116
#define INST69_Y 27
#define INST69_W 7
#define INST69_H 7
// [70] shape-line @ (123,21) 8x6
#define INST70_X 123
#define INST70_Y 21
#define INST70_W 8
#define INST70_H 6
// [71] shape-line @ (131,16) 9x5
#define INST71_X 131
#define INST71_Y 16
#define INST71_W 9
#define INST71_H 5
// [72] shape-line @ (211,91) 4x8
#define INST72_X 211
#define INST72_Y 91
#define INST72_W 4
#define INST72_H 8
// [73] shape-line @ (205,99) 6x8
#define INST73_X 205
#define INST73_Y 99
#define INST73_W 6
#define INST73_H 8
// [74] shape-line @ (199,107) 6x7
#define INST74_X 199
#define INST74_Y 107
#define INST74_W 6
#define INST74_H 7
// [75] hud-frame @ (6,8) 88x88
#define INST75_X 6
#define INST75_Y 8
#define INST75_W 88
#define INST75_H 88
// [76] hud-frame @ (3,4) 88x88
#define INST76_X 3
#define INST76_Y 4
#define INST76_W 88
#define INST76_H 88
// [77] hud-frame @ (3,4) 87x87
#define INST77_X 3
#define INST77_Y 4
#define INST77_W 87
#define INST77_H 87
// [78] hud-frame @ (4,5) 86x86
#define INST78_X 4
#define INST78_Y 5
#define INST78_W 86
#define INST78_H 86
// [79] shape-circle @ (6,7) 85x85
#define INST79_X 6
#define INST79_Y 7
#define INST79_W 85
#define INST79_H 85
// [80] shape-circle @ (4,5) 85x85
#define INST80_X 4
#define INST80_Y 5
#define INST80_W 85
#define INST80_H 85
// [81] shape-circle @ (6,7) 83x83
#define INST81_X 6
#define INST81_Y 7
#define INST81_W 83
#define INST81_H 83
// [82] shape-circle @ (8,9) 79x79
#define INST82_X 8
#define INST82_Y 9
#define INST82_W 79
#define INST82_H 79
// [83] shape-circle @ (10,11) 75x75
#define INST83_X 10
#define INST83_Y 11
#define INST83_W 75
#define INST83_H 75
// [84] shape-circle @ (5,6) 11x11
#define INST84_X 5
#define INST84_Y 6
#define INST84_W 11
#define INST84_H 11
// [85] shape-circle @ (6,7) 9x9
#define INST85_X 6
#define INST85_Y 7
#define INST85_W 9
#define INST85_H 9
// [86] shape-circle @ (7,8) 5x5
#define INST86_X 7
#define INST86_Y 8
#define INST86_W 5
#define INST86_H 5
// [87] shape-line @ (9,8) 4x6
#define INST87_X 9
#define INST87_Y 8
#define INST87_W 4
#define INST87_H 6
// [88] shape-circle @ (78,6) 11x11
#define INST88_X 78
#define INST88_Y 6
#define INST88_W 11
#define INST88_H 11
// [89] shape-circle @ (79,7) 9x9
#define INST89_X 79
#define INST89_Y 7
#define INST89_W 9
#define INST89_H 9
// [90] shape-circle @ (80,8) 5x5
#define INST90_X 80
#define INST90_Y 8
#define INST90_W 5
#define INST90_H 5
// [91] shape-line @ (80,11) 6x4
#define INST91_X 80
#define INST91_Y 11
#define INST91_W 6
#define INST91_H 4
// [92] shape-circle @ (5,79) 11x11
#define INST92_X 5
#define INST92_Y 79
#define INST92_W 11
#define INST92_H 11
// [93] shape-circle @ (6,80) 9x9
#define INST93_X 6
#define INST93_Y 80
#define INST93_W 9
#define INST93_H 9
// [94] shape-circle @ (7,81) 5x5
#define INST94_X 7
#define INST94_Y 81
#define INST94_W 5
#define INST94_H 5
// [95] shape-line @ (8,81) 4x6
#define INST95_X 8
#define INST95_Y 81
#define INST95_W 4
#define INST95_H 6
// [96] shape-circle @ (78,79) 11x11
#define INST96_X 78
#define INST96_Y 79
#define INST96_W 11
#define INST96_H 11
// [97] shape-circle @ (79,80) 9x9
#define INST97_X 79
#define INST97_Y 80
#define INST97_W 9
#define INST97_H 9
// [98] shape-circle @ (80,81) 5x5
#define INST98_X 80
#define INST98_Y 81
#define INST98_W 5
#define INST98_H 5
// [99] shape-line @ (83,81) 4x6
#define INST99_X 83
#define INST99_Y 81
#define INST99_W 4
#define INST99_H 6
// [100] shape-line @ (81,51) 4x8
#define INST100_X 81
#define INST100_Y 51
#define INST100_W 4
#define INST100_H 8
// [101] shape-line @ (80,51) 4x8
#define INST101_X 80
#define INST101_Y 51
#define INST101_W 4
#define INST101_H 8
// [102] shape-line @ (78,59) 4x8
#define INST102_X 78
#define INST102_Y 59
#define INST102_W 4
#define INST102_H 8
// [103] shape-line @ (77,59) 4x7
#define INST103_X 77
#define INST103_Y 59
#define INST103_W 4
#define INST103_H 7
// [104] shape-line @ (72,67) 6x6
#define INST104_X 72
#define INST104_Y 67
#define INST104_W 6
#define INST104_H 6
// [105] shape-line @ (72,66) 5x7
#define INST105_X 72
#define INST105_Y 66
#define INST105_W 5
#define INST105_H 7
// [106] static-text @ (10,72) 74x10
#define INST106_X 10
#define INST106_Y 72
#define INST106_W 74
#define INST106_H 10
// [107] dial @ (8,9) 78x78
#define INST107_X 8
#define INST107_Y 9
#define INST107_W 78
#define INST107_H 78
// [108] dial @ (10,12) 78x78
#define INST108_X 10
#define INST108_Y 12
#define INST108_W 78
#define INST108_H 78
// [109] dial @ (9,9) 78x78
#define INST109_X 9
#define INST109_Y 9
#define INST109_W 78
#define INST109_H 78
// [110] dial @ (8,9) 78x78
#define INST110_X 8
#define INST110_Y 9
#define INST110_W 78
#define INST110_H 78
// [111] shape-circle @ (45,46) 4x4
#define INST111_X 45
#define INST111_Y 46
#define INST111_W 4
#define INST111_H 4
// [112] shape-line @ (11,29) 4x6
#define INST112_X 11
#define INST112_Y 29
#define INST112_W 4
#define INST112_H 6
// [113] shape-line @ (14,24) 4x5
#define INST113_X 14
#define INST113_Y 24
#define INST113_W 4
#define INST113_H 5
// [114] shape-line @ (18,19) 5x5
#define INST114_X 18
#define INST114_Y 19
#define INST114_W 5
#define INST114_H 5
// [115] shape-line @ (23,15) 5x4
#define INST115_X 23
#define INST115_Y 15
#define INST115_W 5
#define INST115_H 4
// [116] shape-line @ (28,12) 6x4
#define INST116_X 28
#define INST116_Y 12
#define INST116_W 6
#define INST116_H 4
// [117] shape-line @ (80,61) 4x6
#define INST117_X 80
#define INST117_Y 61
#define INST117_W 4
#define INST117_H 6
// [118] shape-line @ (77,67) 4x5
#define INST118_X 77
#define INST118_Y 67
#define INST118_W 4
#define INST118_H 5
// [119] shape-line @ (72,72) 5x4
#define INST119_X 72
#define INST119_Y 72
#define INST119_W 5
#define INST119_H 4
// [120] hud-frame @ (6,100) 88x88
#define INST120_X 6
#define INST120_Y 100
#define INST120_W 88
#define INST120_H 88
// [121] hud-frame @ (3,96) 88x88
#define INST121_X 3
#define INST121_Y 96
#define INST121_W 88
#define INST121_H 88
// [122] hud-frame @ (3,96) 87x87
#define INST122_X 3
#define INST122_Y 96
#define INST122_W 87
#define INST122_H 87
// [123] hud-frame @ (4,97) 86x86
#define INST123_X 4
#define INST123_Y 97
#define INST123_W 86
#define INST123_H 86
// [124] shape-circle @ (6,99) 85x85
#define INST124_X 6
#define INST124_Y 99
#define INST124_W 85
#define INST124_H 85
// [125] shape-circle @ (4,97) 85x85
#define INST125_X 4
#define INST125_Y 97
#define INST125_W 85
#define INST125_H 85
// [126] shape-circle @ (6,99) 83x83
#define INST126_X 6
#define INST126_Y 99
#define INST126_W 83
#define INST126_H 83
// [127] shape-circle @ (8,101) 79x79
#define INST127_X 8
#define INST127_Y 101
#define INST127_W 79
#define INST127_H 79
// [128] shape-circle @ (10,103) 75x75
#define INST128_X 10
#define INST128_Y 103
#define INST128_W 75
#define INST128_H 75
// [129] shape-circle @ (5,98) 11x11
#define INST129_X 5
#define INST129_Y 98
#define INST129_W 11
#define INST129_H 11
// [130] shape-circle @ (6,99) 9x9
#define INST130_X 6
#define INST130_Y 99
#define INST130_W 9
#define INST130_H 9
// [131] shape-circle @ (7,100) 5x5
#define INST131_X 7
#define INST131_Y 100
#define INST131_W 5
#define INST131_H 5
// [132] shape-line @ (9,100) 4x6
#define INST132_X 9
#define INST132_Y 100
#define INST132_W 4
#define INST132_H 6
// [133] shape-circle @ (78,98) 11x11
#define INST133_X 78
#define INST133_Y 98
#define INST133_W 11
#define INST133_H 11
// [134] shape-circle @ (79,99) 9x9
#define INST134_X 79
#define INST134_Y 99
#define INST134_W 9
#define INST134_H 9
// [135] shape-circle @ (80,100) 5x5
#define INST135_X 80
#define INST135_Y 100
#define INST135_W 5
#define INST135_H 5
// [136] shape-line @ (82,100) 4x6
#define INST136_X 82
#define INST136_Y 100
#define INST136_W 4
#define INST136_H 6
// [137] shape-circle @ (5,171) 11x11
#define INST137_X 5
#define INST137_Y 171
#define INST137_W 11
#define INST137_H 11
// [138] shape-circle @ (6,172) 9x9
#define INST138_X 6
#define INST138_Y 172
#define INST138_W 9
#define INST138_H 9
// [139] shape-circle @ (7,173) 5x5
#define INST139_X 7
#define INST139_Y 173
#define INST139_W 5
#define INST139_H 5
// [140] shape-line @ (8,174) 4x4
#define INST140_X 8
#define INST140_Y 174
#define INST140_W 4
#define INST140_H 4
// [141] shape-circle @ (78,171) 11x11
#define INST141_X 78
#define INST141_Y 171
#define INST141_W 11
#define INST141_H 11
// [142] shape-circle @ (79,172) 9x9
#define INST142_X 79
#define INST142_Y 172
#define INST142_W 9
#define INST142_H 9
// [143] shape-circle @ (80,173) 5x5
#define INST143_X 80
#define INST143_Y 173
#define INST143_W 5
#define INST143_H 5
// [144] shape-line @ (82,173) 4x6
#define INST144_X 82
#define INST144_Y 173
#define INST144_W 4
#define INST144_H 6
// [145] shape-line @ (81,143) 4x8
#define INST145_X 81
#define INST145_Y 143
#define INST145_W 4
#define INST145_H 8
// [146] shape-line @ (80,143) 4x8
#define INST146_X 80
#define INST146_Y 143
#define INST146_W 4
#define INST146_H 8
// [147] shape-line @ (78,151) 4x8
#define INST147_X 78
#define INST147_Y 151
#define INST147_W 4
#define INST147_H 8
// [148] shape-line @ (77,151) 4x7
#define INST148_X 77
#define INST148_Y 151
#define INST148_W 4
#define INST148_H 7
// [149] shape-line @ (72,159) 6x6
#define INST149_X 72
#define INST149_Y 159
#define INST149_W 6
#define INST149_H 6
// [150] shape-line @ (72,158) 5x7
#define INST150_X 72
#define INST150_Y 158
#define INST150_W 5
#define INST150_H 7
// [151] static-text @ (10,164) 74x10
#define INST151_X 10
#define INST151_Y 164
#define INST151_W 74
#define INST151_H 10
// [152] dial @ (8,101) 78x78
#define INST152_X 8
#define INST152_Y 101
#define INST152_W 78
#define INST152_H 78
// [153] dial @ (10,104) 78x78
#define INST153_X 10
#define INST153_Y 104
#define INST153_W 78
#define INST153_H 78
// [154] dial @ (9,101) 78x78
#define INST154_X 9
#define INST154_Y 101
#define INST154_W 78
#define INST154_H 78
// [155] dial @ (8,101) 78x78
#define INST155_X 8
#define INST155_Y 101
#define INST155_W 78
#define INST155_H 78
// [156] shape-circle @ (45,138) 4x4
#define INST156_X 45
#define INST156_Y 138
#define INST156_W 4
#define INST156_H 4
// [157] shape-line @ (11,121) 4x6
#define INST157_X 11
#define INST157_Y 121
#define INST157_W 4
#define INST157_H 6
// [158] shape-line @ (14,116) 4x5
#define INST158_X 14
#define INST158_Y 116
#define INST158_W 4
#define INST158_H 5
// [159] shape-line @ (18,111) 5x5
#define INST159_X 18
#define INST159_Y 111
#define INST159_W 5
#define INST159_H 5
// [160] shape-line @ (23,107) 5x4
#define INST160_X 23
#define INST160_Y 107
#define INST160_W 5
#define INST160_H 4
// [161] shape-line @ (28,104) 6x4
#define INST161_X 28
#define INST161_Y 104
#define INST161_W 6
#define INST161_H 4
// [162] shape-line @ (80,153) 4x6
#define INST162_X 80
#define INST162_Y 153
#define INST162_W 4
#define INST162_H 6
// [163] shape-line @ (77,159) 4x5
#define INST163_X 77
#define INST163_Y 159
#define INST163_W 4
#define INST163_H 5
// [164] shape-line @ (72,164) 5x4
#define INST164_X 72
#define INST164_Y 164
#define INST164_W 5
#define INST164_H 4
// [165] hud-frame @ (232,100) 88x88
#define INST165_X 232
#define INST165_Y 100
#define INST165_W 88
#define INST165_H 88
// [166] hud-frame @ (229,96) 88x88
#define INST166_X 229
#define INST166_Y 96
#define INST166_W 88
#define INST166_H 88
// [167] hud-frame @ (229,96) 87x87
#define INST167_X 229
#define INST167_Y 96
#define INST167_W 87
#define INST167_H 87
// [168] hud-frame @ (230,97) 86x86
#define INST168_X 230
#define INST168_Y 97
#define INST168_W 86
#define INST168_H 86
// [169] shape-circle @ (232,99) 85x85
#define INST169_X 232
#define INST169_Y 99
#define INST169_W 85
#define INST169_H 85
// [170] shape-circle @ (230,97) 85x85
#define INST170_X 230
#define INST170_Y 97
#define INST170_W 85
#define INST170_H 85
// [171] shape-circle @ (232,99) 83x83
#define INST171_X 232
#define INST171_Y 99
#define INST171_W 83
#define INST171_H 83
// [172] shape-circle @ (234,101) 79x79
#define INST172_X 234
#define INST172_Y 101
#define INST172_W 79
#define INST172_H 79
// [173] shape-circle @ (236,103) 75x75
#define INST173_X 236
#define INST173_Y 103
#define INST173_W 75
#define INST173_H 75
// [174] shape-circle @ (231,98) 11x11
#define INST174_X 231
#define INST174_Y 98
#define INST174_W 11
#define INST174_H 11
// [175] shape-circle @ (232,99) 9x9
#define INST175_X 232
#define INST175_Y 99
#define INST175_W 9
#define INST175_H 9
// [176] shape-circle @ (233,100) 5x5
#define INST176_X 233
#define INST176_Y 100
#define INST176_W 5
#define INST176_H 5
// [177] shape-line @ (235,100) 4x6
#define INST177_X 235
#define INST177_Y 100
#define INST177_W 4
#define INST177_H 6
// [178] shape-circle @ (304,98) 11x11
#define INST178_X 304
#define INST178_Y 98
#define INST178_W 11
#define INST178_H 11
// [179] shape-circle @ (305,99) 9x9
#define INST179_X 305
#define INST179_Y 99
#define INST179_W 9
#define INST179_H 9
// [180] shape-circle @ (306,100) 5x5
#define INST180_X 306
#define INST180_Y 100
#define INST180_W 5
#define INST180_H 5
// [181] shape-line @ (308,100) 4x6
#define INST181_X 308
#define INST181_Y 100
#define INST181_W 4
#define INST181_H 6
// [182] shape-circle @ (231,171) 11x11
#define INST182_X 231
#define INST182_Y 171
#define INST182_W 11
#define INST182_H 11
// [183] shape-circle @ (232,172) 9x9
#define INST183_X 232
#define INST183_Y 172
#define INST183_W 9
#define INST183_H 9
// [184] shape-circle @ (233,173) 5x5
#define INST184_X 233
#define INST184_Y 173
#define INST184_W 5
#define INST184_H 5
// [185] shape-line @ (233,175) 6x4
#define INST185_X 233
#define INST185_Y 175
#define INST185_W 6
#define INST185_H 4
// [186] shape-circle @ (304,171) 11x11
#define INST186_X 304
#define INST186_Y 171
#define INST186_W 11
#define INST186_H 11
// [187] shape-circle @ (305,172) 9x9
#define INST187_X 305
#define INST187_Y 172
#define INST187_W 9
#define INST187_H 9
// [188] shape-circle @ (306,173) 5x5
#define INST188_X 306
#define INST188_Y 173
#define INST188_W 5
#define INST188_H 5
// [189] shape-line @ (309,173) 4x6
#define INST189_X 309
#define INST189_Y 173
#define INST189_W 4
#define INST189_H 6
// [190] static-text @ (236,164) 74x10
#define INST190_X 236
#define INST190_Y 164
#define INST190_W 74
#define INST190_H 10
// [191] dial @ (234,101) 78x78
#define INST191_X 234
#define INST191_Y 101
#define INST191_W 78
#define INST191_H 78
// [192] dial @ (236,104) 78x78
#define INST192_X 236
#define INST192_Y 104
#define INST192_W 78
#define INST192_H 78
// [193] dial @ (235,101) 78x78
#define INST193_X 235
#define INST193_Y 101
#define INST193_W 78
#define INST193_H 78
// [194] dial @ (234,101) 78x78
#define INST194_X 234
#define INST194_Y 101
#define INST194_W 78
#define INST194_H 78
// [195] shape-circle @ (271,138) 4x4
#define INST195_X 271
#define INST195_Y 138
#define INST195_W 4
#define INST195_H 4
// [196] shape-line @ (237,121) 4x6
#define INST196_X 237
#define INST196_Y 121
#define INST196_W 4
#define INST196_H 6
// [197] shape-line @ (240,116) 4x5
#define INST197_X 240
#define INST197_Y 116
#define INST197_W 4
#define INST197_H 5
// [198] shape-line @ (244,111) 5x5
#define INST198_X 244
#define INST198_Y 111
#define INST198_W 5
#define INST198_H 5
// [199] shape-line @ (249,107) 5x4
#define INST199_X 249
#define INST199_Y 107
#define INST199_W 5
#define INST199_H 4
// [200] shape-line @ (254,104) 6x4
#define INST200_X 254
#define INST200_Y 104
#define INST200_W 6
#define INST200_H 4
// [201] shape-line @ (306,153) 4x6
#define INST201_X 306
#define INST201_Y 153
#define INST201_W 4
#define INST201_H 6
// [202] shape-line @ (303,159) 4x5
#define INST202_X 303
#define INST202_Y 159
#define INST202_W 4
#define INST202_H 5
// [203] shape-line @ (298,164) 5x4
#define INST203_X 298
#define INST203_Y 164
#define INST203_W 5
#define INST203_H 4
// [204] hud-frame @ (232,8) 88x88
#define INST204_X 232
#define INST204_Y 8
#define INST204_W 88
#define INST204_H 88
// [205] hud-frame @ (229,4) 88x88
#define INST205_X 229
#define INST205_Y 4
#define INST205_W 88
#define INST205_H 88
// [206] hud-frame @ (229,4) 87x87
#define INST206_X 229
#define INST206_Y 4
#define INST206_W 87
#define INST206_H 87
// [207] hud-frame @ (230,5) 86x86
#define INST207_X 230
#define INST207_Y 5
#define INST207_W 86
#define INST207_H 86
// [208] shape-circle @ (232,7) 85x85
#define INST208_X 232
#define INST208_Y 7
#define INST208_W 85
#define INST208_H 85
// [209] shape-circle @ (230,5) 85x85
#define INST209_X 230
#define INST209_Y 5
#define INST209_W 85
#define INST209_H 85
// [210] shape-circle @ (232,7) 83x83
#define INST210_X 232
#define INST210_Y 7
#define INST210_W 83
#define INST210_H 83
// [211] shape-circle @ (234,9) 79x79
#define INST211_X 234
#define INST211_Y 9
#define INST211_W 79
#define INST211_H 79
// [212] shape-circle @ (236,11) 75x75
#define INST212_X 236
#define INST212_Y 11
#define INST212_W 75
#define INST212_H 75
// [213] shape-circle @ (231,6) 11x11
#define INST213_X 231
#define INST213_Y 6
#define INST213_W 11
#define INST213_H 11
// [214] shape-circle @ (232,7) 9x9
#define INST214_X 232
#define INST214_Y 7
#define INST214_W 9
#define INST214_H 9
// [215] shape-circle @ (233,8) 5x5
#define INST215_X 233
#define INST215_Y 8
#define INST215_W 5
#define INST215_H 5
// [216] shape-line @ (234,9) 4x4
#define INST216_X 234
#define INST216_Y 9
#define INST216_W 4
#define INST216_H 4
// [217] shape-circle @ (304,6) 11x11
#define INST217_X 304
#define INST217_Y 6
#define INST217_W 11
#define INST217_H 11
// [218] shape-circle @ (305,7) 9x9
#define INST218_X 305
#define INST218_Y 7
#define INST218_W 9
#define INST218_H 9
// [219] shape-circle @ (306,8) 5x5
#define INST219_X 306
#define INST219_Y 8
#define INST219_W 5
#define INST219_H 5
// [220] shape-line @ (309,8) 4x6
#define INST220_X 309
#define INST220_Y 8
#define INST220_W 4
#define INST220_H 6
// [221] shape-circle @ (231,79) 11x11
#define INST221_X 231
#define INST221_Y 79
#define INST221_W 11
#define INST221_H 11
// [222] shape-circle @ (232,80) 9x9
#define INST222_X 232
#define INST222_Y 80
#define INST222_W 9
#define INST222_H 9
// [223] shape-circle @ (233,81) 5x5
#define INST223_X 233
#define INST223_Y 81
#define INST223_W 5
#define INST223_H 5
// [224] shape-line @ (233,83) 6x4
#define INST224_X 233
#define INST224_Y 83
#define INST224_W 6
#define INST224_H 4
// [225] shape-circle @ (304,79) 11x11
#define INST225_X 304
#define INST225_Y 79
#define INST225_W 11
#define INST225_H 11
// [226] shape-circle @ (305,80) 9x9
#define INST226_X 305
#define INST226_Y 80
#define INST226_W 9
#define INST226_H 9
// [227] shape-circle @ (306,81) 5x5
#define INST227_X 306
#define INST227_Y 81
#define INST227_W 5
#define INST227_H 5
// [228] shape-line @ (306,83) 6x4
#define INST228_X 306
#define INST228_Y 83
#define INST228_W 6
#define INST228_H 4
// [229] altimeter-dial @ (234,9) 78x78
#define INST229_X 234
#define INST229_Y 9
#define INST229_W 78
#define INST229_H 78
// [230] shape-rectangle @ (256,57) 34x16
#define INST230_X 256
#define INST230_Y 57
#define INST230_W 34
#define INST230_H 16
// [231] shape-rectangle @ (258,59) 32x14
#define INST231_X 258
#define INST231_Y 59
#define INST231_W 32
#define INST231_H 14
// [232] shape-rectangle @ (258,59) 30x12
#define INST232_X 258
#define INST232_Y 59
#define INST232_W 30
#define INST232_H 12
// [233] shape-rectangle @ (258,61) 30x8
#define INST233_X 258
#define INST233_Y 61
#define INST233_W 30
#define INST233_H 8
// [234] text-value @ (258,60) 29x10
#define INST234_X 258
#define INST234_Y 60
#define INST234_W 29
#define INST234_H 10
// [235] shape-line @ (237,29) 4x6
#define INST235_X 237
#define INST235_Y 29
#define INST235_W 4
#define INST235_H 6
// [236] shape-line @ (240,24) 4x5
#define INST236_X 240
#define INST236_Y 24
#define INST236_W 4
#define INST236_H 5
// [237] shape-line @ (244,19) 5x5
#define INST237_X 244
#define INST237_Y 19
#define INST237_W 5
#define INST237_H 5
// [238] shape-line @ (249,15) 5x4
#define INST238_X 249
#define INST238_Y 15
#define INST238_W 5
#define INST238_H 4
// [239] shape-line @ (254,12) 6x4
#define INST239_X 254
#define INST239_Y 12
#define INST239_W 6
#define INST239_H 4
// [240] shape-line @ (306,61) 4x6
#define INST240_X 306
#define INST240_Y 61
#define INST240_W 4
#define INST240_H 6
// [241] shape-line @ (303,67) 4x5
#define INST241_X 303
#define INST241_Y 67
#define INST241_W 4
#define INST241_H 5
// [242] shape-line @ (298,72) 5x4
#define INST242_X 298
#define INST242_Y 72
#define INST242_W 5
#define INST242_H 4
// [243] hud-frame @ (97,146) 132x42
#define INST243_X 97
#define INST243_Y 146
#define INST243_W 132
#define INST243_H 42
// [244] hud-frame @ (94,142) 132x42
#define INST244_X 94
#define INST244_Y 142
#define INST244_W 132
#define INST244_H 42
// [245] hud-frame @ (94,142) 131x41
#define INST245_X 94
#define INST245_Y 142
#define INST245_W 131
#define INST245_H 41
// [246] hud-frame @ (95,143) 130x40
#define INST246_X 95
#define INST246_Y 143
#define INST246_W 130
#define INST246_H 40
// [247] shape-circle @ (96,144) 11x11
#define INST247_X 96
#define INST247_Y 144
#define INST247_W 11
#define INST247_H 11
// [248] shape-circle @ (97,145) 9x9
#define INST248_X 97
#define INST248_Y 145
#define INST248_W 9
#define INST248_H 9
// [249] shape-circle @ (98,146) 5x5
#define INST249_X 98
#define INST249_Y 146
#define INST249_W 5
#define INST249_H 5
// [250] shape-line @ (99,147) 4x4
#define INST250_X 99
#define INST250_Y 147
#define INST250_W 4
#define INST250_H 4
// [251] shape-circle @ (213,144) 11x11
#define INST251_X 213
#define INST251_Y 144
#define INST251_W 11
#define INST251_H 11
// [252] shape-circle @ (214,145) 9x9
#define INST252_X 214
#define INST252_Y 145
#define INST252_W 9
#define INST252_H 9
// [253] shape-circle @ (215,146) 5x5
#define INST253_X 215
#define INST253_Y 146
#define INST253_W 5
#define INST253_H 5
// [254] shape-line @ (217,146) 4x6
#define INST254_X 217
#define INST254_Y 146
#define INST254_W 4
#define INST254_H 6
// [255] shape-circle @ (96,171) 11x11
#define INST255_X 96
#define INST255_Y 171
#define INST255_W 11
#define INST255_H 11
// [256] shape-circle @ (97,172) 9x9
#define INST256_X 97
#define INST256_Y 172
#define INST256_W 9
#define INST256_H 9
// [257] shape-circle @ (98,173) 5x5
#define INST257_X 98
#define INST257_Y 173
#define INST257_W 5
#define INST257_H 5
// [258] shape-line @ (98,175) 6x4
#define INST258_X 98
#define INST258_Y 175
#define INST258_W 6
#define INST258_H 4
// [259] shape-circle @ (213,171) 11x11
#define INST259_X 213
#define INST259_Y 171
#define INST259_W 11
#define INST259_H 11
// [260] shape-circle @ (214,172) 9x9
#define INST260_X 214
#define INST260_Y 172
#define INST260_W 9
#define INST260_H 9
// [261] shape-circle @ (215,173) 5x5
#define INST261_X 215
#define INST261_Y 173
#define INST261_W 5
#define INST261_H 5
// [262] shape-line @ (215,176) 6x4
#define INST262_X 215
#define INST262_Y 176
#define INST262_W 6
#define INST262_H 4
// [263] heading-tape @ (108,146) 104x16
#define INST263_X 108
#define INST263_Y 146
#define INST263_W 104
#define INST263_H 16
// [264] mode-indicator @ (108,166) 104x12
#define INST264_X 108
#define INST264_Y 166
#define INST264_W 104
#define INST264_H 12
// [265] hud-frame @ (6,192) 314x48
#define INST265_X 6
#define INST265_Y 192
#define INST265_W 314
#define INST265_H 48
// [266] hud-frame @ (3,188) 314x48
#define INST266_X 3
#define INST266_Y 188
#define INST266_W 314
#define INST266_H 48
// [267] hud-frame @ (3,188) 313x47
#define INST267_X 3
#define INST267_Y 188
#define INST267_W 313
#define INST267_H 47
// [268] hud-frame @ (4,189) 312x46
#define INST268_X 4
#define INST268_Y 189
#define INST268_W 312
#define INST268_H 46
// [269] shape-circle @ (6,191) 11x11
#define INST269_X 6
#define INST269_Y 191
#define INST269_W 11
#define INST269_H 11
// [270] shape-circle @ (7,192) 9x9
#define INST270_X 7
#define INST270_Y 192
#define INST270_W 9
#define INST270_H 9
// [271] shape-circle @ (8,193) 5x5
#define INST271_X 8
#define INST271_Y 193
#define INST271_W 5
#define INST271_H 5
// [272] shape-line @ (9,194) 4x4
#define INST272_X 9
#define INST272_Y 194
#define INST272_W 4
#define INST272_H 4
// [273] shape-circle @ (303,191) 11x11
#define INST273_X 303
#define INST273_Y 191
#define INST273_W 11
#define INST273_H 11
// [274] shape-circle @ (304,192) 9x9
#define INST274_X 304
#define INST274_Y 192
#define INST274_W 9
#define INST274_H 9
// [275] shape-circle @ (305,193) 5x5
#define INST275_X 305
#define INST275_Y 193
#define INST275_W 5
#define INST275_H 5
// [276] shape-line @ (305,196) 6x4
#define INST276_X 305
#define INST276_Y 196
#define INST276_W 6
#define INST276_H 4
// [277] shape-circle @ (6,222) 11x11
#define INST277_X 6
#define INST277_Y 222
#define INST277_W 11
#define INST277_H 11
// [278] shape-circle @ (7,223) 9x9
#define INST278_X 7
#define INST278_Y 223
#define INST278_W 9
#define INST278_H 9
// [279] shape-circle @ (8,224) 5x5
#define INST279_X 8
#define INST279_Y 224
#define INST279_W 5
#define INST279_H 5
// [280] shape-line @ (8,226) 6x4
#define INST280_X 8
#define INST280_Y 226
#define INST280_W 6
#define INST280_H 4
// [281] shape-circle @ (303,222) 11x11
#define INST281_X 303
#define INST281_Y 222
#define INST281_W 11
#define INST281_H 11
// [282] shape-circle @ (304,223) 9x9
#define INST282_X 304
#define INST282_Y 223
#define INST282_W 9
#define INST282_H 9
// [283] shape-circle @ (305,224) 5x5
#define INST283_X 305
#define INST283_Y 224
#define INST283_W 5
#define INST283_H 5
// [284] shape-line @ (305,227) 6x4
#define INST284_X 305
#define INST284_Y 227
#define INST284_W 6
#define INST284_H 4
// [285] shape-rectangle @ (18,192) 56x18
#define INST285_X 18
#define INST285_Y 192
#define INST285_W 56
#define INST285_H 18
// [286] shape-rectangle @ (20,194) 54x16
#define INST286_X 20
#define INST286_Y 194
#define INST286_W 54
#define INST286_H 16
// [287] shape-rectangle @ (20,194) 52x14
#define INST287_X 20
#define INST287_Y 194
#define INST287_W 52
#define INST287_H 14
// [288] indicator @ (21,195) 50x12
#define INST288_X 21
#define INST288_Y 195
#define INST288_W 50
#define INST288_H 12
// [289] static-text @ (20,196) 52x10
#define INST289_X 20
#define INST289_Y 196
#define INST289_W 52
#define INST289_H 10
// [290] shape-rectangle @ (76,192) 56x18
#define INST290_X 76
#define INST290_Y 192
#define INST290_W 56
#define INST290_H 18
// [291] shape-rectangle @ (78,194) 54x16
#define INST291_X 78
#define INST291_Y 194
#define INST291_W 54
#define INST291_H 16
// [292] shape-rectangle @ (78,194) 52x14
#define INST292_X 78
#define INST292_Y 194
#define INST292_W 52
#define INST292_H 14
// [293] indicator @ (79,195) 50x12
#define INST293_X 79
#define INST293_Y 195
#define INST293_W 50
#define INST293_H 12
// [294] static-text @ (78,196) 52x10
#define INST294_X 78
#define INST294_Y 196
#define INST294_W 52
#define INST294_H 10
// [295] shape-rectangle @ (18,210) 56x18
#define INST295_X 18
#define INST295_Y 210
#define INST295_W 56
#define INST295_H 18
// [296] shape-rectangle @ (20,212) 54x16
#define INST296_X 20
#define INST296_Y 212
#define INST296_W 54
#define INST296_H 16
// [297] shape-rectangle @ (20,212) 52x14
#define INST297_X 20
#define INST297_Y 212
#define INST297_W 52
#define INST297_H 14
// [298] indicator @ (21,213) 50x12
#define INST298_X 21
#define INST298_Y 213
#define INST298_W 50
#define INST298_H 12
// [299] static-text @ (20,214) 52x10
#define INST299_X 20
#define INST299_Y 214
#define INST299_W 52
#define INST299_H 10
// [300] shape-rectangle @ (76,210) 56x18
#define INST300_X 76
#define INST300_Y 210
#define INST300_W 56
#define INST300_H 18
// [301] shape-rectangle @ (78,212) 54x16
#define INST301_X 78
#define INST301_Y 212
#define INST301_W 54
#define INST301_H 16
// [302] shape-rectangle @ (78,212) 52x14
#define INST302_X 78
#define INST302_Y 212
#define INST302_W 52
#define INST302_H 14
// [303] indicator @ (79,213) 50x12
#define INST303_X 79
#define INST303_Y 213
#define INST303_W 50
#define INST303_H 12
// [304] static-text @ (78,214) 52x10
#define INST304_X 78
#define INST304_Y 214
#define INST304_W 52
#define INST304_H 10
// [305] static-text @ (140,192) 50x10
#define INST305_X 140
#define INST305_Y 192
#define INST305_W 50
#define INST305_H 10
// [306] shape-rectangle @ (138,205) 54x24
#define INST306_X 138
#define INST306_Y 205
#define INST306_W 54
#define INST306_H 24
// [307] shape-rectangle @ (140,207) 52x22
#define INST307_X 140
#define INST307_Y 207
#define INST307_W 52
#define INST307_H 22
// [308] shape-rectangle @ (140,207) 50x20
#define INST308_X 140
#define INST308_Y 207
#define INST308_W 50
#define INST308_H 20
// [309] shape-rectangle @ (140,209) 50x16
#define INST309_X 140
#define INST309_Y 209
#define INST309_W 50
#define INST309_H 16
// [310] text-value @ (140,208) 49x18
#define INST310_X 140
#define INST310_Y 208
#define INST310_W 49
#define INST310_H 18
// [311] static-text @ (198,192) 50x10
#define INST311_X 198
#define INST311_Y 192
#define INST311_W 50
#define INST311_H 10
// [312] shape-rectangle @ (196,205) 54x24
#define INST312_X 196
#define INST312_Y 205
#define INST312_W 54
#define INST312_H 24
// [313] shape-rectangle @ (198,207) 52x22
#define INST313_X 198
#define INST313_Y 207
#define INST313_W 52
#define INST313_H 22
// [314] shape-rectangle @ (198,207) 50x20
#define INST314_X 198
#define INST314_Y 207
#define INST314_W 50
#define INST314_H 20
// [315] shape-rectangle @ (198,209) 50x16
#define INST315_X 198
#define INST315_Y 209
#define INST315_W 50
#define INST315_H 16
// [316] text-value @ (198,208) 49x18
#define INST316_X 198
#define INST316_Y 208
#define INST316_W 49
#define INST316_H 18
// [317] static-text @ (256,192) 42x10
#define INST317_X 256
#define INST317_Y 192
#define INST317_W 42
#define INST317_H 10
// [318] shape-rectangle @ (254,205) 46x24
#define INST318_X 254
#define INST318_Y 205
#define INST318_W 46
#define INST318_H 24
// [319] shape-rectangle @ (256,207) 44x22
#define INST319_X 256
#define INST319_Y 207
#define INST319_W 44
#define INST319_H 22
// [320] shape-rectangle @ (256,207) 42x20
#define INST320_X 256
#define INST320_Y 207
#define INST320_W 42
#define INST320_H 20
// [321] shape-rectangle @ (256,209) 42x16
#define INST321_X 256
#define INST321_Y 209
#define INST321_W 42
#define INST321_H 16
// [322] text-value @ (256,208) 41x18
#define INST322_X 256
#define INST322_Y 208
#define INST322_W 41
#define INST322_H 18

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
  draw_shape_line_34(INST34_X, INST34_Y, INST34_W, INST34_H);
  draw_shape_line_35(INST35_X, INST35_Y, INST35_W, INST35_H);
  draw_shape_line_36(INST36_X, INST36_Y, INST36_W, INST36_H);
  draw_shape_line_37(INST37_X, INST37_Y, INST37_W, INST37_H);
  draw_shape_line_38(INST38_X, INST38_Y, INST38_W, INST38_H);
  draw_shape_line_39(INST39_X, INST39_Y, INST39_W, INST39_H);
  draw_shape_rectangle_40(INST40_X, INST40_Y, INST40_W, INST40_H);
  draw_hud_frame_41(INST41_X, INST41_Y, INST41_W, INST41_H);
  draw_hud_frame_42(INST42_X, INST42_Y, INST42_W, INST42_H);
  draw_hud_frame_43(INST43_X, INST43_Y, INST43_W, INST43_H);
  draw_hud_frame_44(INST44_X, INST44_Y, INST44_W, INST44_H);
  draw_shape_circle_45(INST45_X, INST45_Y, INST45_W, INST45_H);
  draw_shape_circle_46(INST46_X, INST46_Y, INST46_W, INST46_H);
  draw_shape_circle_47(INST47_X, INST47_Y, INST47_W, INST47_H);
  draw_shape_circle_48(INST48_X, INST48_Y, INST48_W, INST48_H);
  draw_shape_circle_49(INST49_X, INST49_Y, INST49_W, INST49_H);
  draw_shape_circle_50(INST50_X, INST50_Y, INST50_W, INST50_H);
  draw_shape_circle_51(INST51_X, INST51_Y, INST51_W, INST51_H);
  draw_shape_circle_52(INST52_X, INST52_Y, INST52_W, INST52_H);
  draw_shape_line_53(INST53_X, INST53_Y, INST53_W, INST53_H);
  draw_shape_circle_54(INST54_X, INST54_Y, INST54_W, INST54_H);
  draw_shape_circle_55(INST55_X, INST55_Y, INST55_W, INST55_H);
  draw_shape_circle_56(INST56_X, INST56_Y, INST56_W, INST56_H);
  draw_shape_line_57(INST57_X, INST57_Y, INST57_W, INST57_H);
  draw_shape_circle_58(INST58_X, INST58_Y, INST58_W, INST58_H);
  draw_shape_circle_59(INST59_X, INST59_Y, INST59_W, INST59_H);
  draw_shape_circle_60(INST60_X, INST60_Y, INST60_W, INST60_H);
  draw_shape_line_61(INST61_X, INST61_Y, INST61_W, INST61_H);
  draw_shape_circle_62(INST62_X, INST62_Y, INST62_W, INST62_H);
  draw_shape_circle_63(INST63_X, INST63_Y, INST63_W, INST63_H);
  draw_shape_circle_64(INST64_X, INST64_Y, INST64_W, INST64_H);
  draw_shape_line_65(INST65_X, INST65_Y, INST65_W, INST65_H);
  draw_attitude_sphere_66(INST66_X, INST66_Y, INST66_W, INST66_H);
  draw_shape_line_67(INST67_X, INST67_Y, INST67_W, INST67_H);
  draw_shape_line_68(INST68_X, INST68_Y, INST68_W, INST68_H);
  draw_shape_line_69(INST69_X, INST69_Y, INST69_W, INST69_H);
  draw_shape_line_70(INST70_X, INST70_Y, INST70_W, INST70_H);
  draw_shape_line_71(INST71_X, INST71_Y, INST71_W, INST71_H);
  draw_shape_line_72(INST72_X, INST72_Y, INST72_W, INST72_H);
  draw_shape_line_73(INST73_X, INST73_Y, INST73_W, INST73_H);
  draw_shape_line_74(INST74_X, INST74_Y, INST74_W, INST74_H);
  draw_hud_frame_75(INST75_X, INST75_Y, INST75_W, INST75_H);
  draw_hud_frame_76(INST76_X, INST76_Y, INST76_W, INST76_H);
  draw_hud_frame_77(INST77_X, INST77_Y, INST77_W, INST77_H);
  draw_hud_frame_78(INST78_X, INST78_Y, INST78_W, INST78_H);
  draw_shape_circle_79(INST79_X, INST79_Y, INST79_W, INST79_H);
  draw_shape_circle_80(INST80_X, INST80_Y, INST80_W, INST80_H);
  draw_shape_circle_81(INST81_X, INST81_Y, INST81_W, INST81_H);
  draw_shape_circle_82(INST82_X, INST82_Y, INST82_W, INST82_H);
  draw_shape_circle_83(INST83_X, INST83_Y, INST83_W, INST83_H);
  draw_shape_circle_84(INST84_X, INST84_Y, INST84_W, INST84_H);
  draw_shape_circle_85(INST85_X, INST85_Y, INST85_W, INST85_H);
  draw_shape_circle_86(INST86_X, INST86_Y, INST86_W, INST86_H);
  draw_shape_line_87(INST87_X, INST87_Y, INST87_W, INST87_H);
  draw_shape_circle_88(INST88_X, INST88_Y, INST88_W, INST88_H);
  draw_shape_circle_89(INST89_X, INST89_Y, INST89_W, INST89_H);
  draw_shape_circle_90(INST90_X, INST90_Y, INST90_W, INST90_H);
  draw_shape_line_91(INST91_X, INST91_Y, INST91_W, INST91_H);
  draw_shape_circle_92(INST92_X, INST92_Y, INST92_W, INST92_H);
  draw_shape_circle_93(INST93_X, INST93_Y, INST93_W, INST93_H);
  draw_shape_circle_94(INST94_X, INST94_Y, INST94_W, INST94_H);
  draw_shape_line_95(INST95_X, INST95_Y, INST95_W, INST95_H);
  draw_shape_circle_96(INST96_X, INST96_Y, INST96_W, INST96_H);
  draw_shape_circle_97(INST97_X, INST97_Y, INST97_W, INST97_H);
  draw_shape_circle_98(INST98_X, INST98_Y, INST98_W, INST98_H);
  draw_shape_line_99(INST99_X, INST99_Y, INST99_W, INST99_H);
  draw_shape_line_100(INST100_X, INST100_Y, INST100_W, INST100_H);
  draw_shape_line_101(INST101_X, INST101_Y, INST101_W, INST101_H);
  draw_shape_line_102(INST102_X, INST102_Y, INST102_W, INST102_H);
  draw_shape_line_103(INST103_X, INST103_Y, INST103_W, INST103_H);
  draw_shape_line_104(INST104_X, INST104_Y, INST104_W, INST104_H);
  draw_shape_line_105(INST105_X, INST105_Y, INST105_W, INST105_H);
  draw_static_text_106(INST106_X, INST106_Y, INST106_W, INST106_H);
  draw_dial_107(INST107_X, INST107_Y, INST107_W, INST107_H);
  draw_dial_108(INST108_X, INST108_Y, INST108_W, INST108_H);
  draw_dial_109(INST109_X, INST109_Y, INST109_W, INST109_H);
  draw_dial_110(INST110_X, INST110_Y, INST110_W, INST110_H);
  draw_shape_circle_111(INST111_X, INST111_Y, INST111_W, INST111_H);
  draw_shape_line_112(INST112_X, INST112_Y, INST112_W, INST112_H);
  draw_shape_line_113(INST113_X, INST113_Y, INST113_W, INST113_H);
  draw_shape_line_114(INST114_X, INST114_Y, INST114_W, INST114_H);
  draw_shape_line_115(INST115_X, INST115_Y, INST115_W, INST115_H);
  draw_shape_line_116(INST116_X, INST116_Y, INST116_W, INST116_H);
  draw_shape_line_117(INST117_X, INST117_Y, INST117_W, INST117_H);
  draw_shape_line_118(INST118_X, INST118_Y, INST118_W, INST118_H);
  draw_shape_line_119(INST119_X, INST119_Y, INST119_W, INST119_H);
  draw_hud_frame_120(INST120_X, INST120_Y, INST120_W, INST120_H);
  draw_hud_frame_121(INST121_X, INST121_Y, INST121_W, INST121_H);
  draw_hud_frame_122(INST122_X, INST122_Y, INST122_W, INST122_H);
  draw_hud_frame_123(INST123_X, INST123_Y, INST123_W, INST123_H);
  draw_shape_circle_124(INST124_X, INST124_Y, INST124_W, INST124_H);
  draw_shape_circle_125(INST125_X, INST125_Y, INST125_W, INST125_H);
  draw_shape_circle_126(INST126_X, INST126_Y, INST126_W, INST126_H);
  draw_shape_circle_127(INST127_X, INST127_Y, INST127_W, INST127_H);
  draw_shape_circle_128(INST128_X, INST128_Y, INST128_W, INST128_H);
  draw_shape_circle_129(INST129_X, INST129_Y, INST129_W, INST129_H);
  draw_shape_circle_130(INST130_X, INST130_Y, INST130_W, INST130_H);
  draw_shape_circle_131(INST131_X, INST131_Y, INST131_W, INST131_H);
  draw_shape_line_132(INST132_X, INST132_Y, INST132_W, INST132_H);
  draw_shape_circle_133(INST133_X, INST133_Y, INST133_W, INST133_H);
  draw_shape_circle_134(INST134_X, INST134_Y, INST134_W, INST134_H);
  draw_shape_circle_135(INST135_X, INST135_Y, INST135_W, INST135_H);
  draw_shape_line_136(INST136_X, INST136_Y, INST136_W, INST136_H);
  draw_shape_circle_137(INST137_X, INST137_Y, INST137_W, INST137_H);
  draw_shape_circle_138(INST138_X, INST138_Y, INST138_W, INST138_H);
  draw_shape_circle_139(INST139_X, INST139_Y, INST139_W, INST139_H);
  draw_shape_line_140(INST140_X, INST140_Y, INST140_W, INST140_H);
  draw_shape_circle_141(INST141_X, INST141_Y, INST141_W, INST141_H);
  draw_shape_circle_142(INST142_X, INST142_Y, INST142_W, INST142_H);
  draw_shape_circle_143(INST143_X, INST143_Y, INST143_W, INST143_H);
  draw_shape_line_144(INST144_X, INST144_Y, INST144_W, INST144_H);
  draw_shape_line_145(INST145_X, INST145_Y, INST145_W, INST145_H);
  draw_shape_line_146(INST146_X, INST146_Y, INST146_W, INST146_H);
  draw_shape_line_147(INST147_X, INST147_Y, INST147_W, INST147_H);
  draw_shape_line_148(INST148_X, INST148_Y, INST148_W, INST148_H);
  draw_shape_line_149(INST149_X, INST149_Y, INST149_W, INST149_H);
  draw_shape_line_150(INST150_X, INST150_Y, INST150_W, INST150_H);
  draw_static_text_151(INST151_X, INST151_Y, INST151_W, INST151_H);
  draw_dial_152(INST152_X, INST152_Y, INST152_W, INST152_H);
  draw_dial_153(INST153_X, INST153_Y, INST153_W, INST153_H);
  draw_dial_154(INST154_X, INST154_Y, INST154_W, INST154_H);
  draw_dial_155(INST155_X, INST155_Y, INST155_W, INST155_H);
  draw_shape_circle_156(INST156_X, INST156_Y, INST156_W, INST156_H);
  draw_shape_line_157(INST157_X, INST157_Y, INST157_W, INST157_H);
  draw_shape_line_158(INST158_X, INST158_Y, INST158_W, INST158_H);
  draw_shape_line_159(INST159_X, INST159_Y, INST159_W, INST159_H);
  draw_shape_line_160(INST160_X, INST160_Y, INST160_W, INST160_H);
  draw_shape_line_161(INST161_X, INST161_Y, INST161_W, INST161_H);
  draw_shape_line_162(INST162_X, INST162_Y, INST162_W, INST162_H);
  draw_shape_line_163(INST163_X, INST163_Y, INST163_W, INST163_H);
  draw_shape_line_164(INST164_X, INST164_Y, INST164_W, INST164_H);
  draw_hud_frame_165(INST165_X, INST165_Y, INST165_W, INST165_H);
  draw_hud_frame_166(INST166_X, INST166_Y, INST166_W, INST166_H);
  draw_hud_frame_167(INST167_X, INST167_Y, INST167_W, INST167_H);
  draw_hud_frame_168(INST168_X, INST168_Y, INST168_W, INST168_H);
  draw_shape_circle_169(INST169_X, INST169_Y, INST169_W, INST169_H);
  draw_shape_circle_170(INST170_X, INST170_Y, INST170_W, INST170_H);
  draw_shape_circle_171(INST171_X, INST171_Y, INST171_W, INST171_H);
  draw_shape_circle_172(INST172_X, INST172_Y, INST172_W, INST172_H);
  draw_shape_circle_173(INST173_X, INST173_Y, INST173_W, INST173_H);
  draw_shape_circle_174(INST174_X, INST174_Y, INST174_W, INST174_H);
  draw_shape_circle_175(INST175_X, INST175_Y, INST175_W, INST175_H);
  draw_shape_circle_176(INST176_X, INST176_Y, INST176_W, INST176_H);
  draw_shape_line_177(INST177_X, INST177_Y, INST177_W, INST177_H);
  draw_shape_circle_178(INST178_X, INST178_Y, INST178_W, INST178_H);
  draw_shape_circle_179(INST179_X, INST179_Y, INST179_W, INST179_H);
  draw_shape_circle_180(INST180_X, INST180_Y, INST180_W, INST180_H);
  draw_shape_line_181(INST181_X, INST181_Y, INST181_W, INST181_H);
  draw_shape_circle_182(INST182_X, INST182_Y, INST182_W, INST182_H);
  draw_shape_circle_183(INST183_X, INST183_Y, INST183_W, INST183_H);
  draw_shape_circle_184(INST184_X, INST184_Y, INST184_W, INST184_H);
  draw_shape_line_185(INST185_X, INST185_Y, INST185_W, INST185_H);
  draw_shape_circle_186(INST186_X, INST186_Y, INST186_W, INST186_H);
  draw_shape_circle_187(INST187_X, INST187_Y, INST187_W, INST187_H);
  draw_shape_circle_188(INST188_X, INST188_Y, INST188_W, INST188_H);
  draw_shape_line_189(INST189_X, INST189_Y, INST189_W, INST189_H);
  draw_static_text_190(INST190_X, INST190_Y, INST190_W, INST190_H);
  draw_dial_191(INST191_X, INST191_Y, INST191_W, INST191_H);
  draw_dial_192(INST192_X, INST192_Y, INST192_W, INST192_H);
  draw_dial_193(INST193_X, INST193_Y, INST193_W, INST193_H);
  draw_dial_194(INST194_X, INST194_Y, INST194_W, INST194_H);
  draw_shape_circle_195(INST195_X, INST195_Y, INST195_W, INST195_H);
  draw_shape_line_196(INST196_X, INST196_Y, INST196_W, INST196_H);
  draw_shape_line_197(INST197_X, INST197_Y, INST197_W, INST197_H);
  draw_shape_line_198(INST198_X, INST198_Y, INST198_W, INST198_H);
  draw_shape_line_199(INST199_X, INST199_Y, INST199_W, INST199_H);
  draw_shape_line_200(INST200_X, INST200_Y, INST200_W, INST200_H);
  draw_shape_line_201(INST201_X, INST201_Y, INST201_W, INST201_H);
  draw_shape_line_202(INST202_X, INST202_Y, INST202_W, INST202_H);
  draw_shape_line_203(INST203_X, INST203_Y, INST203_W, INST203_H);
  draw_hud_frame_204(INST204_X, INST204_Y, INST204_W, INST204_H);
  draw_hud_frame_205(INST205_X, INST205_Y, INST205_W, INST205_H);
  draw_hud_frame_206(INST206_X, INST206_Y, INST206_W, INST206_H);
  draw_hud_frame_207(INST207_X, INST207_Y, INST207_W, INST207_H);
  draw_shape_circle_208(INST208_X, INST208_Y, INST208_W, INST208_H);
  draw_shape_circle_209(INST209_X, INST209_Y, INST209_W, INST209_H);
  draw_shape_circle_210(INST210_X, INST210_Y, INST210_W, INST210_H);
  draw_shape_circle_211(INST211_X, INST211_Y, INST211_W, INST211_H);
  draw_shape_circle_212(INST212_X, INST212_Y, INST212_W, INST212_H);
  draw_shape_circle_213(INST213_X, INST213_Y, INST213_W, INST213_H);
  draw_shape_circle_214(INST214_X, INST214_Y, INST214_W, INST214_H);
  draw_shape_circle_215(INST215_X, INST215_Y, INST215_W, INST215_H);
  draw_shape_line_216(INST216_X, INST216_Y, INST216_W, INST216_H);
  draw_shape_circle_217(INST217_X, INST217_Y, INST217_W, INST217_H);
  draw_shape_circle_218(INST218_X, INST218_Y, INST218_W, INST218_H);
  draw_shape_circle_219(INST219_X, INST219_Y, INST219_W, INST219_H);
  draw_shape_line_220(INST220_X, INST220_Y, INST220_W, INST220_H);
  draw_shape_circle_221(INST221_X, INST221_Y, INST221_W, INST221_H);
  draw_shape_circle_222(INST222_X, INST222_Y, INST222_W, INST222_H);
  draw_shape_circle_223(INST223_X, INST223_Y, INST223_W, INST223_H);
  draw_shape_line_224(INST224_X, INST224_Y, INST224_W, INST224_H);
  draw_shape_circle_225(INST225_X, INST225_Y, INST225_W, INST225_H);
  draw_shape_circle_226(INST226_X, INST226_Y, INST226_W, INST226_H);
  draw_shape_circle_227(INST227_X, INST227_Y, INST227_W, INST227_H);
  draw_shape_line_228(INST228_X, INST228_Y, INST228_W, INST228_H);
  draw_altimeter_dial_229(INST229_X, INST229_Y, INST229_W, INST229_H);
  draw_shape_rectangle_230(INST230_X, INST230_Y, INST230_W, INST230_H);
  draw_shape_rectangle_231(INST231_X, INST231_Y, INST231_W, INST231_H);
  draw_shape_rectangle_232(INST232_X, INST232_Y, INST232_W, INST232_H);
  draw_shape_rectangle_233(INST233_X, INST233_Y, INST233_W, INST233_H);
  draw_text_value_234(INST234_X, INST234_Y, INST234_W, INST234_H);
  draw_shape_line_235(INST235_X, INST235_Y, INST235_W, INST235_H);
  draw_shape_line_236(INST236_X, INST236_Y, INST236_W, INST236_H);
  draw_shape_line_237(INST237_X, INST237_Y, INST237_W, INST237_H);
  draw_shape_line_238(INST238_X, INST238_Y, INST238_W, INST238_H);
  draw_shape_line_239(INST239_X, INST239_Y, INST239_W, INST239_H);
  draw_shape_line_240(INST240_X, INST240_Y, INST240_W, INST240_H);
  draw_shape_line_241(INST241_X, INST241_Y, INST241_W, INST241_H);
  draw_shape_line_242(INST242_X, INST242_Y, INST242_W, INST242_H);
  draw_hud_frame_243(INST243_X, INST243_Y, INST243_W, INST243_H);
  draw_hud_frame_244(INST244_X, INST244_Y, INST244_W, INST244_H);
  draw_hud_frame_245(INST245_X, INST245_Y, INST245_W, INST245_H);
  draw_hud_frame_246(INST246_X, INST246_Y, INST246_W, INST246_H);
  draw_shape_circle_247(INST247_X, INST247_Y, INST247_W, INST247_H);
  draw_shape_circle_248(INST248_X, INST248_Y, INST248_W, INST248_H);
  draw_shape_circle_249(INST249_X, INST249_Y, INST249_W, INST249_H);
  draw_shape_line_250(INST250_X, INST250_Y, INST250_W, INST250_H);
  draw_shape_circle_251(INST251_X, INST251_Y, INST251_W, INST251_H);
  draw_shape_circle_252(INST252_X, INST252_Y, INST252_W, INST252_H);
  draw_shape_circle_253(INST253_X, INST253_Y, INST253_W, INST253_H);
  draw_shape_line_254(INST254_X, INST254_Y, INST254_W, INST254_H);
  draw_shape_circle_255(INST255_X, INST255_Y, INST255_W, INST255_H);
  draw_shape_circle_256(INST256_X, INST256_Y, INST256_W, INST256_H);
  draw_shape_circle_257(INST257_X, INST257_Y, INST257_W, INST257_H);
  draw_shape_line_258(INST258_X, INST258_Y, INST258_W, INST258_H);
  draw_shape_circle_259(INST259_X, INST259_Y, INST259_W, INST259_H);
  draw_shape_circle_260(INST260_X, INST260_Y, INST260_W, INST260_H);
  draw_shape_circle_261(INST261_X, INST261_Y, INST261_W, INST261_H);
  draw_shape_line_262(INST262_X, INST262_Y, INST262_W, INST262_H);
  draw_heading_tape_263(INST263_X, INST263_Y, INST263_W, INST263_H);
  draw_mode_indicator_264(INST264_X, INST264_Y, INST264_W, INST264_H);
  draw_hud_frame_265(INST265_X, INST265_Y, INST265_W, INST265_H);
  draw_hud_frame_266(INST266_X, INST266_Y, INST266_W, INST266_H);
  draw_hud_frame_267(INST267_X, INST267_Y, INST267_W, INST267_H);
  draw_hud_frame_268(INST268_X, INST268_Y, INST268_W, INST268_H);
  draw_shape_circle_269(INST269_X, INST269_Y, INST269_W, INST269_H);
  draw_shape_circle_270(INST270_X, INST270_Y, INST270_W, INST270_H);
  draw_shape_circle_271(INST271_X, INST271_Y, INST271_W, INST271_H);
  draw_shape_line_272(INST272_X, INST272_Y, INST272_W, INST272_H);
  draw_shape_circle_273(INST273_X, INST273_Y, INST273_W, INST273_H);
  draw_shape_circle_274(INST274_X, INST274_Y, INST274_W, INST274_H);
  draw_shape_circle_275(INST275_X, INST275_Y, INST275_W, INST275_H);
  draw_shape_line_276(INST276_X, INST276_Y, INST276_W, INST276_H);
  draw_shape_circle_277(INST277_X, INST277_Y, INST277_W, INST277_H);
  draw_shape_circle_278(INST278_X, INST278_Y, INST278_W, INST278_H);
  draw_shape_circle_279(INST279_X, INST279_Y, INST279_W, INST279_H);
  draw_shape_line_280(INST280_X, INST280_Y, INST280_W, INST280_H);
  draw_shape_circle_281(INST281_X, INST281_Y, INST281_W, INST281_H);
  draw_shape_circle_282(INST282_X, INST282_Y, INST282_W, INST282_H);
  draw_shape_circle_283(INST283_X, INST283_Y, INST283_W, INST283_H);
  draw_shape_line_284(INST284_X, INST284_Y, INST284_W, INST284_H);
  draw_shape_rectangle_285(INST285_X, INST285_Y, INST285_W, INST285_H);
  draw_shape_rectangle_286(INST286_X, INST286_Y, INST286_W, INST286_H);
  draw_shape_rectangle_287(INST287_X, INST287_Y, INST287_W, INST287_H);
  draw_indicator_288(INST288_X, INST288_Y, INST288_W, INST288_H);
  draw_static_text_289(INST289_X, INST289_Y, INST289_W, INST289_H);
  draw_shape_rectangle_290(INST290_X, INST290_Y, INST290_W, INST290_H);
  draw_shape_rectangle_291(INST291_X, INST291_Y, INST291_W, INST291_H);
  draw_shape_rectangle_292(INST292_X, INST292_Y, INST292_W, INST292_H);
  draw_indicator_293(INST293_X, INST293_Y, INST293_W, INST293_H);
  draw_static_text_294(INST294_X, INST294_Y, INST294_W, INST294_H);
  draw_shape_rectangle_295(INST295_X, INST295_Y, INST295_W, INST295_H);
  draw_shape_rectangle_296(INST296_X, INST296_Y, INST296_W, INST296_H);
  draw_shape_rectangle_297(INST297_X, INST297_Y, INST297_W, INST297_H);
  draw_indicator_298(INST298_X, INST298_Y, INST298_W, INST298_H);
  draw_static_text_299(INST299_X, INST299_Y, INST299_W, INST299_H);
  draw_shape_rectangle_300(INST300_X, INST300_Y, INST300_W, INST300_H);
  draw_shape_rectangle_301(INST301_X, INST301_Y, INST301_W, INST301_H);
  draw_shape_rectangle_302(INST302_X, INST302_Y, INST302_W, INST302_H);
  draw_indicator_303(INST303_X, INST303_Y, INST303_W, INST303_H);
  draw_static_text_304(INST304_X, INST304_Y, INST304_W, INST304_H);
  draw_static_text_305(INST305_X, INST305_Y, INST305_W, INST305_H);
  draw_shape_rectangle_306(INST306_X, INST306_Y, INST306_W, INST306_H);
  draw_shape_rectangle_307(INST307_X, INST307_Y, INST307_W, INST307_H);
  draw_shape_rectangle_308(INST308_X, INST308_Y, INST308_W, INST308_H);
  draw_shape_rectangle_309(INST309_X, INST309_Y, INST309_W, INST309_H);
  draw_text_value_310(INST310_X, INST310_Y, INST310_W, INST310_H);
  draw_static_text_311(INST311_X, INST311_Y, INST311_W, INST311_H);
  draw_shape_rectangle_312(INST312_X, INST312_Y, INST312_W, INST312_H);
  draw_shape_rectangle_313(INST313_X, INST313_Y, INST313_W, INST313_H);
  draw_shape_rectangle_314(INST314_X, INST314_Y, INST314_W, INST314_H);
  draw_shape_rectangle_315(INST315_X, INST315_Y, INST315_W, INST315_H);
  draw_text_value_316(INST316_X, INST316_Y, INST316_W, INST316_H);
  draw_static_text_317(INST317_X, INST317_Y, INST317_W, INST317_H);
  draw_shape_rectangle_318(INST318_X, INST318_Y, INST318_W, INST318_H);
  draw_shape_rectangle_319(INST319_X, INST319_Y, INST319_W, INST319_H);
  draw_shape_rectangle_320(INST320_X, INST320_Y, INST320_W, INST320_H);
  draw_shape_rectangle_321(INST321_X, INST321_Y, INST321_W, INST321_H);
  draw_text_value_322(INST322_X, INST322_Y, INST322_W, INST322_H);
  if (showNoData()) drawTxt("NO DATA", 24, 320/2, 240/2, 1, 1, 0xFFFF, 0xC000, 12, 6);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #7:  ----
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #8:  ----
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #9:  ----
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #10:  ----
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #11:  ----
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #12:  ----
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #13:  ----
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #40:  ----
void draw_shape_line_34(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #41:  ----
void draw_shape_line_35(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #42:  ----
void draw_shape_line_36(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x23EF;
  uint16_t ladderColor= 0x23EF;
  uint16_t ladderColorUp   = 0x23EF;
  uint16_t ladderColorDown = 0x23EF;
  uint16_t ladderLineColorUp   = 0x23EF;
  uint16_t ladderLineColorDown = 0x23EF;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x23EF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #43:  ----
void draw_shape_line_37(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #44:  ----
void draw_shape_line_38(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #45:  ----
void draw_shape_line_39(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5D95;
  uint16_t ladderColor= 0x5D95;
  uint16_t ladderColorUp   = 0x5D95;
  uint16_t ladderColorDown = 0x5D95;
  uint16_t ladderLineColorUp   = 0x5D95;
  uint16_t ladderLineColorDown = 0x5D95;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5D95;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-rectangle #46:  ----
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
  uint16_t fillColor = 0xF7BD;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- hud-frame #47:  ----
void draw_hud_frame_41(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 119, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 119, y + 0, x + 131, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 131, y + 12, x + 131, y + 121, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 131, y + 121, x + 119, y + 133, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 119, y + 133, x + 12, y + 133, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 133, x + 0, y + 121, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 121, x + 0, y + 12, 1, hfLine);
}

// ---- hud-frame #48:  ----
void draw_hud_frame_42(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 119, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 119, y + 0, x + 131, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 131, y + 12, x + 131, y + 121, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 131, y + 121, x + 119, y + 133, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 119, y + 133, x + 12, y + 133, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 133, x + 0, y + 121, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 121, x + 0, y + 12, 1, hfLine);
}

// ---- hud-frame #49:  ----
void draw_hud_frame_43(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 118, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 118, y + 0, x + 130, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 130, y + 12, x + 130, y + 120, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 130, y + 120, x + 118, y + 132, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 118, y + 132, x + 12, y + 132, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 132, x + 0, y + 120, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 120, x + 0, y + 12, 1, hfLine);
}

// ---- hud-frame #50:  ----
void draw_hud_frame_44(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      int ri = yy < 12 ? 12 - yy : (yy > h-1-12 ? yy - (h-1-12) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 12, x + 12, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 12, y + 0, x + 117, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 117, y + 0, x + 129, y + 12, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 129, y + 12, x + 129, y + 119, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 129, y + 119, x + 117, y + 131, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 117, y + 131, x + 12, y + 131, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 12, y + 131, x + 0, y + 119, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 119, x + 0, y + 12, 1, hfLine);
}

// ---- shape-circle #51:  ----
void draw_shape_circle_45(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x7BEF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #52:  ----
void draw_shape_circle_46(int x, int y, int w, int h) {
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

// ---- shape-circle #53:  ----
void draw_shape_circle_47(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10A2;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #54:  ----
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
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #55:  ----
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
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #56:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #57:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #58:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #59:  ----
void draw_shape_line_53(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #60:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #61:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #62:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #63:  ----
void draw_shape_line_57(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #64:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #65:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #66:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #67:  ----
void draw_shape_line_61(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #68:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #69:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #70:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #71:  ----
void draw_shape_line_65(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- attitude-sphere #72: ATTITUDE.roll ----
void draw_attitude_sphere_66(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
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
  uint16_t gndColor   = 0x69E3;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFAC3;
  uint16_t northColor = 0xFAC7;

  ;

  // --- Attitude Sphere (sizes and shades are fixed at design time) ---
  float yaw = mav.heading, pitch = mav.pitch, roll = mav.roll;
  static const uint16_t PAL[72] = {0x1125,0x21A8,0x2A4B,0x3AEE,0x4371,0x5414,0x5CB7,0x653A,0x75DC,0x963C,0xAE9D,0xC71E,0x1060,0x2081,0x28C1,0x3101,0x4122,0x4962,0x51A3,0x61C3,0x7245,0x8B6A,0xAC6F,0xC594,0x31C7,0x4A6A,0x5B2C,0x6BCF,0x7C72,0x9515,0xA5B7,0xB65A,0xC6DC,0xD71D,0xDF5D,0xE79E,0x3185,0x4207,0x5A89,0x6B0A,0x7B8C,0x8C0E,0xA490,0xB511,0xC593,0xCE16,0xDE78,0xE6FA,0x738E,0x8430,0x94B2,0xAD55,0xBDF7,0xCE79,0xE71C,0xF79E,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0x7143,0x8163,0x91A4,0xA9E5,0xBA05,0xCA46,0xE266,0xF2A7,0xFB08,0xFC0D,0xFCF1,0xFDF6};
  static const AttSphere S = {43, 48, 57, 0, 8, true, true, true,
    0xFF09, 0x7324, 0xFAC7, 0xFFFF, 0xF79C, 0x4A6A, 0xFAC3, 0xFFFF,
    8.0f, 0, 0};
  S.draw(x, y, w, h, yaw, pitch, roll, PAL);
}

// ---- shape-line #73:  ----
void draw_shape_line_67(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #74:  ----
void draw_shape_line_68(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #75:  ----
void draw_shape_line_69(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #76:  ----
void draw_shape_line_70(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #77:  ----
void draw_shape_line_71(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #78:  ----
void draw_shape_line_72(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #79:  ----
void draw_shape_line_73(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #80:  ----
void draw_shape_line_74(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- hud-frame #81:  ----
void draw_hud_frame_75(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #82:  ----
void draw_hud_frame_76(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #83:  ----
void draw_hud_frame_77(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 78, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 78, y + 0, x + 86, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 86, y + 8, x + 86, y + 78, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 86, y + 78, x + 78, y + 86, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 78, y + 86, x + 8, y + 86, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 86, x + 0, y + 78, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 78, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #84:  ----
void draw_hud_frame_78(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 77, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 77, y + 0, x + 85, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 85, y + 8, x + 85, y + 77, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 85, y + 77, x + 77, y + 85, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 77, y + 85, x + 8, y + 85, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 85, x + 0, y + 77, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 77, x + 0, y + 8, 1, hfLine);
}

// ---- shape-circle #85:  ----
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
  uint16_t fillColor = 0x7BEF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #86:  ----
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #87:  ----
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
  uint16_t fillColor = 0x10A2;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #88:  ----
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
  uint16_t fillColor = 0x0041;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #89:  ----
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
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #90:  ----
void draw_shape_circle_84(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #91:  ----
void draw_shape_circle_85(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #92:  ----
void draw_shape_circle_86(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #93:  ----
void draw_shape_line_87(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #94:  ----
void draw_shape_circle_88(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #95:  ----
void draw_shape_circle_89(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #96:  ----
void draw_shape_circle_90(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #97:  ----
void draw_shape_line_91(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-circle #98:  ----
void draw_shape_circle_92(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #99:  ----
void draw_shape_circle_93(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #100:  ----
void draw_shape_circle_94(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #101:  ----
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #102:  ----
void draw_shape_circle_96(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #103:  ----
void draw_shape_circle_97(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #104:  ----
void draw_shape_circle_98(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #105:  ----
void draw_shape_line_99(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #106:  ----
void draw_shape_line_100(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xF9C5;
  uint16_t ladderColor= 0xF9C5;
  uint16_t ladderColorUp   = 0xF9C5;
  uint16_t ladderColorDown = 0xF9C5;
  uint16_t ladderLineColorUp   = 0xF9C5;
  uint16_t ladderLineColorDown = 0xF9C5;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF9C5;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #107:  ----
void draw_shape_line_101(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xF9C5;
  uint16_t ladderColor= 0xF9C5;
  uint16_t ladderColorUp   = 0xF9C5;
  uint16_t ladderColorDown = 0xF9C5;
  uint16_t ladderLineColorUp   = 0xF9C5;
  uint16_t ladderLineColorDown = 0xF9C5;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF9C5;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #108:  ----
void draw_shape_line_102(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xF9C5;
  uint16_t ladderColor= 0xF9C5;
  uint16_t ladderColorUp   = 0xF9C5;
  uint16_t ladderColorDown = 0xF9C5;
  uint16_t ladderLineColorUp   = 0xF9C5;
  uint16_t ladderLineColorDown = 0xF9C5;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF9C5;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #109:  ----
void draw_shape_line_103(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xF9C5;
  uint16_t ladderColor= 0xF9C5;
  uint16_t ladderColorUp   = 0xF9C5;
  uint16_t ladderColorDown = 0xF9C5;
  uint16_t ladderLineColorUp   = 0xF9C5;
  uint16_t ladderLineColorDown = 0xF9C5;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF9C5;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #110:  ----
void draw_shape_line_104(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xF9C5;
  uint16_t ladderColor= 0xF9C5;
  uint16_t ladderColorUp   = 0xF9C5;
  uint16_t ladderColorDown = 0xF9C5;
  uint16_t ladderLineColorUp   = 0xF9C5;
  uint16_t ladderLineColorDown = 0xF9C5;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF9C5;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #111:  ----
void draw_shape_line_105(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xF9C5;
  uint16_t ladderColor= 0xF9C5;
  uint16_t ladderColorUp   = 0xF9C5;
  uint16_t ladderColorDown = 0xF9C5;
  uint16_t ladderLineColorUp   = 0xF9C5;
  uint16_t ladderLineColorDown = 0xF9C5;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xF9C5;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #112:  ----
void draw_static_text_106(int x, int y, int w, int h) {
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
  drawTxt("KM/H", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #113: VFR_HUD.groundspeed ----
void draw_dial_107(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF77C;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF77C;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 160;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= true;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 40; float minorTick = 8;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 3;
  int labelInset = 7;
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
  uint16_t minorTickColor = 0xF77C;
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
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 7 : 3;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 8.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #114: VFR_HUD.groundspeed ----
void draw_dial_108(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x0000;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0x0000;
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
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 160;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 40; float minorTick = 40;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #115: VFR_HUD.groundspeed ----
void draw_dial_109(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xBDF7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xBDF7;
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
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 160;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 40; float minorTick = 40;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #116: VFR_HUD.groundspeed ----
void draw_dial_110(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFFFF;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xFFFF;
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
  float valRaw = (mav.groundspeed * 3.600000f), value = nz(valRaw);
  float minV = 0, maxV = 160;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 40; float minorTick = 40;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #117:  ----
void draw_shape_circle_111(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB596;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #118:  ----
void draw_shape_line_112(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #119:  ----
void draw_shape_line_113(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #120:  ----
void draw_shape_line_114(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #121:  ----
void draw_shape_line_115(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #122:  ----
void draw_shape_line_116(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #123:  ----
void draw_shape_line_117(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #124:  ----
void draw_shape_line_118(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #125:  ----
void draw_shape_line_119(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- hud-frame #126:  ----
void draw_hud_frame_120(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #127:  ----
void draw_hud_frame_121(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #128:  ----
void draw_hud_frame_122(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 78, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 78, y + 0, x + 86, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 86, y + 8, x + 86, y + 78, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 86, y + 78, x + 78, y + 86, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 78, y + 86, x + 8, y + 86, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 86, x + 0, y + 78, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 78, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #129:  ----
void draw_hud_frame_123(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 77, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 77, y + 0, x + 85, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 85, y + 8, x + 85, y + 77, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 85, y + 77, x + 77, y + 85, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 77, y + 85, x + 8, y + 85, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 85, x + 0, y + 77, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 77, x + 0, y + 8, 1, hfLine);
}

// ---- shape-circle #130:  ----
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
  uint16_t fillColor = 0x7BEF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #131:  ----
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #132:  ----
void draw_shape_circle_126(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10A2;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #133:  ----
void draw_shape_circle_127(int x, int y, int w, int h) {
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

// ---- shape-circle #134:  ----
void draw_shape_circle_128(int x, int y, int w, int h) {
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

// ---- shape-circle #135:  ----
void draw_shape_circle_129(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #136:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #137:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #138:  ----
void draw_shape_line_132(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #139:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #140:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #141:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #142:  ----
void draw_shape_line_136(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #143:  ----
void draw_shape_circle_137(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #144:  ----
void draw_shape_circle_138(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #145:  ----
void draw_shape_circle_139(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #146:  ----
void draw_shape_line_140(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #147:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #148:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #149:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #150:  ----
void draw_shape_line_144(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #151:  ----
void draw_shape_line_145(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFE43;
  uint16_t ladderColor= 0xFE43;
  uint16_t ladderColorUp   = 0xFE43;
  uint16_t ladderColorDown = 0xFE43;
  uint16_t ladderLineColorUp   = 0xFE43;
  uint16_t ladderLineColorDown = 0xFE43;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFE43;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #152:  ----
void draw_shape_line_146(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFE43;
  uint16_t ladderColor= 0xFE43;
  uint16_t ladderColorUp   = 0xFE43;
  uint16_t ladderColorDown = 0xFE43;
  uint16_t ladderLineColorUp   = 0xFE43;
  uint16_t ladderLineColorDown = 0xFE43;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFE43;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #153:  ----
void draw_shape_line_147(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFE43;
  uint16_t ladderColor= 0xFE43;
  uint16_t ladderColorUp   = 0xFE43;
  uint16_t ladderColorDown = 0xFE43;
  uint16_t ladderLineColorUp   = 0xFE43;
  uint16_t ladderLineColorDown = 0xFE43;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFE43;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #154:  ----
void draw_shape_line_148(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFE43;
  uint16_t ladderColor= 0xFE43;
  uint16_t ladderColorUp   = 0xFE43;
  uint16_t ladderColorDown = 0xFE43;
  uint16_t ladderLineColorUp   = 0xFE43;
  uint16_t ladderLineColorDown = 0xFE43;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFE43;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #155:  ----
void draw_shape_line_149(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFE43;
  uint16_t ladderColor= 0xFE43;
  uint16_t ladderColorUp   = 0xFE43;
  uint16_t ladderColorDown = 0xFE43;
  uint16_t ladderLineColorUp   = 0xFE43;
  uint16_t ladderLineColorDown = 0xFE43;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFE43;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #156:  ----
void draw_shape_line_150(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFE43;
  uint16_t ladderColor= 0xFE43;
  uint16_t ladderColorUp   = 0xFE43;
  uint16_t ladderColorDown = 0xFE43;
  uint16_t ladderLineColorUp   = 0xFE43;
  uint16_t ladderLineColorDown = 0xFE43;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFE43;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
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
  drawTxt("THRUST", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #158: VFR_HUD.throttle ----
void draw_dial_152(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF77C;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF77C;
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
  float majorTick = 25; float minorTick = 5;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 3;
  int labelInset = 7;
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
  uint16_t minorTickColor = 0xF77C;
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
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 7 : 3;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 8.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #159: VFR_HUD.throttle ----
void draw_dial_153(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x0000;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0x0000;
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
  float majorTick = 25; float minorTick = 25;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #160: VFR_HUD.throttle ----
void draw_dial_154(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xBDF7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xBDF7;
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
  float majorTick = 25; float minorTick = 25;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #161: VFR_HUD.throttle ----
void draw_dial_155(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFFFF;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xFFFF;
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
  float majorTick = 25; float minorTick = 25;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #162:  ----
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
  uint16_t fillColor = 0xB596;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #163:  ----
void draw_shape_line_157(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #164:  ----
void draw_shape_line_158(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #165:  ----
void draw_shape_line_159(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #166:  ----
void draw_shape_line_160(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #167:  ----
void draw_shape_line_161(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #168:  ----
void draw_shape_line_162(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #169:  ----
void draw_shape_line_163(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #170:  ----
void draw_shape_line_164(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- hud-frame #171:  ----
void draw_hud_frame_165(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #172:  ----
void draw_hud_frame_166(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #173:  ----
void draw_hud_frame_167(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 78, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 78, y + 0, x + 86, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 86, y + 8, x + 86, y + 78, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 86, y + 78, x + 78, y + 86, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 78, y + 86, x + 8, y + 86, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 86, x + 0, y + 78, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 78, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #174:  ----
void draw_hud_frame_168(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 77, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 77, y + 0, x + 85, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 85, y + 8, x + 85, y + 77, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 85, y + 77, x + 77, y + 85, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 77, y + 85, x + 8, y + 85, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 85, x + 0, y + 77, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 77, x + 0, y + 8, 1, hfLine);
}

// ---- shape-circle #175:  ----
void draw_shape_circle_169(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x7BEF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #176:  ----
void draw_shape_circle_170(int x, int y, int w, int h) {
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

// ---- shape-circle #177:  ----
void draw_shape_circle_171(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10A2;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #178:  ----
void draw_shape_circle_172(int x, int y, int w, int h) {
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

// ---- shape-circle #179:  ----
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
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #180:  ----
void draw_shape_circle_174(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #181:  ----
void draw_shape_circle_175(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #182:  ----
void draw_shape_circle_176(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #183:  ----
void draw_shape_line_177(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #184:  ----
void draw_shape_circle_178(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #185:  ----
void draw_shape_circle_179(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #186:  ----
void draw_shape_circle_180(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #187:  ----
void draw_shape_line_181(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #188:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #189:  ----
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #190:  ----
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #191:  ----
void draw_shape_line_185(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #192:  ----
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #193:  ----
void draw_shape_circle_187(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #194:  ----
void draw_shape_circle_188(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #195:  ----
void draw_shape_line_189(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #196:  ----
void draw_static_text_190(int x, int y, int w, int h) {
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
  drawTxt("CLIMB", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #197: VFR_HUD.climb ----
void draw_dial_191(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF77C;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF77C;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;

  ;

  // --- Dial ---
  float valRaw = mav.climb, value = nz(valRaw);
  float minV = -6, maxV = 6;
  int digits = 0;
  bool showTicks = true;
  bool showLabels= true;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 3; float minorTick = 1;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 3;
  int labelInset = 7;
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
  uint16_t minorTickColor = 0xF77C;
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
      bool isMajor = (i % ticksPerMajor == 0); int tickLen = isMajor ? 7 : 3;
      int tickOuterR = r - edgeDist; int innerR = tickOuterR - tickLen;
      uint16_t tc = isMajor ? tickColor : minorTickColor;
      if (tc != C_TRANSPARENT) GFX.drawLine(cx + cosFast(angle)*tickOuterR, cy + sinFast(angle)*tickOuterR, cx + cosFast(angle)*innerR, cy + sinFast(angle)*innerR, tc);
      if (isMajor && showLabels) {
        float vLabel = minV + roundf((float)i / numMinor * range / majorTick) * majorTick; int labelR = innerR - labelInset;
        char lb[12]; snprintf(lb, sizeof(lb), "%ld", lroundf(vLabel)); drawTxt(lb, 8.00f, cx + cosFast(angle) * labelR, cy + sinFast(angle) * labelR, 1, 1, labelColor);
      }
    }
  }
  // Needle + hub
  if (color != C_TRANSPARENT) {
    float v = constrain(value, minV, maxV); float pct = (v - minV) / range;
    float needleAngle = (arcStart + pct * arcRange + rot) * RAD;
    GFX.drawLine(cx - cosFast(needleAngle)*needleB, cy - sinFast(needleAngle)*needleB, cx + cosFast(needleAngle)*needleR, cy + sinFast(needleAngle)*needleR, color);
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #198: VFR_HUD.climb ----
void draw_dial_192(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x0000;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0x0000;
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
  float valRaw = mav.climb, value = nz(valRaw);
  float minV = -6, maxV = 6;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 3; float minorTick = 3;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #199: VFR_HUD.climb ----
void draw_dial_193(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xBDF7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xBDF7;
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
  float valRaw = mav.climb, value = nz(valRaw);
  float minV = -6, maxV = 6;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = false;
  float majorTick = 3; float minorTick = 3;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #200: VFR_HUD.climb ----
void draw_dial_194(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFFFF;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xFFFF;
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
  float valRaw = mav.climb, value = nz(valRaw);
  float minV = -6, maxV = 6;
  int digits = 0;
  bool showTicks = false;
  bool showLabels= false;
  bool showValue = false;
  bool showArc   = false;
  bool showHub   = true;
  float majorTick = 3; float minorTick = 3;
  float range = maxV - minV;
  float sweep = 270;
  float arcStart = 90 + (360 - sweep) / 2; float arcEnd = arcStart + sweep; float arcRange = sweep;
  int edgeDist = 6;
  int labelInset = 8;
  float needleR = r * 0.8800f - 5, needleB = r * 0.1800f;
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
    if (showHub) { int hubR = 4; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #201:  ----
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
  uint16_t fillColor = 0xB596;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #202:  ----
void draw_shape_line_196(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #203:  ----
void draw_shape_line_197(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #204:  ----
void draw_shape_line_198(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #205:  ----
void draw_shape_line_199(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #206:  ----
void draw_shape_line_200(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #207:  ----
void draw_shape_line_201(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #208:  ----
void draw_shape_line_202(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #209:  ----
void draw_shape_line_203(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- hud-frame #210:  ----
void draw_hud_frame_204(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #211:  ----
void draw_hud_frame_205(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 79, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 79, y + 0, x + 87, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 87, y + 8, x + 87, y + 79, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 87, y + 79, x + 79, y + 87, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 79, y + 87, x + 8, y + 87, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 87, x + 0, y + 79, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 79, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #212:  ----
void draw_hud_frame_206(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 78, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 78, y + 0, x + 86, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 86, y + 8, x + 86, y + 78, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 86, y + 78, x + 78, y + 86, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 78, y + 86, x + 8, y + 86, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 86, x + 0, y + 78, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 78, x + 0, y + 8, 1, hfLine);
}

// ---- hud-frame #213:  ----
void draw_hud_frame_207(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      int ri = yy < 8 ? 8 - yy : (yy > h-1-8 ? yy - (h-1-8) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 8, x + 8, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 8, y + 0, x + 77, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 77, y + 0, x + 85, y + 8, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 85, y + 8, x + 85, y + 77, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 85, y + 77, x + 77, y + 85, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 77, y + 85, x + 8, y + 85, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 8, y + 85, x + 0, y + 77, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 77, x + 0, y + 8, 1, hfLine);
}

// ---- shape-circle #214:  ----
void draw_shape_circle_208(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x7BEF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #215:  ----
void draw_shape_circle_209(int x, int y, int w, int h) {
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

// ---- shape-circle #216:  ----
void draw_shape_circle_210(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10A2;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #217:  ----
void draw_shape_circle_211(int x, int y, int w, int h) {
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

// ---- shape-circle #218:  ----
void draw_shape_circle_212(int x, int y, int w, int h) {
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

// ---- shape-circle #219:  ----
void draw_shape_circle_213(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #220:  ----
void draw_shape_circle_214(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #221:  ----
void draw_shape_circle_215(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #222:  ----
void draw_shape_line_216(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #223:  ----
void draw_shape_circle_217(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #224:  ----
void draw_shape_circle_218(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #225:  ----
void draw_shape_circle_219(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #226:  ----
void draw_shape_line_220(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #227:  ----
void draw_shape_circle_221(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #228:  ----
void draw_shape_circle_222(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #229:  ----
void draw_shape_circle_223(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #230:  ----
void draw_shape_line_224(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #231:  ----
void draw_shape_circle_225(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #232:  ----
void draw_shape_circle_226(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #233:  ----
void draw_shape_circle_227(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #234:  ----
void draw_shape_line_228(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- altimeter-dial #235: GLOBAL_POSITION_INT.relative_alt ----
void draw_altimeter_dial_229(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0xF77C;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF77C;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t digColor   = 0xF77C;


  // --- Altimeter (analog dial): hands for 1, 10 and 100 per number ---
  float altRaw = mav.relAlt, altitude = nz(altRaw);
  int edgeDist = 0;
  int labelInset = -8;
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
      int inner = major ? r - 2 - edgeDist - 8 : r - 2 - edgeDist - 4;
      _tx1[i] = cx + cosFast(angle) * (r - 2 - edgeDist); _ty1[i] = cy + sinFast(angle) * (r - 2 - edgeDist);
      _tx2[i] = cx + cosFast(angle) * inner;              _ty2[i] = cy + sinFast(angle) * inner;
      if (major) { _lx[i/5] = cx + cosFast(angle)*(r-26-edgeDist-labelInset); _ly[i/5] = cy + sinFast(angle)*(r-26-edgeDist-labelInset); }
    }
    _ticksComputed = true;
  }
  uint16_t minorTickColor = 0xF77C;
  for (int i = 0; i < 50; i++) { uint16_t tc = (i % 5 == 0) ? tickColor : minorTickColor; if (tc != C_TRANSPARENT) GFX.drawLine(_tx1[i], _ty1[i], _tx2[i], _ty2[i], tc); }
  if (showLabels) for (int i = 0; i < 10; i++) { char lb[2] = {(char)('0'+i), 0}; drawTxt(lb, 8.00f, _lx[i], _ly[i], 1, 1, labelColor); }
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
  altHand(1000.0f, fmaxf(10.0f, r*0.42f), 0.0f, 3, 0xFFFF);
  altHand(100.0f, fmaxf(14.0f, r*0.64f), 0.0f, 2, 0xFFFF);
  altHand(10.0f, r-10.0f, r*0.12f, 1, 0xFFFF);
  if (showHub) { int hr = constrain((int)(r*0.16f), 3, 5); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hr, hubColor); if (0xFFFF != C_TRANSPARENT) GFX.drawCircle(cx, cy, hr, 0xFFFF); }
  if (showDigital) { char dbuf[16]; snprintf(dbuf, sizeof(dbuf), "%ld %s", lroundf(altitude), "m"); if (isnan(altRaw)) strcpy(dbuf, "--"); drawTxt(dbuf, r*0.14f, cx, cy + r*0.55f, 1, 1, digColor, C_TRANSPARENT, 3, 2); }
}

// ---- shape-rectangle #236:  ----
void draw_shape_rectangle_230(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #237:  ----
void draw_shape_rectangle_231(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #238:  ----
void draw_shape_rectangle_232(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #239:  ----
void draw_shape_rectangle_233(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- text-value #240: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_234(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF79C;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xF79C;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  drawTxt(vbuf, 8.00f, cx, y + h - 2 + (1), 1, 2, color);
}

// ---- shape-line #241:  ----
void draw_shape_line_235(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #242:  ----
void draw_shape_line_236(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #243:  ----
void draw_shape_line_237(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #244:  ----
void draw_shape_line_238(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #245:  ----
void draw_shape_line_239(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x5B0D;
  uint16_t ladderColor= 0x5B0D;
  uint16_t ladderColorUp   = 0x5B0D;
  uint16_t ladderColorDown = 0x5B0D;
  uint16_t ladderLineColorUp   = 0x5B0D;
  uint16_t ladderLineColorDown = 0x5B0D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5B0D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #246:  ----
void draw_shape_line_240(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #247:  ----
void draw_shape_line_241(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #248:  ----
void draw_shape_line_242(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x31A7;
  uint16_t ladderColor= 0x31A7;
  uint16_t ladderColorUp   = 0x31A7;
  uint16_t ladderColorDown = 0x31A7;
  uint16_t ladderLineColorUp   = 0x31A7;
  uint16_t ladderLineColorDown = 0x31A7;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x31A7;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- hud-frame #249:  ----
void draw_hud_frame_243(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 125, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 125, y + 0, x + 131, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 131, y + 6, x + 131, y + 35, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 131, y + 35, x + 125, y + 41, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 125, y + 41, x + 6, y + 41, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 41, x + 0, y + 35, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 35, x + 0, y + 6, 1, hfLine);
}

// ---- hud-frame #250:  ----
void draw_hud_frame_244(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 125, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 125, y + 0, x + 131, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 131, y + 6, x + 131, y + 35, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 131, y + 35, x + 125, y + 41, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 125, y + 41, x + 6, y + 41, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 41, x + 0, y + 35, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 35, x + 0, y + 6, 1, hfLine);
}

// ---- hud-frame #251:  ----
void draw_hud_frame_245(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 124, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 124, y + 0, x + 130, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 130, y + 6, x + 130, y + 34, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 130, y + 34, x + 124, y + 40, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 124, y + 40, x + 6, y + 40, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 40, x + 0, y + 34, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 34, x + 0, y + 6, 1, hfLine);
}

// ---- hud-frame #252:  ----
void draw_hud_frame_246(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 123, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 123, y + 0, x + 129, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 129, y + 6, x + 129, y + 33, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 129, y + 33, x + 123, y + 39, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 123, y + 39, x + 6, y + 39, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 39, x + 0, y + 33, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 33, x + 0, y + 6, 1, hfLine);
}

// ---- shape-circle #253:  ----
void draw_shape_circle_247(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #254:  ----
void draw_shape_circle_248(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #255:  ----
void draw_shape_circle_249(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #256:  ----
void draw_shape_line_250(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #257:  ----
void draw_shape_circle_251(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #258:  ----
void draw_shape_circle_252(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #259:  ----
void draw_shape_circle_253(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #260:  ----
void draw_shape_line_254(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #261:  ----
void draw_shape_circle_255(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #262:  ----
void draw_shape_circle_256(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #263:  ----
void draw_shape_circle_257(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #264:  ----
void draw_shape_line_258(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #265:  ----
void draw_shape_circle_259(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #266:  ----
void draw_shape_circle_260(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #267:  ----
void draw_shape_circle_261(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #268:  ----
void draw_shape_line_262(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- heading-tape #269: VFR_HUD.heading ----
void draw_heading_tape_263(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = 0x0861;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFAC3;
  uint16_t txtColor    = 0xF79C;
  uint16_t tickColor   = 0xF79C;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xFAC3;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0xF79C;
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
    drawTxt(hbuf, vPx, midX + (0), fl(y + h - bh - 1) + bh/2 + (0), 1, 1, 0xFFFF);
  }
}

// ---- mode-indicator #270: HEARTBEAT.custom_mode ----
void draw_mode_indicator_264(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x8FF6;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x8FF6;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- hud-frame #271:  ----
void draw_hud_frame_265(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x1289;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 307, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 307, y + 0, x + 313, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 313, y + 6, x + 313, y + 41, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 313, y + 41, x + 307, y + 47, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 307, y + 47, x + 6, y + 47, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 47, x + 0, y + 41, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 41, x + 0, y + 6, 1, hfLine);
}

// ---- hud-frame #272:  ----
void draw_hud_frame_266(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x0861;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 307, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 307, y + 0, x + 313, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 313, y + 6, x + 313, y + 41, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 313, y + 41, x + 307, y + 47, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 307, y + 47, x + 6, y + 47, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 47, x + 0, y + 41, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 41, x + 0, y + 6, 1, hfLine);
}

// ---- hud-frame #273:  ----
void draw_hud_frame_267(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x73AE;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 306, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 306, y + 0, x + 312, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 312, y + 6, x + 312, y + 40, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 312, y + 40, x + 306, y + 46, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 306, y + 46, x + 6, y + 46, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 46, x + 0, y + 40, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 40, x + 0, y + 6, 1, hfLine);
}

// ---- hud-frame #274:  ----
void draw_hud_frame_268(int x, int y, int w, int h) {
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
  uint16_t hfFill = 0x18E4;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      int ri = yy < 6 ? 6 - yy : (yy > h-1-6 ? yy - (h-1-6) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 6, x + 6, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 6, y + 0, x + 305, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 305, y + 0, x + 311, y + 6, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 311, y + 6, x + 311, y + 39, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 311, y + 39, x + 305, y + 45, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 305, y + 45, x + 6, y + 45, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 6, y + 45, x + 0, y + 39, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 39, x + 0, y + 6, 1, hfLine);
}

// ---- shape-circle #275:  ----
void draw_shape_circle_269(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #276:  ----
void draw_shape_circle_270(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #277:  ----
void draw_shape_circle_271(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #278:  ----
void draw_shape_line_272(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #279:  ----
void draw_shape_circle_273(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #280:  ----
void draw_shape_circle_274(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #281:  ----
void draw_shape_circle_275(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #282:  ----
void draw_shape_line_276(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-circle #283:  ----
void draw_shape_circle_277(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #284:  ----
void draw_shape_circle_278(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #285:  ----
void draw_shape_circle_279(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #286:  ----
void draw_shape_line_280(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #287:  ----
void draw_shape_circle_281(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x2104;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #288:  ----
void draw_shape_circle_282(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #289:  ----
void draw_shape_circle_283(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0xB5D7;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #290:  ----
void draw_shape_line_284(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x1904;
  uint16_t ladderColor= 0x1904;
  uint16_t ladderColorUp   = 0x1904;
  uint16_t ladderColorDown = 0x1904;
  uint16_t ladderLineColorUp   = 0x1904;
  uint16_t ladderLineColorDown = 0x1904;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x1904;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-rectangle #291:  ----
void draw_shape_rectangle_285(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #292:  ----
void draw_shape_rectangle_286(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #293:  ----
void draw_shape_rectangle_287(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- indicator #294:  ----
void draw_indicator_288(int x, int y, int w, int h) {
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
  uint16_t _indColor = _cond ? 0xF9C5 : 0x38C2;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- static-text #295:  ----
void draw_static_text_289(int x, int y, int w, int h) {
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
  drawTxt("LOW BATT", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #296:  ----
void draw_shape_rectangle_290(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #297:  ----
void draw_shape_rectangle_291(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #298:  ----
void draw_shape_rectangle_292(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- indicator #299:  ----
void draw_indicator_293(int x, int y, int w, int h) {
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
  uint16_t _indColor = _cond ? 0xF9C5 : 0x38C2;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- static-text #300:  ----
void draw_static_text_294(int x, int y, int w, int h) {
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
  drawTxt("SIGNAL", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #301:  ----
void draw_shape_rectangle_295(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #302:  ----
void draw_shape_rectangle_296(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #303:  ----
void draw_shape_rectangle_297(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- indicator #304:  ----
void draw_indicator_298(int x, int y, int w, int h) {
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
  uint16_t _indColor = _cond ? 0xFCC3 : 0x3942;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- static-text #305:  ----
void draw_static_text_299(int x, int y, int w, int h) {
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
  drawTxt("NO GPS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #306:  ----
void draw_shape_rectangle_300(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #307:  ----
void draw_shape_rectangle_301(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #308:  ----
void draw_shape_rectangle_302(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- indicator #309:  ----
void draw_indicator_303(int x, int y, int w, int h) {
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
  uint16_t _indColor = _cond ? 0x2CDC : 0x1146;
  if (_indColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, _indColor);
}

// ---- static-text #310:  ----
void draw_static_text_304(int x, int y, int w, int h) {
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
  drawTxt("HIGH", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #311:  ----
void draw_static_text_305(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF79C;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  drawTxt("HOME M", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #312:  ----
void draw_shape_rectangle_306(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #313:  ----
void draw_shape_rectangle_307(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #314:  ----
void draw_shape_rectangle_308(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #315:  ----
void draw_shape_rectangle_309(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- text-value #316: HOME_DISTANCE ----
void draw_text_value_310(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF79C;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xF79C;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  float valRaw = homeDistanceM(), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #317:  ----
void draw_static_text_311(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF79C;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-rectangle #318:  ----
void draw_shape_rectangle_312(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #319:  ----
void draw_shape_rectangle_313(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #320:  ----
void draw_shape_rectangle_314(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #321:  ----
void draw_shape_rectangle_315(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- text-value #322: SYS_STATUS.voltage ----
void draw_text_value_316(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF79C;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xF79C;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- static-text #323:  ----
void draw_static_text_317(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xF79C;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  drawTxt("SATS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #324:  ----
void draw_shape_rectangle_318(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #325:  ----
void draw_shape_rectangle_319(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x73CF;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #326:  ----
void draw_shape_rectangle_320(int x, int y, int w, int h) {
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #327:  ----
void draw_shape_rectangle_321(int x, int y, int w, int h) {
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- text-value #328: GPS_RAW.satellites ----
void draw_text_value_322(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF79C;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xF79C;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xF79C;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  float valRaw = mav.satellites, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}


// ============================================================
// End of generated code - AvionixForge
// ============================================================
