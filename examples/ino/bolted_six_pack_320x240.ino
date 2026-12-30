// ============================================================
// AvionixForge - Generated Instrument Cluster Code
// ------------------------------------------------------------
// Panel       : ILI9341
// Effective   : 320 x 240 px
// Color depth : 16-bit RGB565
// Rotation    : 0 deg  (setRotation = 1)
// Instruments : 355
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

#define C_BG      0x6B8F  // canvas background (#6b7178)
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

#define ATT_MAX_R 32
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
// [0] shape-line @ (69,146) 4x4
#define INST0_X 69
#define INST0_Y 146
#define INST0_W 4
#define INST0_H 4
// [1] shape-line @ (61,127) 4x4
#define INST1_X 61
#define INST1_Y 127
#define INST1_W 4
#define INST1_H 4
// [2] shape-line @ (195,202) 4x4
#define INST2_X 195
#define INST2_Y 202
#define INST2_W 4
#define INST2_H 4
// [3] shape-line @ (250,8) 4x4
#define INST3_X 250
#define INST3_Y 8
#define INST3_W 4
#define INST3_H 4
// [4] shape-line @ (312,196) 4x4
#define INST4_X 312
#define INST4_Y 196
#define INST4_W 4
#define INST4_H 4
// [5] shape-line @ (137,185) 4x4
#define INST5_X 137
#define INST5_Y 185
#define INST5_W 4
#define INST5_H 4
// [6] shape-line @ (163,8) 4x4
#define INST6_X 163
#define INST6_Y 8
#define INST6_W 4
#define INST6_H 4
// [7] shape-line @ (278,3) 4x4
#define INST7_X 278
#define INST7_Y 3
#define INST7_W 4
#define INST7_H 4
// [8] shape-line @ (217,186) 4x4
#define INST8_X 217
#define INST8_Y 186
#define INST8_W 4
#define INST8_H 4
// [9] shape-line @ (225,127) 4x4
#define INST9_X 225
#define INST9_Y 127
#define INST9_W 4
#define INST9_H 4
// [10] shape-line @ (119,174) 4x4
#define INST10_X 119
#define INST10_Y 174
#define INST10_W 4
#define INST10_H 4
// [11] shape-line @ (149,6) 4x4
#define INST11_X 149
#define INST11_Y 6
#define INST11_W 4
#define INST11_H 4
// [12] shape-line @ (96,162) 4x4
#define INST12_X 96
#define INST12_Y 162
#define INST12_W 4
#define INST12_H 4
// [13] shape-line @ (171,230) 4x4
#define INST13_X 171
#define INST13_Y 230
#define INST13_W 4
#define INST13_H 4
// [14] shape-line @ (156,73) 4x4
#define INST14_X 156
#define INST14_Y 73
#define INST14_W 4
#define INST14_H 4
// [15] shape-line @ (302,219) 4x4
#define INST15_X 302
#define INST15_Y 219
#define INST15_W 4
#define INST15_H 4
// [16] shape-line @ (125,191) 4x4
#define INST16_X 125
#define INST16_Y 191
#define INST16_W 4
#define INST16_H 4
// [17] shape-line @ (89,94) 4x4
#define INST17_X 89
#define INST17_Y 94
#define INST17_W 4
#define INST17_H 4
// [18] shape-line @ (225,170) 4x4
#define INST18_X 225
#define INST18_Y 170
#define INST18_W 4
#define INST18_H 4
// [19] shape-line @ (267,216) 4x4
#define INST19_X 267
#define INST19_Y 216
#define INST19_W 4
#define INST19_H 4
// [20] shape-line @ (251,188) 4x4
#define INST20_X 251
#define INST20_Y 188
#define INST20_W 4
#define INST20_H 4
// [21] shape-line @ (23,79) 4x4
#define INST21_X 23
#define INST21_Y 79
#define INST21_W 4
#define INST21_H 4
// [22] shape-line @ (87,129) 4x4
#define INST22_X 87
#define INST22_Y 129
#define INST22_W 4
#define INST22_H 4
// [23] shape-line @ (103,139) 4x4
#define INST23_X 103
#define INST23_Y 139
#define INST23_W 4
#define INST23_H 4
// [24] shape-line @ (264,89) 4x4
#define INST24_X 264
#define INST24_Y 89
#define INST24_W 4
#define INST24_H 4
// [25] shape-line @ (138,169) 4x4
#define INST25_X 138
#define INST25_Y 169
#define INST25_W 4
#define INST25_H 4
// [26] shape-line @ (263,208) 4x4
#define INST26_X 263
#define INST26_Y 208
#define INST26_W 4
#define INST26_H 4
// [27] shape-line @ (219,15) 4x4
#define INST27_X 219
#define INST27_Y 15
#define INST27_W 4
#define INST27_H 4
// [28] shape-line @ (292,142) 4x4
#define INST28_X 292
#define INST28_Y 142
#define INST28_W 4
#define INST28_H 4
// [29] shape-line @ (249,209) 4x4
#define INST29_X 249
#define INST29_Y 209
#define INST29_W 4
#define INST29_H 4
// [30] shape-line @ (178,1) 4x4
#define INST30_X 178
#define INST30_Y 1
#define INST30_W 4
#define INST30_H 4
// [31] shape-line @ (308,8) 4x4
#define INST31_X 308
#define INST31_Y 8
#define INST31_W 4
#define INST31_H 4
// [32] shape-line @ (282,150) 4x4
#define INST32_X 282
#define INST32_Y 150
#define INST32_W 4
#define INST32_H 4
// [33] shape-line @ (283,205) 4x4
#define INST33_X 283
#define INST33_Y 205
#define INST33_W 4
#define INST33_H 4
// [34] shape-line @ (37,22) 4x4
#define INST34_X 37
#define INST34_Y 22
#define INST34_W 4
#define INST34_H 4
// [35] shape-line @ (8,194) 4x4
#define INST35_X 8
#define INST35_Y 194
#define INST35_W 4
#define INST35_H 4
// [36] shape-line @ (138,29) 4x4
#define INST36_X 138
#define INST36_Y 29
#define INST36_W 4
#define INST36_H 4
// [37] shape-line @ (149,18) 4x4
#define INST37_X 149
#define INST37_Y 18
#define INST37_W 4
#define INST37_H 4
// [38] shape-line @ (131,136) 4x4
#define INST38_X 131
#define INST38_Y 136
#define INST38_W 4
#define INST38_H 4
// [39] shape-line @ (151,117) 4x4
#define INST39_X 151
#define INST39_Y 117
#define INST39_W 4
#define INST39_H 4
// [40] shape-line @ (243,30) 4x4
#define INST40_X 243
#define INST40_Y 30
#define INST40_W 4
#define INST40_H 4
// [41] shape-line @ (198,88) 4x4
#define INST41_X 198
#define INST41_Y 88
#define INST41_W 4
#define INST41_H 4
// [42] shape-line @ (133,28) 4x4
#define INST42_X 133
#define INST42_Y 28
#define INST42_W 4
#define INST42_H 4
// [43] shape-line @ (311,111) 4x4
#define INST43_X 311
#define INST43_Y 111
#define INST43_W 4
#define INST43_H 4
// [44] shape-line @ (10,102) 4x4
#define INST44_X 10
#define INST44_Y 102
#define INST44_W 4
#define INST44_H 4
// [45] shape-line @ (83,115) 4x4
#define INST45_X 83
#define INST45_Y 115
#define INST45_W 4
#define INST45_H 4
// [46] shape-rectangle @ (6,3) 44x17
#define INST46_X 6
#define INST46_Y 3
#define INST46_W 44
#define INST46_H 17
// [47] shape-rectangle @ (8,5) 42x15
#define INST47_X 8
#define INST47_Y 5
#define INST47_W 42
#define INST47_H 15
// [48] shape-rectangle @ (8,5) 40x13
#define INST48_X 8
#define INST48_Y 5
#define INST48_W 40
#define INST48_H 13
// [49] indicator @ (9,6) 38x11
#define INST49_X 9
#define INST49_Y 6
#define INST49_W 38
#define INST49_H 11
// [50] static-text @ (8,6) 40x10
#define INST50_X 8
#define INST50_Y 6
#define INST50_W 40
#define INST50_H 10
// [51] shape-rectangle @ (52,3) 44x17
#define INST51_X 52
#define INST51_Y 3
#define INST51_W 44
#define INST51_H 17
// [52] shape-rectangle @ (54,5) 42x15
#define INST52_X 54
#define INST52_Y 5
#define INST52_W 42
#define INST52_H 15
// [53] shape-rectangle @ (54,5) 40x13
#define INST53_X 54
#define INST53_Y 5
#define INST53_W 40
#define INST53_H 13
// [54] indicator @ (55,6) 38x11
#define INST54_X 55
#define INST54_Y 6
#define INST54_W 38
#define INST54_H 11
// [55] static-text @ (54,6) 40x10
#define INST55_X 54
#define INST55_Y 6
#define INST55_W 40
#define INST55_H 10
// [56] shape-rectangle @ (98,3) 44x17
#define INST56_X 98
#define INST56_Y 3
#define INST56_W 44
#define INST56_H 17
// [57] shape-rectangle @ (100,5) 42x15
#define INST57_X 100
#define INST57_Y 5
#define INST57_W 42
#define INST57_H 15
// [58] shape-rectangle @ (100,5) 40x13
#define INST58_X 100
#define INST58_Y 5
#define INST58_W 40
#define INST58_H 13
// [59] indicator @ (101,6) 38x11
#define INST59_X 101
#define INST59_Y 6
#define INST59_W 38
#define INST59_H 11
// [60] static-text @ (100,6) 40x10
#define INST60_X 100
#define INST60_Y 6
#define INST60_W 40
#define INST60_H 10
// [61] shape-rectangle @ (146,3) 106x17
#define INST61_X 146
#define INST61_Y 3
#define INST61_W 106
#define INST61_H 17
// [62] shape-rectangle @ (148,5) 104x15
#define INST62_X 148
#define INST62_Y 5
#define INST62_W 104
#define INST62_H 15
// [63] shape-rectangle @ (148,5) 102x13
#define INST63_X 148
#define INST63_Y 5
#define INST63_W 102
#define INST63_H 13
// [64] mode-indicator @ (149,6) 100x11
#define INST64_X 149
#define INST64_Y 6
#define INST64_W 100
#define INST64_H 11
// [65] shape-rectangle @ (256,3) 58x16
#define INST65_X 256
#define INST65_Y 3
#define INST65_W 58
#define INST65_H 16
// [66] shape-rectangle @ (258,5) 56x14
#define INST66_X 258
#define INST66_Y 5
#define INST66_W 56
#define INST66_H 14
// [67] shape-rectangle @ (258,5) 54x12
#define INST67_X 258
#define INST67_Y 5
#define INST67_W 54
#define INST67_H 12
// [68] shape-rectangle @ (258,7) 54x8
#define INST68_X 258
#define INST68_Y 7
#define INST68_W 54
#define INST68_H 8
// [69] text-value @ (258,6) 53x10
#define INST69_X 258
#define INST69_Y 6
#define INST69_W 53
#define INST69_H 10
// [70] static-text @ (300,6) 10x10
#define INST70_X 300
#define INST70_Y 6
#define INST70_W 10
#define INST70_H 10
// [71] hud-frame @ (6,27) 101x102
#define INST71_X 6
#define INST71_Y 27
#define INST71_W 101
#define INST71_H 102
// [72] hud-frame @ (3,23) 101x102
#define INST72_X 3
#define INST72_Y 23
#define INST72_W 101
#define INST72_H 102
// [73] hud-frame @ (3,23) 100x101
#define INST73_X 3
#define INST73_Y 23
#define INST73_W 100
#define INST73_H 101
// [74] hud-frame @ (4,24) 99x100
#define INST74_X 4
#define INST74_Y 24
#define INST74_W 99
#define INST74_H 100
// [75] shape-circle @ (7,28) 95x95
#define INST75_X 7
#define INST75_Y 28
#define INST75_W 95
#define INST75_H 95
// [76] shape-circle @ (5,26) 95x95
#define INST76_X 5
#define INST76_Y 26
#define INST76_W 95
#define INST76_H 95
// [77] shape-circle @ (7,28) 93x93
#define INST77_X 7
#define INST77_Y 28
#define INST77_W 93
#define INST77_H 93
// [78] shape-circle @ (9,30) 89x89
#define INST78_X 9
#define INST78_Y 30
#define INST78_W 89
#define INST78_H 89
// [79] shape-circle @ (11,32) 85x85
#define INST79_X 11
#define INST79_Y 32
#define INST79_W 85
#define INST79_H 85
// [80] shape-circle @ (7,27) 11x11
#define INST80_X 7
#define INST80_Y 27
#define INST80_W 11
#define INST80_H 11
// [81] shape-circle @ (8,28) 9x9
#define INST81_X 8
#define INST81_Y 28
#define INST81_W 9
#define INST81_H 9
// [82] shape-circle @ (9,29) 5x5
#define INST82_X 9
#define INST82_Y 29
#define INST82_W 5
#define INST82_H 5
// [83] shape-line @ (9,31) 6x4
#define INST83_X 9
#define INST83_Y 31
#define INST83_W 6
#define INST83_H 4
// [84] shape-line @ (11,29) 4x6
#define INST84_X 11
#define INST84_Y 29
#define INST84_W 4
#define INST84_H 6
// [85] shape-circle @ (89,27) 11x11
#define INST85_X 89
#define INST85_Y 27
#define INST85_W 11
#define INST85_H 11
// [86] shape-circle @ (90,28) 9x9
#define INST86_X 90
#define INST86_Y 28
#define INST86_W 9
#define INST86_H 9
// [87] shape-circle @ (91,29) 5x5
#define INST87_X 91
#define INST87_Y 29
#define INST87_W 5
#define INST87_H 5
// [88] shape-line @ (94,29) 4x6
#define INST88_X 94
#define INST88_Y 29
#define INST88_W 4
#define INST88_H 6
// [89] shape-line @ (91,32) 6x4
#define INST89_X 91
#define INST89_Y 32
#define INST89_W 6
#define INST89_H 4
// [90] shape-circle @ (7,110) 11x11
#define INST90_X 7
#define INST90_Y 110
#define INST90_W 11
#define INST90_H 11
// [91] shape-circle @ (8,111) 9x9
#define INST91_X 8
#define INST91_Y 111
#define INST91_W 9
#define INST91_H 9
// [92] shape-circle @ (9,112) 5x5
#define INST92_X 9
#define INST92_Y 112
#define INST92_W 5
#define INST92_H 5
// [93] shape-line @ (9,114) 6x4
#define INST93_X 9
#define INST93_Y 114
#define INST93_W 6
#define INST93_H 4
// [94] shape-line @ (11,112) 4x6
#define INST94_X 11
#define INST94_Y 112
#define INST94_W 4
#define INST94_H 6
// [95] shape-circle @ (89,110) 11x11
#define INST95_X 89
#define INST95_Y 110
#define INST95_W 11
#define INST95_H 11
// [96] shape-circle @ (90,111) 9x9
#define INST96_X 90
#define INST96_Y 111
#define INST96_W 9
#define INST96_H 9
// [97] shape-circle @ (91,112) 5x5
#define INST97_X 91
#define INST97_Y 112
#define INST97_W 5
#define INST97_H 5
// [98] shape-line @ (92,113) 4x4
#define INST98_X 92
#define INST98_Y 113
#define INST98_W 4
#define INST98_H 4
// [99] shape-line @ (92,113) 4x4
#define INST99_X 92
#define INST99_Y 113
#define INST99_W 4
#define INST99_H 4
// [100] shape-line @ (18,95) 6x8
#define INST100_X 18
#define INST100_Y 95
#define INST100_W 6
#define INST100_H 8
// [101] shape-line @ (19,95) 6x7
#define INST101_X 19
#define INST101_Y 95
#define INST101_W 6
#define INST101_H 7
// [102] shape-line @ (14,87) 4x8
#define INST102_X 14
#define INST102_Y 87
#define INST102_W 4
#define INST102_H 8
// [103] shape-line @ (15,86) 4x9
#define INST103_X 15
#define INST103_Y 86
#define INST103_W 4
#define INST103_H 9
// [104] shape-line @ (12,77) 4x10
#define INST104_X 12
#define INST104_Y 77
#define INST104_W 4
#define INST104_H 10
// [105] shape-line @ (13,77) 4x9
#define INST105_X 13
#define INST105_Y 77
#define INST105_W 4
#define INST105_H 9
// [106] shape-line @ (12,68) 4x9
#define INST106_X 12
#define INST106_Y 68
#define INST106_W 4
#define INST106_H 9
// [107] shape-line @ (13,68) 4x9
#define INST107_X 13
#define INST107_Y 68
#define INST107_W 4
#define INST107_H 9
// [108] shape-line @ (13,58) 4x10
#define INST108_X 13
#define INST108_Y 58
#define INST108_W 4
#define INST108_H 10
// [109] shape-line @ (13,58) 4x10
#define INST109_X 13
#define INST109_Y 58
#define INST109_W 4
#define INST109_H 10
// [110] shape-line @ (15,49) 6x9
#define INST110_X 15
#define INST110_Y 49
#define INST110_W 6
#define INST110_H 9
// [111] shape-line @ (16,50) 5x8
#define INST111_X 16
#define INST111_Y 50
#define INST111_W 5
#define INST111_H 8
// [112] shape-line @ (21,42) 7x7
#define INST112_X 21
#define INST112_Y 42
#define INST112_W 7
#define INST112_H 7
// [113] shape-line @ (21,42) 7x8
#define INST113_X 21
#define INST113_Y 42
#define INST113_W 7
#define INST113_H 8
// [114] shape-line @ (28,36) 9x6
#define INST114_X 28
#define INST114_Y 36
#define INST114_W 9
#define INST114_H 6
// [115] shape-line @ (28,37) 9x5
#define INST115_X 28
#define INST115_Y 37
#define INST115_W 9
#define INST115_H 5
// [116] shape-line @ (37,34) 9x4
#define INST116_X 37
#define INST116_Y 34
#define INST116_W 9
#define INST116_H 4
// [117] shape-line @ (37,35) 10x4
#define INST117_X 37
#define INST117_Y 35
#define INST117_W 10
#define INST117_H 4
// [118] shape-line @ (46,33) 11x4
#define INST118_X 46
#define INST118_Y 33
#define INST118_W 11
#define INST118_H 4
// [119] shape-line @ (47,34) 10x4
#define INST119_X 47
#define INST119_Y 34
#define INST119_W 10
#define INST119_H 4
// [120] shape-line @ (57,33) 10x4
#define INST120_X 57
#define INST120_Y 33
#define INST120_W 10
#define INST120_H 4
// [121] shape-line @ (57,34) 9x4
#define INST121_X 57
#define INST121_Y 34
#define INST121_W 9
#define INST121_H 4
// [122] shape-line @ (67,35) 9x5
#define INST122_X 67
#define INST122_Y 35
#define INST122_W 9
#define INST122_H 5
// [123] shape-line @ (66,36) 9x5
#define INST123_X 66
#define INST123_Y 36
#define INST123_W 9
#define INST123_H 5
// [124] shape-line @ (76,40) 8x7
#define INST124_X 76
#define INST124_Y 40
#define INST124_W 8
#define INST124_H 7
// [125] shape-line @ (75,41) 8x7
#define INST125_X 75
#define INST125_Y 41
#define INST125_W 8
#define INST125_H 7
// [126] shape-line @ (84,47) 6x9
#define INST126_X 84
#define INST126_Y 47
#define INST126_W 6
#define INST126_H 9
// [127] shape-line @ (83,48) 6x9
#define INST127_X 83
#define INST127_Y 48
#define INST127_W 6
#define INST127_H 9
// [128] shape-line @ (90,56) 4x10
#define INST128_X 90
#define INST128_Y 56
#define INST128_W 4
#define INST128_H 10
// [129] shape-line @ (89,57) 4x10
#define INST129_X 89
#define INST129_Y 57
#define INST129_W 4
#define INST129_H 10
// [130] shape-line @ (93,66) 4x11
#define INST130_X 93
#define INST130_Y 66
#define INST130_W 4
#define INST130_H 11
// [131] shape-line @ (92,67) 4x10
#define INST131_X 92
#define INST131_Y 67
#define INST131_W 4
#define INST131_H 10
// [132] shape-line @ (92,77) 4x10
#define INST132_X 92
#define INST132_Y 77
#define INST132_W 4
#define INST132_H 10
// [133] shape-line @ (91,77) 4x9
#define INST133_X 91
#define INST133_Y 77
#define INST133_W 4
#define INST133_H 9
// [134] shape-line @ (88,87) 4x8
#define INST134_X 88
#define INST134_Y 87
#define INST134_W 4
#define INST134_H 8
// [135] shape-line @ (87,86) 4x9
#define INST135_X 87
#define INST135_Y 86
#define INST135_W 4
#define INST135_H 9
// [136] shape-line @ (82,95) 6x8
#define INST136_X 82
#define INST136_Y 95
#define INST136_W 6
#define INST136_H 8
// [137] shape-line @ (81,95) 6x7
#define INST137_X 81
#define INST137_Y 95
#define INST137_W 6
#define INST137_H 7
// [138] static-text @ (11,102) 84x10
#define INST138_X 11
#define INST138_Y 102
#define INST138_W 84
#define INST138_H 10
// [139] dial @ (9,30) 88x88
#define INST139_X 9
#define INST139_Y 30
#define INST139_W 88
#define INST139_H 88
// [140] dial @ (11,33) 88x88
#define INST140_X 11
#define INST140_Y 33
#define INST140_W 88
#define INST140_H 88
// [141] dial @ (10,30) 88x88
#define INST141_X 10
#define INST141_Y 30
#define INST141_W 88
#define INST141_H 88
// [142] dial @ (9,30) 88x88
#define INST142_X 9
#define INST142_Y 30
#define INST142_W 88
#define INST142_H 88
// [143] shape-circle @ (51,72) 4x4
#define INST143_X 51
#define INST143_Y 72
#define INST143_W 4
#define INST143_H 4
// [144] shape-line @ (13,52) 4x7
#define INST144_X 13
#define INST144_Y 52
#define INST144_W 4
#define INST144_H 7
// [145] shape-line @ (16,46) 4x6
#define INST145_X 16
#define INST145_Y 46
#define INST145_W 4
#define INST145_H 6
// [146] shape-line @ (20,41) 5x5
#define INST146_X 20
#define INST146_Y 41
#define INST146_W 5
#define INST146_H 5
// [147] shape-line @ (25,37) 6x4
#define INST147_X 25
#define INST147_Y 37
#define INST147_W 6
#define INST147_H 4
// [148] shape-line @ (31,34) 7x4
#define INST148_X 31
#define INST148_Y 34
#define INST148_W 7
#define INST148_H 4
// [149] shape-line @ (90,89) 4x6
#define INST149_X 90
#define INST149_Y 89
#define INST149_W 4
#define INST149_H 6
// [150] shape-line @ (87,95) 4x6
#define INST150_X 87
#define INST150_Y 95
#define INST150_W 4
#define INST150_H 6
// [151] shape-line @ (82,101) 5x5
#define INST151_X 82
#define INST151_Y 101
#define INST151_W 5
#define INST151_H 5
// [152] hud-frame @ (112,27) 101x102
#define INST152_X 112
#define INST152_Y 27
#define INST152_W 101
#define INST152_H 102
// [153] hud-frame @ (109,23) 101x102
#define INST153_X 109
#define INST153_Y 23
#define INST153_W 101
#define INST153_H 102
// [154] hud-frame @ (109,23) 100x101
#define INST154_X 109
#define INST154_Y 23
#define INST154_W 100
#define INST154_H 101
// [155] hud-frame @ (110,24) 99x100
#define INST155_X 110
#define INST155_Y 24
#define INST155_W 99
#define INST155_H 100
// [156] shape-circle @ (113,28) 95x95
#define INST156_X 113
#define INST156_Y 28
#define INST156_W 95
#define INST156_H 95
// [157] shape-circle @ (111,26) 95x95
#define INST157_X 111
#define INST157_Y 26
#define INST157_W 95
#define INST157_H 95
// [158] shape-circle @ (113,28) 93x93
#define INST158_X 113
#define INST158_Y 28
#define INST158_W 93
#define INST158_H 93
// [159] shape-circle @ (115,30) 89x89
#define INST159_X 115
#define INST159_Y 30
#define INST159_W 89
#define INST159_H 89
// [160] shape-circle @ (117,32) 85x85
#define INST160_X 117
#define INST160_Y 32
#define INST160_W 85
#define INST160_H 85
// [161] shape-circle @ (113,27) 11x11
#define INST161_X 113
#define INST161_Y 27
#define INST161_W 11
#define INST161_H 11
// [162] shape-circle @ (114,28) 9x9
#define INST162_X 114
#define INST162_Y 28
#define INST162_W 9
#define INST162_H 9
// [163] shape-circle @ (115,29) 5x5
#define INST163_X 115
#define INST163_Y 29
#define INST163_W 5
#define INST163_H 5
// [164] shape-line @ (115,32) 6x4
#define INST164_X 115
#define INST164_Y 32
#define INST164_W 6
#define INST164_H 4
// [165] shape-line @ (118,29) 4x6
#define INST165_X 118
#define INST165_Y 29
#define INST165_W 4
#define INST165_H 6
// [166] shape-circle @ (195,27) 11x11
#define INST166_X 195
#define INST166_Y 27
#define INST166_W 11
#define INST166_H 11
// [167] shape-circle @ (196,28) 9x9
#define INST167_X 196
#define INST167_Y 28
#define INST167_W 9
#define INST167_H 9
// [168] shape-circle @ (197,29) 5x5
#define INST168_X 197
#define INST168_Y 29
#define INST168_W 5
#define INST168_H 5
// [169] shape-line @ (200,29) 4x6
#define INST169_X 200
#define INST169_Y 29
#define INST169_W 4
#define INST169_H 6
// [170] shape-line @ (197,32) 6x4
#define INST170_X 197
#define INST170_Y 32
#define INST170_W 6
#define INST170_H 4
// [171] shape-circle @ (113,110) 11x11
#define INST171_X 113
#define INST171_Y 110
#define INST171_W 11
#define INST171_H 11
// [172] shape-circle @ (114,111) 9x9
#define INST172_X 114
#define INST172_Y 111
#define INST172_W 9
#define INST172_H 9
// [173] shape-circle @ (115,112) 5x5
#define INST173_X 115
#define INST173_Y 112
#define INST173_W 5
#define INST173_H 5
// [174] shape-line @ (117,112) 4x6
#define INST174_X 117
#define INST174_Y 112
#define INST174_W 4
#define INST174_H 6
// [175] shape-line @ (115,114) 6x4
#define INST175_X 115
#define INST175_Y 114
#define INST175_W 6
#define INST175_H 4
// [176] shape-circle @ (195,110) 11x11
#define INST176_X 195
#define INST176_Y 110
#define INST176_W 11
#define INST176_H 11
// [177] shape-circle @ (196,111) 9x9
#define INST177_X 196
#define INST177_Y 111
#define INST177_W 9
#define INST177_H 9
// [178] shape-circle @ (197,112) 5x5
#define INST178_X 197
#define INST178_Y 112
#define INST178_W 5
#define INST178_H 5
// [179] shape-line @ (199,112) 4x6
#define INST179_X 199
#define INST179_Y 112
#define INST179_W 4
#define INST179_H 6
// [180] shape-line @ (197,114) 6x4
#define INST180_X 197
#define INST180_Y 114
#define INST180_W 6
#define INST180_H 4
// [181] attitude-sphere @ (114,29) 90x90
#define INST181_X 114
#define INST181_Y 29
#define INST181_W 90
#define INST181_H 90
// [182] shape-line @ (119,52) 4x7
#define INST182_X 119
#define INST182_Y 52
#define INST182_W 4
#define INST182_H 7
// [183] shape-line @ (122,46) 4x6
#define INST183_X 122
#define INST183_Y 46
#define INST183_W 4
#define INST183_H 6
// [184] shape-line @ (126,41) 5x5
#define INST184_X 126
#define INST184_Y 41
#define INST184_W 5
#define INST184_H 5
// [185] shape-line @ (131,37) 6x4
#define INST185_X 131
#define INST185_Y 37
#define INST185_W 6
#define INST185_H 4
// [186] shape-line @ (137,34) 7x4
#define INST186_X 137
#define INST186_Y 34
#define INST186_W 7
#define INST186_H 4
// [187] shape-line @ (196,89) 4x6
#define INST187_X 196
#define INST187_Y 89
#define INST187_W 4
#define INST187_H 6
// [188] shape-line @ (193,95) 4x6
#define INST188_X 193
#define INST188_Y 95
#define INST188_W 4
#define INST188_H 6
// [189] shape-line @ (188,101) 5x5
#define INST189_X 188
#define INST189_Y 101
#define INST189_W 5
#define INST189_H 5
// [190] hud-frame @ (218,27) 101x102
#define INST190_X 218
#define INST190_Y 27
#define INST190_W 101
#define INST190_H 102
// [191] hud-frame @ (215,23) 101x102
#define INST191_X 215
#define INST191_Y 23
#define INST191_W 101
#define INST191_H 102
// [192] hud-frame @ (215,23) 100x101
#define INST192_X 215
#define INST192_Y 23
#define INST192_W 100
#define INST192_H 101
// [193] hud-frame @ (216,24) 99x100
#define INST193_X 216
#define INST193_Y 24
#define INST193_W 99
#define INST193_H 100
// [194] shape-circle @ (219,28) 95x95
#define INST194_X 219
#define INST194_Y 28
#define INST194_W 95
#define INST194_H 95
// [195] shape-circle @ (217,26) 95x95
#define INST195_X 217
#define INST195_Y 26
#define INST195_W 95
#define INST195_H 95
// [196] shape-circle @ (219,28) 93x93
#define INST196_X 219
#define INST196_Y 28
#define INST196_W 93
#define INST196_H 93
// [197] shape-circle @ (221,30) 89x89
#define INST197_X 221
#define INST197_Y 30
#define INST197_W 89
#define INST197_H 89
// [198] shape-circle @ (223,32) 85x85
#define INST198_X 223
#define INST198_Y 32
#define INST198_W 85
#define INST198_H 85
// [199] shape-circle @ (219,27) 11x11
#define INST199_X 219
#define INST199_Y 27
#define INST199_W 11
#define INST199_H 11
// [200] shape-circle @ (220,28) 9x9
#define INST200_X 220
#define INST200_Y 28
#define INST200_W 9
#define INST200_H 9
// [201] shape-circle @ (221,29) 5x5
#define INST201_X 221
#define INST201_Y 29
#define INST201_W 5
#define INST201_H 5
// [202] shape-line @ (223,29) 4x6
#define INST202_X 223
#define INST202_Y 29
#define INST202_W 4
#define INST202_H 6
// [203] shape-line @ (221,31) 6x4
#define INST203_X 221
#define INST203_Y 31
#define INST203_W 6
#define INST203_H 4
// [204] shape-circle @ (301,27) 11x11
#define INST204_X 301
#define INST204_Y 27
#define INST204_W 11
#define INST204_H 11
// [205] shape-circle @ (302,28) 9x9
#define INST205_X 302
#define INST205_Y 28
#define INST205_W 9
#define INST205_H 9
// [206] shape-circle @ (303,29) 5x5
#define INST206_X 303
#define INST206_Y 29
#define INST206_W 5
#define INST206_H 5
// [207] shape-line @ (303,32) 6x4
#define INST207_X 303
#define INST207_Y 32
#define INST207_W 6
#define INST207_H 4
// [208] shape-line @ (306,29) 4x6
#define INST208_X 306
#define INST208_Y 29
#define INST208_W 4
#define INST208_H 6
// [209] shape-circle @ (219,110) 11x11
#define INST209_X 219
#define INST209_Y 110
#define INST209_W 11
#define INST209_H 11
// [210] shape-circle @ (220,111) 9x9
#define INST210_X 220
#define INST210_Y 111
#define INST210_W 9
#define INST210_H 9
// [211] shape-circle @ (221,112) 5x5
#define INST211_X 221
#define INST211_Y 112
#define INST211_W 5
#define INST211_H 5
// [212] shape-line @ (224,112) 4x6
#define INST212_X 224
#define INST212_Y 112
#define INST212_W 4
#define INST212_H 6
// [213] shape-line @ (221,115) 6x4
#define INST213_X 221
#define INST213_Y 115
#define INST213_W 6
#define INST213_H 4
// [214] shape-circle @ (301,110) 11x11
#define INST214_X 301
#define INST214_Y 110
#define INST214_W 11
#define INST214_H 11
// [215] shape-circle @ (302,111) 9x9
#define INST215_X 302
#define INST215_Y 111
#define INST215_W 9
#define INST215_H 9
// [216] shape-circle @ (303,112) 5x5
#define INST216_X 303
#define INST216_Y 112
#define INST216_W 5
#define INST216_H 5
// [217] shape-line @ (304,113) 4x4
#define INST217_X 304
#define INST217_Y 113
#define INST217_W 4
#define INST217_H 4
// [218] shape-line @ (304,113) 4x4
#define INST218_X 304
#define INST218_Y 113
#define INST218_W 4
#define INST218_H 4
// [219] altimeter-dial @ (221,30) 88x88
#define INST219_X 221
#define INST219_Y 30
#define INST219_W 88
#define INST219_H 88
// [220] shape-rectangle @ (247,85) 36x16
#define INST220_X 247
#define INST220_Y 85
#define INST220_W 36
#define INST220_H 16
// [221] shape-rectangle @ (249,87) 34x14
#define INST221_X 249
#define INST221_Y 87
#define INST221_W 34
#define INST221_H 14
// [222] shape-rectangle @ (249,87) 32x12
#define INST222_X 249
#define INST222_Y 87
#define INST222_W 32
#define INST222_H 12
// [223] shape-rectangle @ (249,89) 32x8
#define INST223_X 249
#define INST223_Y 89
#define INST223_W 32
#define INST223_H 8
// [224] text-value @ (249,88) 31x10
#define INST224_X 249
#define INST224_Y 88
#define INST224_W 31
#define INST224_H 10
// [225] shape-line @ (225,52) 4x7
#define INST225_X 225
#define INST225_Y 52
#define INST225_W 4
#define INST225_H 7
// [226] shape-line @ (228,46) 4x6
#define INST226_X 228
#define INST226_Y 46
#define INST226_W 4
#define INST226_H 6
// [227] shape-line @ (232,41) 5x5
#define INST227_X 232
#define INST227_Y 41
#define INST227_W 5
#define INST227_H 5
// [228] shape-line @ (237,37) 6x4
#define INST228_X 237
#define INST228_Y 37
#define INST228_W 6
#define INST228_H 4
// [229] shape-line @ (243,34) 7x4
#define INST229_X 243
#define INST229_Y 34
#define INST229_W 7
#define INST229_H 4
// [230] shape-line @ (302,89) 4x6
#define INST230_X 302
#define INST230_Y 89
#define INST230_W 4
#define INST230_H 6
// [231] shape-line @ (299,95) 4x6
#define INST231_X 299
#define INST231_Y 95
#define INST231_W 4
#define INST231_H 6
// [232] shape-line @ (294,101) 5x5
#define INST232_X 294
#define INST232_Y 101
#define INST232_W 5
#define INST232_H 5
// [233] hud-frame @ (6,135) 101x102
#define INST233_X 6
#define INST233_Y 135
#define INST233_W 101
#define INST233_H 102
// [234] hud-frame @ (3,131) 101x102
#define INST234_X 3
#define INST234_Y 131
#define INST234_W 101
#define INST234_H 102
// [235] hud-frame @ (3,131) 100x101
#define INST235_X 3
#define INST235_Y 131
#define INST235_W 100
#define INST235_H 101
// [236] hud-frame @ (4,132) 99x100
#define INST236_X 4
#define INST236_Y 132
#define INST236_W 99
#define INST236_H 100
// [237] shape-circle @ (7,136) 95x95
#define INST237_X 7
#define INST237_Y 136
#define INST237_W 95
#define INST237_H 95
// [238] shape-circle @ (5,134) 95x95
#define INST238_X 5
#define INST238_Y 134
#define INST238_W 95
#define INST238_H 95
// [239] shape-circle @ (7,136) 93x93
#define INST239_X 7
#define INST239_Y 136
#define INST239_W 93
#define INST239_H 93
// [240] shape-circle @ (9,138) 89x89
#define INST240_X 9
#define INST240_Y 138
#define INST240_W 89
#define INST240_H 89
// [241] shape-circle @ (11,140) 85x85
#define INST241_X 11
#define INST241_Y 140
#define INST241_W 85
#define INST241_H 85
// [242] shape-circle @ (7,135) 11x11
#define INST242_X 7
#define INST242_Y 135
#define INST242_W 11
#define INST242_H 11
// [243] shape-circle @ (8,136) 9x9
#define INST243_X 8
#define INST243_Y 136
#define INST243_W 9
#define INST243_H 9
// [244] shape-circle @ (9,137) 5x5
#define INST244_X 9
#define INST244_Y 137
#define INST244_W 5
#define INST244_H 5
// [245] shape-line @ (11,137) 4x6
#define INST245_X 11
#define INST245_Y 137
#define INST245_W 4
#define INST245_H 6
// [246] shape-line @ (9,139) 6x4
#define INST246_X 9
#define INST246_Y 139
#define INST246_W 6
#define INST246_H 4
// [247] shape-circle @ (89,135) 11x11
#define INST247_X 89
#define INST247_Y 135
#define INST247_W 11
#define INST247_H 11
// [248] shape-circle @ (90,136) 9x9
#define INST248_X 90
#define INST248_Y 136
#define INST248_W 9
#define INST248_H 9
// [249] shape-circle @ (91,137) 5x5
#define INST249_X 91
#define INST249_Y 137
#define INST249_W 5
#define INST249_H 5
// [250] shape-line @ (93,137) 4x6
#define INST250_X 93
#define INST250_Y 137
#define INST250_W 4
#define INST250_H 6
// [251] shape-line @ (91,139) 6x4
#define INST251_X 91
#define INST251_Y 139
#define INST251_W 6
#define INST251_H 4
// [252] shape-circle @ (7,218) 11x11
#define INST252_X 7
#define INST252_Y 218
#define INST252_W 11
#define INST252_H 11
// [253] shape-circle @ (8,219) 9x9
#define INST253_X 8
#define INST253_Y 219
#define INST253_W 9
#define INST253_H 9
// [254] shape-circle @ (9,220) 5x5
#define INST254_X 9
#define INST254_Y 220
#define INST254_W 5
#define INST254_H 5
// [255] shape-line @ (11,220) 4x6
#define INST255_X 11
#define INST255_Y 220
#define INST255_W 4
#define INST255_H 6
// [256] shape-line @ (9,222) 6x4
#define INST256_X 9
#define INST256_Y 222
#define INST256_W 6
#define INST256_H 4
// [257] shape-circle @ (89,218) 11x11
#define INST257_X 89
#define INST257_Y 218
#define INST257_W 11
#define INST257_H 11
// [258] shape-circle @ (90,219) 9x9
#define INST258_X 90
#define INST258_Y 219
#define INST258_W 9
#define INST258_H 9
// [259] shape-circle @ (91,220) 5x5
#define INST259_X 91
#define INST259_Y 220
#define INST259_W 5
#define INST259_H 5
// [260] shape-line @ (92,221) 4x4
#define INST260_X 92
#define INST260_Y 221
#define INST260_W 4
#define INST260_H 4
// [261] shape-line @ (92,221) 4x4
#define INST261_X 92
#define INST261_Y 221
#define INST261_W 4
#define INST261_H 4
// [262] turn-coordinator @ (9,138) 88x88
#define INST262_X 9
#define INST262_Y 138
#define INST262_W 88
#define INST262_H 88
// [263] static-text @ (13,154) 80x10
#define INST263_X 13
#define INST263_Y 154
#define INST263_W 80
#define INST263_H 10
// [264] static-text @ (15,185) 16x10
#define INST264_X 15
#define INST264_Y 185
#define INST264_W 16
#define INST264_H 10
// [265] static-text @ (75,185) 16x10
#define INST265_X 75
#define INST265_Y 185
#define INST265_W 16
#define INST265_H 10
// [266] shape-line @ (13,160) 4x7
#define INST266_X 13
#define INST266_Y 160
#define INST266_W 4
#define INST266_H 7
// [267] shape-line @ (16,154) 4x6
#define INST267_X 16
#define INST267_Y 154
#define INST267_W 4
#define INST267_H 6
// [268] shape-line @ (20,149) 5x5
#define INST268_X 20
#define INST268_Y 149
#define INST268_W 5
#define INST268_H 5
// [269] shape-line @ (25,145) 6x4
#define INST269_X 25
#define INST269_Y 145
#define INST269_W 6
#define INST269_H 4
// [270] shape-line @ (31,142) 7x4
#define INST270_X 31
#define INST270_Y 142
#define INST270_W 7
#define INST270_H 4
// [271] shape-line @ (90,197) 4x6
#define INST271_X 90
#define INST271_Y 197
#define INST271_W 4
#define INST271_H 6
// [272] shape-line @ (87,203) 4x6
#define INST272_X 87
#define INST272_Y 203
#define INST272_W 4
#define INST272_H 6
// [273] shape-line @ (82,209) 5x5
#define INST273_X 82
#define INST273_Y 209
#define INST273_W 5
#define INST273_H 5
// [274] hud-frame @ (112,135) 101x102
#define INST274_X 112
#define INST274_Y 135
#define INST274_W 101
#define INST274_H 102
// [275] hud-frame @ (109,131) 101x102
#define INST275_X 109
#define INST275_Y 131
#define INST275_W 101
#define INST275_H 102
// [276] hud-frame @ (109,131) 100x101
#define INST276_X 109
#define INST276_Y 131
#define INST276_W 100
#define INST276_H 101
// [277] hud-frame @ (110,132) 99x100
#define INST277_X 110
#define INST277_Y 132
#define INST277_W 99
#define INST277_H 100
// [278] shape-circle @ (113,136) 95x95
#define INST278_X 113
#define INST278_Y 136
#define INST278_W 95
#define INST278_H 95
// [279] shape-circle @ (111,134) 95x95
#define INST279_X 111
#define INST279_Y 134
#define INST279_W 95
#define INST279_H 95
// [280] shape-circle @ (113,136) 93x93
#define INST280_X 113
#define INST280_Y 136
#define INST280_W 93
#define INST280_H 93
// [281] shape-circle @ (115,138) 89x89
#define INST281_X 115
#define INST281_Y 138
#define INST281_W 89
#define INST281_H 89
// [282] shape-circle @ (117,140) 85x85
#define INST282_X 117
#define INST282_Y 140
#define INST282_W 85
#define INST282_H 85
// [283] shape-circle @ (113,135) 11x11
#define INST283_X 113
#define INST283_Y 135
#define INST283_W 11
#define INST283_H 11
// [284] shape-circle @ (114,136) 9x9
#define INST284_X 114
#define INST284_Y 136
#define INST284_W 9
#define INST284_H 9
// [285] shape-circle @ (115,137) 5x5
#define INST285_X 115
#define INST285_Y 137
#define INST285_W 5
#define INST285_H 5
// [286] shape-line @ (117,137) 4x6
#define INST286_X 117
#define INST286_Y 137
#define INST286_W 4
#define INST286_H 6
// [287] shape-line @ (115,139) 6x4
#define INST287_X 115
#define INST287_Y 139
#define INST287_W 6
#define INST287_H 4
// [288] shape-circle @ (195,135) 11x11
#define INST288_X 195
#define INST288_Y 135
#define INST288_W 11
#define INST288_H 11
// [289] shape-circle @ (196,136) 9x9
#define INST289_X 196
#define INST289_Y 136
#define INST289_W 9
#define INST289_H 9
// [290] shape-circle @ (197,137) 5x5
#define INST290_X 197
#define INST290_Y 137
#define INST290_W 5
#define INST290_H 5
// [291] shape-line @ (199,137) 4x6
#define INST291_X 199
#define INST291_Y 137
#define INST291_W 4
#define INST291_H 6
// [292] shape-line @ (197,139) 6x4
#define INST292_X 197
#define INST292_Y 139
#define INST292_W 6
#define INST292_H 4
// [293] shape-circle @ (113,218) 11x11
#define INST293_X 113
#define INST293_Y 218
#define INST293_W 11
#define INST293_H 11
// [294] shape-circle @ (114,219) 9x9
#define INST294_X 114
#define INST294_Y 219
#define INST294_W 9
#define INST294_H 9
// [295] shape-circle @ (115,220) 5x5
#define INST295_X 115
#define INST295_Y 220
#define INST295_W 5
#define INST295_H 5
// [296] shape-line @ (116,221) 4x4
#define INST296_X 116
#define INST296_Y 221
#define INST296_W 4
#define INST296_H 4
// [297] shape-line @ (116,221) 4x4
#define INST297_X 116
#define INST297_Y 221
#define INST297_W 4
#define INST297_H 4
// [298] shape-circle @ (195,218) 11x11
#define INST298_X 195
#define INST298_Y 218
#define INST298_W 11
#define INST298_H 11
// [299] shape-circle @ (196,219) 9x9
#define INST299_X 196
#define INST299_Y 219
#define INST299_W 9
#define INST299_H 9
// [300] shape-circle @ (197,220) 5x5
#define INST300_X 197
#define INST300_Y 220
#define INST300_W 5
#define INST300_H 5
// [301] shape-line @ (197,223) 6x4
#define INST301_X 197
#define INST301_Y 223
#define INST301_W 6
#define INST301_H 4
// [302] shape-line @ (200,220) 4x6
#define INST302_X 200
#define INST302_Y 220
#define INST302_W 4
#define INST302_H 6
// [303] compass @ (115,138) 88x88
#define INST303_X 115
#define INST303_Y 138
#define INST303_W 88
#define INST303_H 88
// [304] shape-line @ (119,160) 4x7
#define INST304_X 119
#define INST304_Y 160
#define INST304_W 4
#define INST304_H 7
// [305] shape-line @ (122,154) 4x6
#define INST305_X 122
#define INST305_Y 154
#define INST305_W 4
#define INST305_H 6
// [306] shape-line @ (126,149) 5x5
#define INST306_X 126
#define INST306_Y 149
#define INST306_W 5
#define INST306_H 5
// [307] shape-line @ (131,145) 6x4
#define INST307_X 131
#define INST307_Y 145
#define INST307_W 6
#define INST307_H 4
// [308] shape-line @ (137,142) 7x4
#define INST308_X 137
#define INST308_Y 142
#define INST308_W 7
#define INST308_H 4
// [309] shape-line @ (196,197) 4x6
#define INST309_X 196
#define INST309_Y 197
#define INST309_W 4
#define INST309_H 6
// [310] shape-line @ (193,203) 4x6
#define INST310_X 193
#define INST310_Y 203
#define INST310_W 4
#define INST310_H 6
// [311] shape-line @ (188,209) 5x5
#define INST311_X 188
#define INST311_Y 209
#define INST311_W 5
#define INST311_H 5
// [312] hud-frame @ (218,135) 101x102
#define INST312_X 218
#define INST312_Y 135
#define INST312_W 101
#define INST312_H 102
// [313] hud-frame @ (215,131) 101x102
#define INST313_X 215
#define INST313_Y 131
#define INST313_W 101
#define INST313_H 102
// [314] hud-frame @ (215,131) 100x101
#define INST314_X 215
#define INST314_Y 131
#define INST314_W 100
#define INST314_H 101
// [315] hud-frame @ (216,132) 99x100
#define INST315_X 216
#define INST315_Y 132
#define INST315_W 99
#define INST315_H 100
// [316] shape-circle @ (219,136) 95x95
#define INST316_X 219
#define INST316_Y 136
#define INST316_W 95
#define INST316_H 95
// [317] shape-circle @ (217,134) 95x95
#define INST317_X 217
#define INST317_Y 134
#define INST317_W 95
#define INST317_H 95
// [318] shape-circle @ (219,136) 93x93
#define INST318_X 219
#define INST318_Y 136
#define INST318_W 93
#define INST318_H 93
// [319] shape-circle @ (221,138) 89x89
#define INST319_X 221
#define INST319_Y 138
#define INST319_W 89
#define INST319_H 89
// [320] shape-circle @ (223,140) 85x85
#define INST320_X 223
#define INST320_Y 140
#define INST320_W 85
#define INST320_H 85
// [321] shape-circle @ (219,135) 11x11
#define INST321_X 219
#define INST321_Y 135
#define INST321_W 11
#define INST321_H 11
// [322] shape-circle @ (220,136) 9x9
#define INST322_X 220
#define INST322_Y 136
#define INST322_W 9
#define INST322_H 9
// [323] shape-circle @ (221,137) 5x5
#define INST323_X 221
#define INST323_Y 137
#define INST323_W 5
#define INST323_H 5
// [324] shape-line @ (223,137) 4x6
#define INST324_X 223
#define INST324_Y 137
#define INST324_W 4
#define INST324_H 6
// [325] shape-line @ (221,139) 6x4
#define INST325_X 221
#define INST325_Y 139
#define INST325_W 6
#define INST325_H 4
// [326] shape-circle @ (301,135) 11x11
#define INST326_X 301
#define INST326_Y 135
#define INST326_W 11
#define INST326_H 11
// [327] shape-circle @ (302,136) 9x9
#define INST327_X 302
#define INST327_Y 136
#define INST327_W 9
#define INST327_H 9
// [328] shape-circle @ (303,137) 5x5
#define INST328_X 303
#define INST328_Y 137
#define INST328_W 5
#define INST328_H 5
// [329] shape-line @ (304,137) 4x6
#define INST329_X 304
#define INST329_Y 137
#define INST329_W 4
#define INST329_H 6
// [330] shape-line @ (303,138) 6x4
#define INST330_X 303
#define INST330_Y 138
#define INST330_W 6
#define INST330_H 4
// [331] shape-circle @ (219,218) 11x11
#define INST331_X 219
#define INST331_Y 218
#define INST331_W 11
#define INST331_H 11
// [332] shape-circle @ (220,219) 9x9
#define INST332_X 220
#define INST332_Y 219
#define INST332_W 9
#define INST332_H 9
// [333] shape-circle @ (221,220) 5x5
#define INST333_X 221
#define INST333_Y 220
#define INST333_W 5
#define INST333_H 5
// [334] shape-line @ (223,220) 4x6
#define INST334_X 223
#define INST334_Y 220
#define INST334_W 4
#define INST334_H 6
// [335] shape-line @ (221,222) 6x4
#define INST335_X 221
#define INST335_Y 222
#define INST335_W 6
#define INST335_H 4
// [336] shape-circle @ (301,218) 11x11
#define INST336_X 301
#define INST336_Y 218
#define INST336_W 11
#define INST336_H 11
// [337] shape-circle @ (302,219) 9x9
#define INST337_X 302
#define INST337_Y 219
#define INST337_W 9
#define INST337_H 9
// [338] shape-circle @ (303,220) 5x5
#define INST338_X 303
#define INST338_Y 220
#define INST338_W 5
#define INST338_H 5
// [339] shape-line @ (303,223) 6x4
#define INST339_X 303
#define INST339_Y 223
#define INST339_W 6
#define INST339_H 4
// [340] shape-line @ (306,220) 4x6
#define INST340_X 306
#define INST340_Y 220
#define INST340_W 4
#define INST340_H 6
// [341] static-text @ (223,210) 84x10
#define INST341_X 223
#define INST341_Y 210
#define INST341_W 84
#define INST341_H 10
// [342] dial @ (221,138) 88x88
#define INST342_X 221
#define INST342_Y 138
#define INST342_W 88
#define INST342_H 88
// [343] dial @ (223,141) 88x88
#define INST343_X 223
#define INST343_Y 141
#define INST343_W 88
#define INST343_H 88
// [344] dial @ (222,138) 88x88
#define INST344_X 222
#define INST344_Y 138
#define INST344_W 88
#define INST344_H 88
// [345] dial @ (221,138) 88x88
#define INST345_X 221
#define INST345_Y 138
#define INST345_W 88
#define INST345_H 88
// [346] shape-circle @ (263,180) 4x4
#define INST346_X 263
#define INST346_Y 180
#define INST346_W 4
#define INST346_H 4
// [347] shape-line @ (225,160) 4x7
#define INST347_X 225
#define INST347_Y 160
#define INST347_W 4
#define INST347_H 7
// [348] shape-line @ (228,154) 4x6
#define INST348_X 228
#define INST348_Y 154
#define INST348_W 4
#define INST348_H 6
// [349] shape-line @ (232,149) 5x5
#define INST349_X 232
#define INST349_Y 149
#define INST349_W 5
#define INST349_H 5
// [350] shape-line @ (237,145) 6x4
#define INST350_X 237
#define INST350_Y 145
#define INST350_W 6
#define INST350_H 4
// [351] shape-line @ (243,142) 7x4
#define INST351_X 243
#define INST351_Y 142
#define INST351_W 7
#define INST351_H 4
// [352] shape-line @ (302,197) 4x6
#define INST352_X 302
#define INST352_Y 197
#define INST352_W 4
#define INST352_H 6
// [353] shape-line @ (299,203) 4x6
#define INST353_X 299
#define INST353_Y 203
#define INST353_W 4
#define INST353_H 6
// [354] shape-line @ (294,209) 5x5
#define INST354_X 294
#define INST354_Y 209
#define INST354_W 5
#define INST354_H 5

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
  draw_shape_line_40(INST40_X, INST40_Y, INST40_W, INST40_H);
  draw_shape_line_41(INST41_X, INST41_Y, INST41_W, INST41_H);
  draw_shape_line_42(INST42_X, INST42_Y, INST42_W, INST42_H);
  draw_shape_line_43(INST43_X, INST43_Y, INST43_W, INST43_H);
  draw_shape_line_44(INST44_X, INST44_Y, INST44_W, INST44_H);
  draw_shape_line_45(INST45_X, INST45_Y, INST45_W, INST45_H);
  draw_shape_rectangle_46(INST46_X, INST46_Y, INST46_W, INST46_H);
  draw_shape_rectangle_47(INST47_X, INST47_Y, INST47_W, INST47_H);
  draw_shape_rectangle_48(INST48_X, INST48_Y, INST48_W, INST48_H);
  draw_indicator_49(INST49_X, INST49_Y, INST49_W, INST49_H);
  draw_static_text_50(INST50_X, INST50_Y, INST50_W, INST50_H);
  draw_shape_rectangle_51(INST51_X, INST51_Y, INST51_W, INST51_H);
  draw_shape_rectangle_52(INST52_X, INST52_Y, INST52_W, INST52_H);
  draw_shape_rectangle_53(INST53_X, INST53_Y, INST53_W, INST53_H);
  draw_indicator_54(INST54_X, INST54_Y, INST54_W, INST54_H);
  draw_static_text_55(INST55_X, INST55_Y, INST55_W, INST55_H);
  draw_shape_rectangle_56(INST56_X, INST56_Y, INST56_W, INST56_H);
  draw_shape_rectangle_57(INST57_X, INST57_Y, INST57_W, INST57_H);
  draw_shape_rectangle_58(INST58_X, INST58_Y, INST58_W, INST58_H);
  draw_indicator_59(INST59_X, INST59_Y, INST59_W, INST59_H);
  draw_static_text_60(INST60_X, INST60_Y, INST60_W, INST60_H);
  draw_shape_rectangle_61(INST61_X, INST61_Y, INST61_W, INST61_H);
  draw_shape_rectangle_62(INST62_X, INST62_Y, INST62_W, INST62_H);
  draw_shape_rectangle_63(INST63_X, INST63_Y, INST63_W, INST63_H);
  draw_mode_indicator_64(INST64_X, INST64_Y, INST64_W, INST64_H);
  draw_shape_rectangle_65(INST65_X, INST65_Y, INST65_W, INST65_H);
  draw_shape_rectangle_66(INST66_X, INST66_Y, INST66_W, INST66_H);
  draw_shape_rectangle_67(INST67_X, INST67_Y, INST67_W, INST67_H);
  draw_shape_rectangle_68(INST68_X, INST68_Y, INST68_W, INST68_H);
  draw_text_value_69(INST69_X, INST69_Y, INST69_W, INST69_H);
  draw_static_text_70(INST70_X, INST70_Y, INST70_W, INST70_H);
  draw_hud_frame_71(INST71_X, INST71_Y, INST71_W, INST71_H);
  draw_hud_frame_72(INST72_X, INST72_Y, INST72_W, INST72_H);
  draw_hud_frame_73(INST73_X, INST73_Y, INST73_W, INST73_H);
  draw_hud_frame_74(INST74_X, INST74_Y, INST74_W, INST74_H);
  draw_shape_circle_75(INST75_X, INST75_Y, INST75_W, INST75_H);
  draw_shape_circle_76(INST76_X, INST76_Y, INST76_W, INST76_H);
  draw_shape_circle_77(INST77_X, INST77_Y, INST77_W, INST77_H);
  draw_shape_circle_78(INST78_X, INST78_Y, INST78_W, INST78_H);
  draw_shape_circle_79(INST79_X, INST79_Y, INST79_W, INST79_H);
  draw_shape_circle_80(INST80_X, INST80_Y, INST80_W, INST80_H);
  draw_shape_circle_81(INST81_X, INST81_Y, INST81_W, INST81_H);
  draw_shape_circle_82(INST82_X, INST82_Y, INST82_W, INST82_H);
  draw_shape_line_83(INST83_X, INST83_Y, INST83_W, INST83_H);
  draw_shape_line_84(INST84_X, INST84_Y, INST84_W, INST84_H);
  draw_shape_circle_85(INST85_X, INST85_Y, INST85_W, INST85_H);
  draw_shape_circle_86(INST86_X, INST86_Y, INST86_W, INST86_H);
  draw_shape_circle_87(INST87_X, INST87_Y, INST87_W, INST87_H);
  draw_shape_line_88(INST88_X, INST88_Y, INST88_W, INST88_H);
  draw_shape_line_89(INST89_X, INST89_Y, INST89_W, INST89_H);
  draw_shape_circle_90(INST90_X, INST90_Y, INST90_W, INST90_H);
  draw_shape_circle_91(INST91_X, INST91_Y, INST91_W, INST91_H);
  draw_shape_circle_92(INST92_X, INST92_Y, INST92_W, INST92_H);
  draw_shape_line_93(INST93_X, INST93_Y, INST93_W, INST93_H);
  draw_shape_line_94(INST94_X, INST94_Y, INST94_W, INST94_H);
  draw_shape_circle_95(INST95_X, INST95_Y, INST95_W, INST95_H);
  draw_shape_circle_96(INST96_X, INST96_Y, INST96_W, INST96_H);
  draw_shape_circle_97(INST97_X, INST97_Y, INST97_W, INST97_H);
  draw_shape_line_98(INST98_X, INST98_Y, INST98_W, INST98_H);
  draw_shape_line_99(INST99_X, INST99_Y, INST99_W, INST99_H);
  draw_shape_line_100(INST100_X, INST100_Y, INST100_W, INST100_H);
  draw_shape_line_101(INST101_X, INST101_Y, INST101_W, INST101_H);
  draw_shape_line_102(INST102_X, INST102_Y, INST102_W, INST102_H);
  draw_shape_line_103(INST103_X, INST103_Y, INST103_W, INST103_H);
  draw_shape_line_104(INST104_X, INST104_Y, INST104_W, INST104_H);
  draw_shape_line_105(INST105_X, INST105_Y, INST105_W, INST105_H);
  draw_shape_line_106(INST106_X, INST106_Y, INST106_W, INST106_H);
  draw_shape_line_107(INST107_X, INST107_Y, INST107_W, INST107_H);
  draw_shape_line_108(INST108_X, INST108_Y, INST108_W, INST108_H);
  draw_shape_line_109(INST109_X, INST109_Y, INST109_W, INST109_H);
  draw_shape_line_110(INST110_X, INST110_Y, INST110_W, INST110_H);
  draw_shape_line_111(INST111_X, INST111_Y, INST111_W, INST111_H);
  draw_shape_line_112(INST112_X, INST112_Y, INST112_W, INST112_H);
  draw_shape_line_113(INST113_X, INST113_Y, INST113_W, INST113_H);
  draw_shape_line_114(INST114_X, INST114_Y, INST114_W, INST114_H);
  draw_shape_line_115(INST115_X, INST115_Y, INST115_W, INST115_H);
  draw_shape_line_116(INST116_X, INST116_Y, INST116_W, INST116_H);
  draw_shape_line_117(INST117_X, INST117_Y, INST117_W, INST117_H);
  draw_shape_line_118(INST118_X, INST118_Y, INST118_W, INST118_H);
  draw_shape_line_119(INST119_X, INST119_Y, INST119_W, INST119_H);
  draw_shape_line_120(INST120_X, INST120_Y, INST120_W, INST120_H);
  draw_shape_line_121(INST121_X, INST121_Y, INST121_W, INST121_H);
  draw_shape_line_122(INST122_X, INST122_Y, INST122_W, INST122_H);
  draw_shape_line_123(INST123_X, INST123_Y, INST123_W, INST123_H);
  draw_shape_line_124(INST124_X, INST124_Y, INST124_W, INST124_H);
  draw_shape_line_125(INST125_X, INST125_Y, INST125_W, INST125_H);
  draw_shape_line_126(INST126_X, INST126_Y, INST126_W, INST126_H);
  draw_shape_line_127(INST127_X, INST127_Y, INST127_W, INST127_H);
  draw_shape_line_128(INST128_X, INST128_Y, INST128_W, INST128_H);
  draw_shape_line_129(INST129_X, INST129_Y, INST129_W, INST129_H);
  draw_shape_line_130(INST130_X, INST130_Y, INST130_W, INST130_H);
  draw_shape_line_131(INST131_X, INST131_Y, INST131_W, INST131_H);
  draw_shape_line_132(INST132_X, INST132_Y, INST132_W, INST132_H);
  draw_shape_line_133(INST133_X, INST133_Y, INST133_W, INST133_H);
  draw_shape_line_134(INST134_X, INST134_Y, INST134_W, INST134_H);
  draw_shape_line_135(INST135_X, INST135_Y, INST135_W, INST135_H);
  draw_shape_line_136(INST136_X, INST136_Y, INST136_W, INST136_H);
  draw_shape_line_137(INST137_X, INST137_Y, INST137_W, INST137_H);
  draw_static_text_138(INST138_X, INST138_Y, INST138_W, INST138_H);
  draw_dial_139(INST139_X, INST139_Y, INST139_W, INST139_H);
  draw_dial_140(INST140_X, INST140_Y, INST140_W, INST140_H);
  draw_dial_141(INST141_X, INST141_Y, INST141_W, INST141_H);
  draw_dial_142(INST142_X, INST142_Y, INST142_W, INST142_H);
  draw_shape_circle_143(INST143_X, INST143_Y, INST143_W, INST143_H);
  draw_shape_line_144(INST144_X, INST144_Y, INST144_W, INST144_H);
  draw_shape_line_145(INST145_X, INST145_Y, INST145_W, INST145_H);
  draw_shape_line_146(INST146_X, INST146_Y, INST146_W, INST146_H);
  draw_shape_line_147(INST147_X, INST147_Y, INST147_W, INST147_H);
  draw_shape_line_148(INST148_X, INST148_Y, INST148_W, INST148_H);
  draw_shape_line_149(INST149_X, INST149_Y, INST149_W, INST149_H);
  draw_shape_line_150(INST150_X, INST150_Y, INST150_W, INST150_H);
  draw_shape_line_151(INST151_X, INST151_Y, INST151_W, INST151_H);
  draw_hud_frame_152(INST152_X, INST152_Y, INST152_W, INST152_H);
  draw_hud_frame_153(INST153_X, INST153_Y, INST153_W, INST153_H);
  draw_hud_frame_154(INST154_X, INST154_Y, INST154_W, INST154_H);
  draw_hud_frame_155(INST155_X, INST155_Y, INST155_W, INST155_H);
  draw_shape_circle_156(INST156_X, INST156_Y, INST156_W, INST156_H);
  draw_shape_circle_157(INST157_X, INST157_Y, INST157_W, INST157_H);
  draw_shape_circle_158(INST158_X, INST158_Y, INST158_W, INST158_H);
  draw_shape_circle_159(INST159_X, INST159_Y, INST159_W, INST159_H);
  draw_shape_circle_160(INST160_X, INST160_Y, INST160_W, INST160_H);
  draw_shape_circle_161(INST161_X, INST161_Y, INST161_W, INST161_H);
  draw_shape_circle_162(INST162_X, INST162_Y, INST162_W, INST162_H);
  draw_shape_circle_163(INST163_X, INST163_Y, INST163_W, INST163_H);
  draw_shape_line_164(INST164_X, INST164_Y, INST164_W, INST164_H);
  draw_shape_line_165(INST165_X, INST165_Y, INST165_W, INST165_H);
  draw_shape_circle_166(INST166_X, INST166_Y, INST166_W, INST166_H);
  draw_shape_circle_167(INST167_X, INST167_Y, INST167_W, INST167_H);
  draw_shape_circle_168(INST168_X, INST168_Y, INST168_W, INST168_H);
  draw_shape_line_169(INST169_X, INST169_Y, INST169_W, INST169_H);
  draw_shape_line_170(INST170_X, INST170_Y, INST170_W, INST170_H);
  draw_shape_circle_171(INST171_X, INST171_Y, INST171_W, INST171_H);
  draw_shape_circle_172(INST172_X, INST172_Y, INST172_W, INST172_H);
  draw_shape_circle_173(INST173_X, INST173_Y, INST173_W, INST173_H);
  draw_shape_line_174(INST174_X, INST174_Y, INST174_W, INST174_H);
  draw_shape_line_175(INST175_X, INST175_Y, INST175_W, INST175_H);
  draw_shape_circle_176(INST176_X, INST176_Y, INST176_W, INST176_H);
  draw_shape_circle_177(INST177_X, INST177_Y, INST177_W, INST177_H);
  draw_shape_circle_178(INST178_X, INST178_Y, INST178_W, INST178_H);
  draw_shape_line_179(INST179_X, INST179_Y, INST179_W, INST179_H);
  draw_shape_line_180(INST180_X, INST180_Y, INST180_W, INST180_H);
  draw_attitude_sphere_181(INST181_X, INST181_Y, INST181_W, INST181_H);
  draw_shape_line_182(INST182_X, INST182_Y, INST182_W, INST182_H);
  draw_shape_line_183(INST183_X, INST183_Y, INST183_W, INST183_H);
  draw_shape_line_184(INST184_X, INST184_Y, INST184_W, INST184_H);
  draw_shape_line_185(INST185_X, INST185_Y, INST185_W, INST185_H);
  draw_shape_line_186(INST186_X, INST186_Y, INST186_W, INST186_H);
  draw_shape_line_187(INST187_X, INST187_Y, INST187_W, INST187_H);
  draw_shape_line_188(INST188_X, INST188_Y, INST188_W, INST188_H);
  draw_shape_line_189(INST189_X, INST189_Y, INST189_W, INST189_H);
  draw_hud_frame_190(INST190_X, INST190_Y, INST190_W, INST190_H);
  draw_hud_frame_191(INST191_X, INST191_Y, INST191_W, INST191_H);
  draw_hud_frame_192(INST192_X, INST192_Y, INST192_W, INST192_H);
  draw_hud_frame_193(INST193_X, INST193_Y, INST193_W, INST193_H);
  draw_shape_circle_194(INST194_X, INST194_Y, INST194_W, INST194_H);
  draw_shape_circle_195(INST195_X, INST195_Y, INST195_W, INST195_H);
  draw_shape_circle_196(INST196_X, INST196_Y, INST196_W, INST196_H);
  draw_shape_circle_197(INST197_X, INST197_Y, INST197_W, INST197_H);
  draw_shape_circle_198(INST198_X, INST198_Y, INST198_W, INST198_H);
  draw_shape_circle_199(INST199_X, INST199_Y, INST199_W, INST199_H);
  draw_shape_circle_200(INST200_X, INST200_Y, INST200_W, INST200_H);
  draw_shape_circle_201(INST201_X, INST201_Y, INST201_W, INST201_H);
  draw_shape_line_202(INST202_X, INST202_Y, INST202_W, INST202_H);
  draw_shape_line_203(INST203_X, INST203_Y, INST203_W, INST203_H);
  draw_shape_circle_204(INST204_X, INST204_Y, INST204_W, INST204_H);
  draw_shape_circle_205(INST205_X, INST205_Y, INST205_W, INST205_H);
  draw_shape_circle_206(INST206_X, INST206_Y, INST206_W, INST206_H);
  draw_shape_line_207(INST207_X, INST207_Y, INST207_W, INST207_H);
  draw_shape_line_208(INST208_X, INST208_Y, INST208_W, INST208_H);
  draw_shape_circle_209(INST209_X, INST209_Y, INST209_W, INST209_H);
  draw_shape_circle_210(INST210_X, INST210_Y, INST210_W, INST210_H);
  draw_shape_circle_211(INST211_X, INST211_Y, INST211_W, INST211_H);
  draw_shape_line_212(INST212_X, INST212_Y, INST212_W, INST212_H);
  draw_shape_line_213(INST213_X, INST213_Y, INST213_W, INST213_H);
  draw_shape_circle_214(INST214_X, INST214_Y, INST214_W, INST214_H);
  draw_shape_circle_215(INST215_X, INST215_Y, INST215_W, INST215_H);
  draw_shape_circle_216(INST216_X, INST216_Y, INST216_W, INST216_H);
  draw_shape_line_217(INST217_X, INST217_Y, INST217_W, INST217_H);
  draw_shape_line_218(INST218_X, INST218_Y, INST218_W, INST218_H);
  draw_altimeter_dial_219(INST219_X, INST219_Y, INST219_W, INST219_H);
  draw_shape_rectangle_220(INST220_X, INST220_Y, INST220_W, INST220_H);
  draw_shape_rectangle_221(INST221_X, INST221_Y, INST221_W, INST221_H);
  draw_shape_rectangle_222(INST222_X, INST222_Y, INST222_W, INST222_H);
  draw_shape_rectangle_223(INST223_X, INST223_Y, INST223_W, INST223_H);
  draw_text_value_224(INST224_X, INST224_Y, INST224_W, INST224_H);
  draw_shape_line_225(INST225_X, INST225_Y, INST225_W, INST225_H);
  draw_shape_line_226(INST226_X, INST226_Y, INST226_W, INST226_H);
  draw_shape_line_227(INST227_X, INST227_Y, INST227_W, INST227_H);
  draw_shape_line_228(INST228_X, INST228_Y, INST228_W, INST228_H);
  draw_shape_line_229(INST229_X, INST229_Y, INST229_W, INST229_H);
  draw_shape_line_230(INST230_X, INST230_Y, INST230_W, INST230_H);
  draw_shape_line_231(INST231_X, INST231_Y, INST231_W, INST231_H);
  draw_shape_line_232(INST232_X, INST232_Y, INST232_W, INST232_H);
  draw_hud_frame_233(INST233_X, INST233_Y, INST233_W, INST233_H);
  draw_hud_frame_234(INST234_X, INST234_Y, INST234_W, INST234_H);
  draw_hud_frame_235(INST235_X, INST235_Y, INST235_W, INST235_H);
  draw_hud_frame_236(INST236_X, INST236_Y, INST236_W, INST236_H);
  draw_shape_circle_237(INST237_X, INST237_Y, INST237_W, INST237_H);
  draw_shape_circle_238(INST238_X, INST238_Y, INST238_W, INST238_H);
  draw_shape_circle_239(INST239_X, INST239_Y, INST239_W, INST239_H);
  draw_shape_circle_240(INST240_X, INST240_Y, INST240_W, INST240_H);
  draw_shape_circle_241(INST241_X, INST241_Y, INST241_W, INST241_H);
  draw_shape_circle_242(INST242_X, INST242_Y, INST242_W, INST242_H);
  draw_shape_circle_243(INST243_X, INST243_Y, INST243_W, INST243_H);
  draw_shape_circle_244(INST244_X, INST244_Y, INST244_W, INST244_H);
  draw_shape_line_245(INST245_X, INST245_Y, INST245_W, INST245_H);
  draw_shape_line_246(INST246_X, INST246_Y, INST246_W, INST246_H);
  draw_shape_circle_247(INST247_X, INST247_Y, INST247_W, INST247_H);
  draw_shape_circle_248(INST248_X, INST248_Y, INST248_W, INST248_H);
  draw_shape_circle_249(INST249_X, INST249_Y, INST249_W, INST249_H);
  draw_shape_line_250(INST250_X, INST250_Y, INST250_W, INST250_H);
  draw_shape_line_251(INST251_X, INST251_Y, INST251_W, INST251_H);
  draw_shape_circle_252(INST252_X, INST252_Y, INST252_W, INST252_H);
  draw_shape_circle_253(INST253_X, INST253_Y, INST253_W, INST253_H);
  draw_shape_circle_254(INST254_X, INST254_Y, INST254_W, INST254_H);
  draw_shape_line_255(INST255_X, INST255_Y, INST255_W, INST255_H);
  draw_shape_line_256(INST256_X, INST256_Y, INST256_W, INST256_H);
  draw_shape_circle_257(INST257_X, INST257_Y, INST257_W, INST257_H);
  draw_shape_circle_258(INST258_X, INST258_Y, INST258_W, INST258_H);
  draw_shape_circle_259(INST259_X, INST259_Y, INST259_W, INST259_H);
  draw_shape_line_260(INST260_X, INST260_Y, INST260_W, INST260_H);
  draw_shape_line_261(INST261_X, INST261_Y, INST261_W, INST261_H);
  draw_turn_coordinator_262(INST262_X, INST262_Y, INST262_W, INST262_H);
  draw_static_text_263(INST263_X, INST263_Y, INST263_W, INST263_H);
  draw_static_text_264(INST264_X, INST264_Y, INST264_W, INST264_H);
  draw_static_text_265(INST265_X, INST265_Y, INST265_W, INST265_H);
  draw_shape_line_266(INST266_X, INST266_Y, INST266_W, INST266_H);
  draw_shape_line_267(INST267_X, INST267_Y, INST267_W, INST267_H);
  draw_shape_line_268(INST268_X, INST268_Y, INST268_W, INST268_H);
  draw_shape_line_269(INST269_X, INST269_Y, INST269_W, INST269_H);
  draw_shape_line_270(INST270_X, INST270_Y, INST270_W, INST270_H);
  draw_shape_line_271(INST271_X, INST271_Y, INST271_W, INST271_H);
  draw_shape_line_272(INST272_X, INST272_Y, INST272_W, INST272_H);
  draw_shape_line_273(INST273_X, INST273_Y, INST273_W, INST273_H);
  draw_hud_frame_274(INST274_X, INST274_Y, INST274_W, INST274_H);
  draw_hud_frame_275(INST275_X, INST275_Y, INST275_W, INST275_H);
  draw_hud_frame_276(INST276_X, INST276_Y, INST276_W, INST276_H);
  draw_hud_frame_277(INST277_X, INST277_Y, INST277_W, INST277_H);
  draw_shape_circle_278(INST278_X, INST278_Y, INST278_W, INST278_H);
  draw_shape_circle_279(INST279_X, INST279_Y, INST279_W, INST279_H);
  draw_shape_circle_280(INST280_X, INST280_Y, INST280_W, INST280_H);
  draw_shape_circle_281(INST281_X, INST281_Y, INST281_W, INST281_H);
  draw_shape_circle_282(INST282_X, INST282_Y, INST282_W, INST282_H);
  draw_shape_circle_283(INST283_X, INST283_Y, INST283_W, INST283_H);
  draw_shape_circle_284(INST284_X, INST284_Y, INST284_W, INST284_H);
  draw_shape_circle_285(INST285_X, INST285_Y, INST285_W, INST285_H);
  draw_shape_line_286(INST286_X, INST286_Y, INST286_W, INST286_H);
  draw_shape_line_287(INST287_X, INST287_Y, INST287_W, INST287_H);
  draw_shape_circle_288(INST288_X, INST288_Y, INST288_W, INST288_H);
  draw_shape_circle_289(INST289_X, INST289_Y, INST289_W, INST289_H);
  draw_shape_circle_290(INST290_X, INST290_Y, INST290_W, INST290_H);
  draw_shape_line_291(INST291_X, INST291_Y, INST291_W, INST291_H);
  draw_shape_line_292(INST292_X, INST292_Y, INST292_W, INST292_H);
  draw_shape_circle_293(INST293_X, INST293_Y, INST293_W, INST293_H);
  draw_shape_circle_294(INST294_X, INST294_Y, INST294_W, INST294_H);
  draw_shape_circle_295(INST295_X, INST295_Y, INST295_W, INST295_H);
  draw_shape_line_296(INST296_X, INST296_Y, INST296_W, INST296_H);
  draw_shape_line_297(INST297_X, INST297_Y, INST297_W, INST297_H);
  draw_shape_circle_298(INST298_X, INST298_Y, INST298_W, INST298_H);
  draw_shape_circle_299(INST299_X, INST299_Y, INST299_W, INST299_H);
  draw_shape_circle_300(INST300_X, INST300_Y, INST300_W, INST300_H);
  draw_shape_line_301(INST301_X, INST301_Y, INST301_W, INST301_H);
  draw_shape_line_302(INST302_X, INST302_Y, INST302_W, INST302_H);
  draw_compass_303(INST303_X, INST303_Y, INST303_W, INST303_H);
  draw_shape_line_304(INST304_X, INST304_Y, INST304_W, INST304_H);
  draw_shape_line_305(INST305_X, INST305_Y, INST305_W, INST305_H);
  draw_shape_line_306(INST306_X, INST306_Y, INST306_W, INST306_H);
  draw_shape_line_307(INST307_X, INST307_Y, INST307_W, INST307_H);
  draw_shape_line_308(INST308_X, INST308_Y, INST308_W, INST308_H);
  draw_shape_line_309(INST309_X, INST309_Y, INST309_W, INST309_H);
  draw_shape_line_310(INST310_X, INST310_Y, INST310_W, INST310_H);
  draw_shape_line_311(INST311_X, INST311_Y, INST311_W, INST311_H);
  draw_hud_frame_312(INST312_X, INST312_Y, INST312_W, INST312_H);
  draw_hud_frame_313(INST313_X, INST313_Y, INST313_W, INST313_H);
  draw_hud_frame_314(INST314_X, INST314_Y, INST314_W, INST314_H);
  draw_hud_frame_315(INST315_X, INST315_Y, INST315_W, INST315_H);
  draw_shape_circle_316(INST316_X, INST316_Y, INST316_W, INST316_H);
  draw_shape_circle_317(INST317_X, INST317_Y, INST317_W, INST317_H);
  draw_shape_circle_318(INST318_X, INST318_Y, INST318_W, INST318_H);
  draw_shape_circle_319(INST319_X, INST319_Y, INST319_W, INST319_H);
  draw_shape_circle_320(INST320_X, INST320_Y, INST320_W, INST320_H);
  draw_shape_circle_321(INST321_X, INST321_Y, INST321_W, INST321_H);
  draw_shape_circle_322(INST322_X, INST322_Y, INST322_W, INST322_H);
  draw_shape_circle_323(INST323_X, INST323_Y, INST323_W, INST323_H);
  draw_shape_line_324(INST324_X, INST324_Y, INST324_W, INST324_H);
  draw_shape_line_325(INST325_X, INST325_Y, INST325_W, INST325_H);
  draw_shape_circle_326(INST326_X, INST326_Y, INST326_W, INST326_H);
  draw_shape_circle_327(INST327_X, INST327_Y, INST327_W, INST327_H);
  draw_shape_circle_328(INST328_X, INST328_Y, INST328_W, INST328_H);
  draw_shape_line_329(INST329_X, INST329_Y, INST329_W, INST329_H);
  draw_shape_line_330(INST330_X, INST330_Y, INST330_W, INST330_H);
  draw_shape_circle_331(INST331_X, INST331_Y, INST331_W, INST331_H);
  draw_shape_circle_332(INST332_X, INST332_Y, INST332_W, INST332_H);
  draw_shape_circle_333(INST333_X, INST333_Y, INST333_W, INST333_H);
  draw_shape_line_334(INST334_X, INST334_Y, INST334_W, INST334_H);
  draw_shape_line_335(INST335_X, INST335_Y, INST335_W, INST335_H);
  draw_shape_circle_336(INST336_X, INST336_Y, INST336_W, INST336_H);
  draw_shape_circle_337(INST337_X, INST337_Y, INST337_W, INST337_H);
  draw_shape_circle_338(INST338_X, INST338_Y, INST338_W, INST338_H);
  draw_shape_line_339(INST339_X, INST339_Y, INST339_W, INST339_H);
  draw_shape_line_340(INST340_X, INST340_Y, INST340_W, INST340_H);
  draw_static_text_341(INST341_X, INST341_Y, INST341_W, INST341_H);
  draw_dial_342(INST342_X, INST342_Y, INST342_W, INST342_H);
  draw_dial_343(INST343_X, INST343_Y, INST343_W, INST343_H);
  draw_dial_344(INST344_X, INST344_Y, INST344_W, INST344_H);
  draw_dial_345(INST345_X, INST345_Y, INST345_W, INST345_H);
  draw_shape_circle_346(INST346_X, INST346_Y, INST346_W, INST346_H);
  draw_shape_line_347(INST347_X, INST347_Y, INST347_W, INST347_H);
  draw_shape_line_348(INST348_X, INST348_Y, INST348_W, INST348_H);
  draw_shape_line_349(INST349_X, INST349_Y, INST349_W, INST349_H);
  draw_shape_line_350(INST350_X, INST350_Y, INST350_W, INST350_H);
  draw_shape_line_351(INST351_X, INST351_Y, INST351_W, INST351_H);
  draw_shape_line_352(INST352_X, INST352_Y, INST352_W, INST352_H);
  draw_shape_line_353(INST353_X, INST353_Y, INST353_W, INST353_H);
  draw_shape_line_354(INST354_X, INST354_Y, INST354_W, INST354_H);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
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
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #46:  ----
void draw_shape_line_40(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x8452;
  uint16_t ladderColor= 0x8452;
  uint16_t ladderColorUp   = 0x8452;
  uint16_t ladderColorDown = 0x8452;
  uint16_t ladderLineColorUp   = 0x8452;
  uint16_t ladderLineColorDown = 0x8452;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8452;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #47:  ----
void draw_shape_line_41(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #48:  ----
void draw_shape_line_42(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #49:  ----
void draw_shape_line_43(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #50:  ----
void draw_shape_line_44(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #51:  ----
void draw_shape_line_45(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x5AEC;
  uint16_t ladderColor= 0x5AEC;
  uint16_t ladderColorUp   = 0x5AEC;
  uint16_t ladderColorDown = 0x5AEC;
  uint16_t ladderLineColorUp   = 0x5AEC;
  uint16_t ladderLineColorDown = 0x5AEC;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x5AEC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-rectangle #52:  ----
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
  uint16_t fillColor = 0x2145;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #53:  ----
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
  uint16_t fillColor = 0xA555;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #54:  ----
void draw_shape_rectangle_48(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- indicator #55:  ----
void draw_indicator_49(int x, int y, int w, int h) {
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

// ---- static-text #56:  ----
void draw_static_text_50(int x, int y, int w, int h) {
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
  drawTxt("BATT", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #57:  ----
void draw_shape_rectangle_51(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2145;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #58:  ----
void draw_shape_rectangle_52(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xA555;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #59:  ----
void draw_shape_rectangle_53(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- indicator #60:  ----
void draw_indicator_54(int x, int y, int w, int h) {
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

// ---- static-text #61:  ----
void draw_static_text_55(int x, int y, int w, int h) {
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
  drawTxt("GPS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #62:  ----
void draw_shape_rectangle_56(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2145;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #63:  ----
void draw_shape_rectangle_57(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xA555;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #64:  ----
void draw_shape_rectangle_58(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- indicator #65:  ----
void draw_indicator_59(int x, int y, int w, int h) {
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

// ---- static-text #66:  ----
void draw_static_text_60(int x, int y, int w, int h) {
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
  drawTxt("LINK", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #67:  ----
void draw_shape_rectangle_61(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2145;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #68:  ----
void draw_shape_rectangle_62(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xA555;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #69:  ----
void draw_shape_rectangle_63(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- mode-indicator #70: HEARTBEAT.custom_mode ----
void draw_mode_indicator_64(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0x7FF3;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0x7FF3;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-rectangle #71:  ----
void draw_shape_rectangle_65(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2145;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #72:  ----
void draw_shape_rectangle_66(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xA555;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #73:  ----
void draw_shape_rectangle_67(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-rectangle #74:  ----
void draw_shape_rectangle_68(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- text-value #75: SYS_STATUS.voltage ----
void draw_text_value_69(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFD83;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFD83;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFD83;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  drawTxt(vbuf, 8.00f, cx, y + h - 2 + (1), 1, 2, color);
}

// ---- static-text #76:  ----
void draw_static_text_70(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFD83;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xFD83;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  drawTxt("V", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- hud-frame #77:  ----
void draw_hud_frame_71(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #78:  ----
void draw_hud_frame_72(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x1082;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #79:  ----
void draw_hud_frame_73(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x73CF;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 90, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 90, y + 0, x + 99, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 99, y + 9, x + 99, y + 91, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 99, y + 91, x + 90, y + 100, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 90, y + 100, x + 9, y + 100, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 100, x + 0, y + 91, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 91, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #80:  ----
void draw_hud_frame_74(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x2145;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 89, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 89, y + 0, x + 98, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 98, y + 9, x + 98, y + 90, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 98, y + 90, x + 89, y + 99, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 89, y + 99, x + 9, y + 99, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 99, x + 0, y + 90, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 90, x + 0, y + 9, 1, hfLine);
}

// ---- shape-circle #81:  ----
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
  uint16_t fillColor = 0x8410;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #82:  ----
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
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #83:  ----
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #84:  ----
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
  uint16_t fillColor = 0x0841;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0x0861;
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #89:  ----
void draw_shape_line_83(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #90:  ----
void draw_shape_line_84(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #93:  ----
void draw_shape_circle_87(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #94:  ----
void draw_shape_line_88(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #95:  ----
void draw_shape_line_89(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #97:  ----
void draw_shape_circle_91(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #99:  ----
void draw_shape_line_93(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #100:  ----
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #101:  ----
void draw_shape_circle_95(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0x7C11;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #104:  ----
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #112:  ----
void draw_shape_line_106(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.2500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #113:  ----
void draw_shape_line_107(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xEF5D;
  uint16_t ladderColor= 0xEF5D;
  uint16_t ladderColorUp   = 0xEF5D;
  uint16_t ladderColorDown = 0xEF5D;
  uint16_t ladderLineColorUp   = 0xEF5D;
  uint16_t ladderLineColorDown = 0xEF5D;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xEF5D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #114:  ----
void draw_shape_line_108(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.5000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #115:  ----
void draw_shape_line_109(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #116:  ----
void draw_shape_line_110(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #117:  ----
void draw_shape_line_111(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #126:  ----
void draw_shape_line_120(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #127:  ----
void draw_shape_line_121(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #128:  ----
void draw_shape_line_122(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #129:  ----
void draw_shape_line_123(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2DE9;
  uint16_t ladderColor= 0x2DE9;
  uint16_t ladderColorUp   = 0x2DE9;
  uint16_t ladderColorDown = 0x2DE9;
  uint16_t ladderLineColorUp   = 0x2DE9;
  uint16_t ladderLineColorDown = 0x2DE9;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2DE9;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #130:  ----
void draw_shape_line_124(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #131:  ----
void draw_shape_line_125(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #132:  ----
void draw_shape_line_126(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #133:  ----
void draw_shape_line_127(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #134:  ----
void draw_shape_line_128(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #135:  ----
void draw_shape_line_129(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.7500f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #136:  ----
void draw_shape_line_130(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #137:  ----
void draw_shape_line_131(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*1.0000f, 1, lnColor);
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

// ---- shape-line #139:  ----
void draw_shape_line_133(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #140:  ----
void draw_shape_line_134(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #141:  ----
void draw_shape_line_135(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #143:  ----
void draw_shape_line_137(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- static-text #144:  ----
void draw_static_text_138(int x, int y, int w, int h) {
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

// ---- dial #145: VFR_HUD.groundspeed ----
void draw_dial_139(int x, int y, int w, int h) {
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
  int labelInset = 8;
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

// ---- dial #146: VFR_HUD.groundspeed ----
void draw_dial_140(int x, int y, int w, int h) {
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
    if (showHub) { int hubR = 5; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #147: VFR_HUD.groundspeed ----
void draw_dial_141(int x, int y, int w, int h) {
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
    if (showHub) { int hubR = 5; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #148: VFR_HUD.groundspeed ----
void draw_dial_142(int x, int y, int w, int h) {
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
    if (showHub) { int hubR = 5; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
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
  uint16_t fillColor = 0xB596;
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

// ---- shape-line #157:  ----
void draw_shape_line_151(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- hud-frame #158:  ----
void draw_hud_frame_152(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #159:  ----
void draw_hud_frame_153(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x1082;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #160:  ----
void draw_hud_frame_154(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x73CF;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 90, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 90, y + 0, x + 99, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 99, y + 9, x + 99, y + 91, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 99, y + 91, x + 90, y + 100, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 90, y + 100, x + 9, y + 100, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 100, x + 0, y + 91, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 91, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #161:  ----
void draw_hud_frame_155(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x2145;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 89, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 89, y + 0, x + 98, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 98, y + 9, x + 98, y + 90, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 98, y + 90, x + 89, y + 99, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 89, y + 99, x + 9, y + 99, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 99, x + 0, y + 90, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 90, x + 0, y + 9, 1, hfLine);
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
  uint16_t fillColor = 0x8410;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #163:  ----
void draw_shape_circle_157(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #164:  ----
void draw_shape_circle_158(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #165:  ----
void draw_shape_circle_159(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #166:  ----
void draw_shape_circle_160(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #167:  ----
void draw_shape_circle_161(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #168:  ----
void draw_shape_circle_162(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #169:  ----
void draw_shape_circle_163(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #171:  ----
void draw_shape_line_165(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #172:  ----
void draw_shape_circle_166(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #173:  ----
void draw_shape_circle_167(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #174:  ----
void draw_shape_circle_168(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #175:  ----
void draw_shape_line_169(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #176:  ----
void draw_shape_line_170(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #180:  ----
void draw_shape_line_174(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #181:  ----
void draw_shape_line_175(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #183:  ----
void draw_shape_circle_177(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #185:  ----
void draw_shape_line_179(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #186:  ----
void draw_shape_line_180(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- attitude-sphere #187: ATTITUDE.roll ----
void draw_attitude_sphere_181(int x, int y, int w, int h) {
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
  uint16_t gndColor   = 0x6A24;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCC3;
  uint16_t northColor = 0xFAC7;

  ;

  // --- Attitude Sphere (sizes and shades are fixed at design time) ---
  float yaw = mav.heading, pitch = mav.pitch, roll = mav.roll;
  static const uint16_t PAL[72] = {0x08C5,0x1147,0x19AA,0x222D,0x2290,0x2B12,0x3375,0x3BF8,0x4C7A,0x6D1B,0x8DDC,0xB67D,0x1061,0x20A1,0x28E1,0x3902,0x4142,0x4983,0x59C3,0x6204,0x7266,0x938B,0xAC90,0xC5B5,0x31A7,0x4229,0x4ACC,0x5B4E,0x6BF1,0x7C73,0x8D16,0x9D98,0xAE3A,0xBE7B,0xCEDC,0xDF3D,0x3165,0x41E7,0x5268,0x6AEA,0x7B6C,0x8BED,0x9C6F,0xACF1,0xBD73,0xCDF5,0xD678,0xE6FA,0x738E,0x8430,0x94B2,0xAD55,0xBDF7,0xCE79,0xE71C,0xF79E,0xFFFF,0xFFFF,0xFFFF,0xFFFF,0x7143,0x8163,0x91A4,0xA9E5,0xBA05,0xCA46,0xE266,0xF2A7,0xFB08,0xFC0D,0xFCF1,0xFDF6};
  static const AttSphere S = {32, 35, 43, 0, 8, false, true, true,
    0xFFFF, 0x738E, 0xFAC7, 0xFFFF, 0xF77C, 0x4A6A, 0xFCC3, 0xFFFF,
    8.0f, 0, 0};
  S.draw(x, y, w, h, yaw, pitch, roll, PAL);
}

// ---- shape-line #188:  ----
void draw_shape_line_182(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #189:  ----
void draw_shape_line_183(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #190:  ----
void draw_shape_line_184(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #192:  ----
void draw_shape_line_186(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #193:  ----
void draw_shape_line_187(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #194:  ----
void draw_shape_line_188(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- hud-frame #196:  ----
void draw_hud_frame_190(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #197:  ----
void draw_hud_frame_191(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x1082;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #198:  ----
void draw_hud_frame_192(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x73CF;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 90, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 90, y + 0, x + 99, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 99, y + 9, x + 99, y + 91, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 99, y + 91, x + 90, y + 100, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 90, y + 100, x + 9, y + 100, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 100, x + 0, y + 91, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 91, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #199:  ----
void draw_hud_frame_193(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x2145;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 89, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 89, y + 0, x + 98, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 98, y + 9, x + 98, y + 90, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 98, y + 90, x + 89, y + 99, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 89, y + 99, x + 9, y + 99, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 99, x + 0, y + 90, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 90, x + 0, y + 9, 1, hfLine);
}

// ---- shape-circle #200:  ----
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
  uint16_t fillColor = 0x8410;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #202:  ----
void draw_shape_circle_196(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #203:  ----
void draw_shape_circle_197(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #204:  ----
void draw_shape_circle_198(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #205:  ----
void draw_shape_circle_199(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #206:  ----
void draw_shape_circle_200(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #207:  ----
void draw_shape_circle_201(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #210:  ----
void draw_shape_circle_204(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #211:  ----
void draw_shape_circle_205(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #212:  ----
void draw_shape_circle_206(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #213:  ----
void draw_shape_line_207(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #214:  ----
void draw_shape_line_208(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #218:  ----
void draw_shape_line_212(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #219:  ----
void draw_shape_line_213(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #222:  ----
void draw_shape_circle_216(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #223:  ----
void draw_shape_line_217(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #224:  ----
void draw_shape_line_218(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- altimeter-dial #225: GLOBAL_POSITION_INT.relative_alt ----
void draw_altimeter_dial_219(int x, int y, int w, int h) {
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

// ---- shape-rectangle #226:  ----
void draw_shape_rectangle_220(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #227:  ----
void draw_shape_rectangle_221(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7BF0;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #228:  ----
void draw_shape_rectangle_222(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-rectangle #229:  ----
void draw_shape_rectangle_223(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- text-value #230: GLOBAL_POSITION_INT.relative_alt ----
void draw_text_value_224(int x, int y, int w, int h) {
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

// ---- shape-line #231:  ----
void draw_shape_line_225(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #232:  ----
void draw_shape_line_226(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #233:  ----
void draw_shape_line_227(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #235:  ----
void draw_shape_line_229(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #236:  ----
void draw_shape_line_230(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #237:  ----
void draw_shape_line_231(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #238:  ----
void draw_shape_line_232(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- hud-frame #239:  ----
void draw_hud_frame_233(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #240:  ----
void draw_hud_frame_234(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x1082;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #241:  ----
void draw_hud_frame_235(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x73CF;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 90, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 90, y + 0, x + 99, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 99, y + 9, x + 99, y + 91, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 99, y + 91, x + 90, y + 100, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 90, y + 100, x + 9, y + 100, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 100, x + 0, y + 91, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 91, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #242:  ----
void draw_hud_frame_236(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x2145;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 89, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 89, y + 0, x + 98, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 98, y + 9, x + 98, y + 90, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 98, y + 90, x + 89, y + 99, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 89, y + 99, x + 9, y + 99, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 99, x + 0, y + 90, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 90, x + 0, y + 9, 1, hfLine);
}

// ---- shape-circle #243:  ----
void draw_shape_circle_237(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x8410;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #244:  ----
void draw_shape_circle_238(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #245:  ----
void draw_shape_circle_239(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #246:  ----
void draw_shape_circle_240(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #247:  ----
void draw_shape_circle_241(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #248:  ----
void draw_shape_circle_242(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #249:  ----
void draw_shape_circle_243(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #250:  ----
void draw_shape_circle_244(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #251:  ----
void draw_shape_line_245(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #252:  ----
void draw_shape_line_246(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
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
  uint16_t fillColor = 0xC639;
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
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #257:  ----
void draw_shape_line_251(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #260:  ----
void draw_shape_circle_254(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #261:  ----
void draw_shape_line_255(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #262:  ----
void draw_shape_line_256(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #264:  ----
void draw_shape_circle_258(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #266:  ----
void draw_shape_line_260(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #267:  ----
void draw_shape_line_261(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- turn-coordinator #268: ATTITUDE.roll ----
void draw_turn_coordinator_262(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFFFF;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xFFFF;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t markColor  = 0xF77C;
  uint16_t tubeColor  = 0x2986;
  uint16_t ballColor  = 0xFFFF;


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

// ---- static-text #269:  ----
void draw_static_text_263(int x, int y, int w, int h) {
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
  drawTxt("TURN", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #270:  ----
void draw_static_text_264(int x, int y, int w, int h) {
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
  drawTxt("L", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- static-text #271:  ----
void draw_static_text_265(int x, int y, int w, int h) {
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
  drawTxt("R", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-line #272:  ----
void draw_shape_line_266(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #273:  ----
void draw_shape_line_267(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #274:  ----
void draw_shape_line_268(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #275:  ----
void draw_shape_line_269(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #276:  ----
void draw_shape_line_270(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #277:  ----
void draw_shape_line_271(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #279:  ----
void draw_shape_line_273(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- hud-frame #280:  ----
void draw_hud_frame_274(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #281:  ----
void draw_hud_frame_275(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x1082;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #282:  ----
void draw_hud_frame_276(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x73CF;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 90, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 90, y + 0, x + 99, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 99, y + 9, x + 99, y + 91, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 99, y + 91, x + 90, y + 100, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 90, y + 100, x + 9, y + 100, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 100, x + 0, y + 91, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 91, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #283:  ----
void draw_hud_frame_277(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x2145;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 89, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 89, y + 0, x + 98, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 98, y + 9, x + 98, y + 90, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 98, y + 90, x + 89, y + 99, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 89, y + 99, x + 9, y + 99, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 99, x + 0, y + 90, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 90, x + 0, y + 9, 1, hfLine);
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
  uint16_t fillColor = 0x8410;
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
  uint16_t fillColor = 0x0861;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #286:  ----
void draw_shape_circle_280(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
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
  uint16_t fillColor = 0x0841;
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
  uint16_t fillColor = 0x0861;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #290:  ----
void draw_shape_circle_284(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #291:  ----
void draw_shape_circle_285(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #292:  ----
void draw_shape_line_286(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #293:  ----
void draw_shape_line_287(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #294:  ----
void draw_shape_circle_288(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #295:  ----
void draw_shape_circle_289(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #296:  ----
void draw_shape_circle_290(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #297:  ----
void draw_shape_line_291(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #298:  ----
void draw_shape_line_292(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #299:  ----
void draw_shape_circle_293(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #300:  ----
void draw_shape_circle_294(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #301:  ----
void draw_shape_circle_295(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #302:  ----
void draw_shape_line_296(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #303:  ----
void draw_shape_line_297(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #304:  ----
void draw_shape_circle_298(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #305:  ----
void draw_shape_circle_299(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #306:  ----
void draw_shape_circle_300(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #307:  ----
void draw_shape_line_301(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #308:  ----
void draw_shape_line_302(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- compass #309: VFR_HUD.heading ----
void draw_compass_303(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xFCC3;
  uint16_t txtColor    = 0xF77C;
  uint16_t tickColor   = 0xF77C;
  uint16_t labelColor  = 0xF77C;
  uint16_t hubColor    = 0x39E8;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xFCC3;
  uint16_t valueBoxColor = 0x10C3;
  uint16_t subTickColor = 0xF77C;
  uint16_t lineColor  = 0xFFFF;
  uint16_t ladderColor= 0xFFFF;
  uint16_t ladderColorUp   = 0xFFFF;
  uint16_t ladderColorDown = 0xFFFF;
  uint16_t ladderLineColorUp   = 0xFFFF;
  uint16_t ladderLineColorDown = 0xFFFF;
  uint16_t refColor   = 0xFCE7;
  uint16_t northColor = 0xFAC7;


  // --- Compass (rotating card - the ring turns, the pointer stays fixed) ---
  float hdgRaw = mav.heading, heading = nz(hdgRaw);
  bool showLabels     = true;
  bool showHeadingText= true;
  bool showTicks      = true;
  bool showHub        = false;
  int edgeDist = 0;
  int labelInset = 0;
  // The ring, labels, pointer and readout all change every frame since
  // the ring itself rotates with heading - there is no static content
  // here to cache, so (unlike VSI/Turn Coordinator/Altimeter Dial/
  // Groundspeed Dial, which really do have a static face under a
  // moving needle) the background needs a fresh fill every frame too,
  // or each frame's rotated ticks are drawn over the previous frame's
  // instead of a clean background, leaving a smeared trail as it turns.
  ;
  float hdgRad = (-heading + rot) * RAD;
  // The ring's 36 tick angles are always the same 36 values, only the
  // heading offset changes - so their cos/sin are baked in as constants
  // at generation time, and each frame needs only ONE trig call (for the
  // heading itself), with every tick's rotated position then coming from
  // the angle-addition identity (cos(a+b)=cos a cos b - sin a sin b) -
  // a handful of multiplies instead of a full transcendental call, which
  // matters a great deal given the RP2040 has no hardware FPU.
  static const float _ringCS[36][2] = {
    {0.000000f,-1.000000f},
    {0.173648f,-0.984808f},
    {0.342020f,-0.939693f},
    {0.500000f,-0.866025f},
    {0.642788f,-0.766044f},
    {0.766044f,-0.642788f},
    {0.866025f,-0.500000f},
    {0.939693f,-0.342020f},
    {0.984808f,-0.173648f},
    {1.000000f,0.000000f},
    {0.984808f,0.173648f},
    {0.939693f,0.342020f},
    {0.866025f,0.500000f},
    {0.766044f,0.642788f},
    {0.642788f,0.766044f},
    {0.500000f,0.866025f},
    {0.342020f,0.939693f},
    {0.173648f,0.984808f},
    {0.000000f,1.000000f},
    {-0.173648f,0.984808f},
    {-0.342020f,0.939693f},
    {-0.500000f,0.866025f},
    {-0.642788f,0.766044f},
    {-0.766044f,0.642788f},
    {-0.866025f,0.500000f},
    {-0.939693f,0.342020f},
    {-0.984808f,0.173648f},
    {-1.000000f,0.000000f},
    {-0.984808f,-0.173648f},
    {-0.939693f,-0.342020f},
    {-0.866025f,-0.500000f},
    {-0.766044f,-0.642788f},
    {-0.642788f,-0.766044f},
    {-0.500000f,-0.866025f},
    {-0.342020f,-0.939693f},
    {-0.173648f,-0.984808f},
  };
  float hdgCos = cosFast(hdgRad), hdgSin = sinFast(hdgRad);
  // Full 360 degree tick ring, rotated by heading so the correct side always
  // faces up - NOT limited to a front arc, or the back half goes missing.
  if (showTicks && tickColor != C_TRANSPARENT) {
    for (int i = 0; i < 36; i++) {
      int a = i * 10;
      float baseCos = _ringCS[i][0], baseSin = _ringCS[i][1];
      float rc = baseCos*hdgCos - baseSin*hdgSin;
      float rs = baseSin*hdgCos + baseCos*hdgSin;
      bool major = (a % 30 == 0);
      int tLen = (major ? 7 : 3);
      int inner = (r - 2 - edgeDist) - tLen;
      GFX.drawLine(cx + rc*(r-2-edgeDist), cy + rs*(r-2-edgeDist),
                   cx + rc*inner, cy + rs*inner, tickColor);
    }
  }
  if (showLabels) {
    const char* cards[] = {"N","E","S","W"};
    uint16_t colors[] = {northColor, txtColor, txtColor, txtColor};
    float labelDist = 26.00f;
    float cardPx = 8.00f;
    // The 4 cardinal base angles are just 0/90/180/270 offsets from the
    // same start, i.e. ring indices 0, 9, 18, 27 - reuse the same table.
    for (int i = 0; i < 4; i++) {
      if (colors[i] == C_TRANSPARENT) continue;
      float baseCos = _ringCS[i*9][0], baseSin = _ringCS[i*9][1];
      float rc = baseCos*hdgCos - baseSin*hdgSin;
      float rs = baseSin*hdgCos + baseCos*hdgSin;
      drawTxt(cards[i], cardPx, cx + rc*labelDist, cy + rs*labelDist, 1, 1, colors[i]);
    }
  }
  // Border drawn before the fixed overlay so the pointer/hub/text sit on top
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<0;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
  // Fixed pointer at top - does not rotate with heading (the ring
  // does), but still needs to rotate with the instrument's own static
  // rotation setting, same as everything else non-textual here.
  if (ptrColor != C_TRANSPARENT) {
    float pr = -rot * RAD, pc = cosFast(pr), ps = sinFast(pr);
    float ptrW = max(3.0f, r*0.1f), ptrH = max(5.0f, r*0.15f);
    float pp[3][2] = {{0,-r+1},{-ptrW,-r+1+ptrH},{ptrW,-r+1+ptrH}};
    int px[3], py[3];
    for (int i=0;i<3;i++) { px[i]=cx+pp[i][0]*pc+pp[i][1]*ps; py[i]=cy-pp[i][0]*ps+pp[i][1]*pc; }
    GFX.fillTriangle(px[0],py[0], px[1],py[1], px[2],py[2], ptrColor);
  }
  if (showHub) { float hubR=max(3.0f,r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); if (ptrColor != C_TRANSPARENT) GFX.drawCircle(cx, cy, hubR, ptrColor); }
  // Digital heading readout
  if (showHeadingText) {
    char hbuf[8]; snprintf(hbuf, sizeof(hbuf), "%03d", (int)((lroundf(heading) % 360 + 360) % 360)); if (isnan(hdgRaw)) strcpy(hbuf, "---");
    drawTxt(hbuf, 8.00f, cx, cy + r*0.4f + (-17), 1, 1, txtColor, valueBoxColor, 2, 2);
  }
}

// ---- shape-line #310:  ----
void draw_shape_line_304(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #311:  ----
void draw_shape_line_305(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #312:  ----
void draw_shape_line_306(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #313:  ----
void draw_shape_line_307(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #314:  ----
void draw_shape_line_308(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #315:  ----
void draw_shape_line_309(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #316:  ----
void draw_shape_line_310(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #317:  ----
void draw_shape_line_311(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- hud-frame #318:  ----
void draw_hud_frame_312(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #319:  ----
void draw_hud_frame_313(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x1082;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 91, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 91, y + 0, x + 100, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 100, y + 9, x + 100, y + 92, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 100, y + 92, x + 91, y + 101, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 91, y + 101, x + 9, y + 101, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 101, x + 0, y + 92, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 92, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #320:  ----
void draw_hud_frame_314(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x73CF;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 90, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 90, y + 0, x + 99, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 99, y + 9, x + 99, y + 91, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 99, y + 91, x + 90, y + 100, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 90, y + 100, x + 9, y + 100, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 100, x + 0, y + 91, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 91, x + 0, y + 9, 1, hfLine);
}

// ---- hud-frame #321:  ----
void draw_hud_frame_315(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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
  uint16_t hfFill = 0x2145;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      int ri = yy < 9 ? 9 - yy : (yy > h-1-9 ? yy - (h-1-9) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 9, x + 9, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 9, y + 0, x + 89, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 89, y + 0, x + 98, y + 9, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 98, y + 9, x + 98, y + 90, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 98, y + 90, x + 89, y + 99, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 89, y + 99, x + 9, y + 99, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 9, y + 99, x + 0, y + 90, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 90, x + 0, y + 9, 1, hfLine);
}

// ---- shape-circle #322:  ----
void draw_shape_circle_316(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x8410;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #323:  ----
void draw_shape_circle_317(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #324:  ----
void draw_shape_circle_318(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x10C3;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #325:  ----
void draw_shape_circle_319(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #326:  ----
void draw_shape_circle_320(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-circle #327:  ----
void draw_shape_circle_321(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #328:  ----
void draw_shape_circle_322(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #329:  ----
void draw_shape_circle_323(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #330:  ----
void draw_shape_line_324(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #331:  ----
void draw_shape_line_325(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #332:  ----
void draw_shape_circle_326(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #333:  ----
void draw_shape_circle_327(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #334:  ----
void draw_shape_circle_328(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #335:  ----
void draw_shape_line_329(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #336:  ----
void draw_shape_line_330(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #337:  ----
void draw_shape_circle_331(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #338:  ----
void draw_shape_circle_332(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #339:  ----
void draw_shape_circle_333(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #340:  ----
void draw_shape_line_334(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #341:  ----
void draw_shape_line_335(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #342:  ----
void draw_shape_circle_336(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x2125;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #343:  ----
void draw_shape_circle_337(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0x7C11;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #344:  ----
void draw_shape_circle_338(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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
  uint16_t fillColor = 0xC639;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #345:  ----
void draw_shape_line_339(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #346:  ----
void draw_shape_line_340(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
  uint16_t valueBoxColor = 0x1905;
  uint16_t subTickColor = 0x7C53;
  uint16_t lineColor  = 0x2104;
  uint16_t ladderColor= 0x2104;
  uint16_t ladderColorUp   = 0x2104;
  uint16_t ladderColorDown = 0x2104;
  uint16_t ladderLineColorUp   = 0x2104;
  uint16_t ladderLineColorDown = 0x2104;
  uint16_t refColor   = 0xFCE7;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x2104;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #347:  ----
void draw_static_text_341(int x, int y, int w, int h) {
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

// ---- dial #348: VFR_HUD.climb ----
void draw_dial_342(int x, int y, int w, int h) {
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
  int labelInset = 8;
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

// ---- dial #349: VFR_HUD.climb ----
void draw_dial_343(int x, int y, int w, int h) {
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
    if (showHub) { int hubR = 5; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #350: VFR_HUD.climb ----
void draw_dial_344(int x, int y, int w, int h) {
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
    if (showHub) { int hubR = 5; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #351: VFR_HUD.climb ----
void draw_dial_345(int x, int y, int w, int h) {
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
    if (showHub) { int hubR = 5; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x39E8); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #352:  ----
void draw_shape_circle_346(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
  uint16_t txtColor    = 0xFFFF;
  uint16_t tickColor   = 0x7C53;
  uint16_t labelColor  = 0xEF7E;
  uint16_t hubColor    = 0x3A2A;
  uint16_t color      = 0xFCE7;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x4E99;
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

// ---- shape-line #353:  ----
void draw_shape_line_347(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #354:  ----
void draw_shape_line_348(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #355:  ----
void draw_shape_line_349(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #356:  ----
void draw_shape_line_350(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #357:  ----
void draw_shape_line_351(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #358:  ----
void draw_shape_line_352(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #359:  ----
void draw_shape_line_353(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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

// ---- shape-line #360:  ----
void draw_shape_line_354(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = 0x3A2A;
  uint16_t ptrColor    = 0xFCE7;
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


// ============================================================
// End of generated code - AvionixForge
// ============================================================
