// ============================================================
// AvionixForge - Generated Instrument Cluster Code
// ------------------------------------------------------------
// Panel       : HX8357
// Effective   : 480 x 320 px
// Color depth : 8-bit RGB332 (expanded to RGB565 on push)
// Rotation    : 0 deg  (setRotation = 1)
// Instruments : 568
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

#define C_BG      0x64  // canvas background (#6d2400)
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

#define ATT_MAX_R 65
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
// [0] shape-line @ (0,1) 160x4
#define INST0_X 0
#define INST0_Y 1
#define INST0_W 160
#define INST0_H 4
// [1] shape-line @ (160,1) 160x4
#define INST1_X 160
#define INST1_Y 1
#define INST1_W 160
#define INST1_H 4
// [2] shape-line @ (320,1) 159x4
#define INST2_X 320
#define INST2_Y 1
#define INST2_W 159
#define INST2_H 4
// [3] shape-line @ (0,7) 160x4
#define INST3_X 0
#define INST3_Y 7
#define INST3_W 160
#define INST3_H 4
// [4] shape-line @ (160,6) 160x4
#define INST4_X 160
#define INST4_Y 6
#define INST4_W 160
#define INST4_H 4
// [5] shape-line @ (320,6) 159x4
#define INST5_X 320
#define INST5_Y 6
#define INST5_W 159
#define INST5_H 4
// [6] shape-line @ (0,12) 160x4
#define INST6_X 0
#define INST6_Y 12
#define INST6_W 160
#define INST6_H 4
// [7] shape-line @ (160,12) 160x4
#define INST7_X 160
#define INST7_Y 12
#define INST7_W 160
#define INST7_H 4
// [8] shape-line @ (320,15) 159x4
#define INST8_X 320
#define INST8_Y 15
#define INST8_W 159
#define INST8_H 4
// [9] shape-line @ (0,19) 160x4
#define INST9_X 0
#define INST9_Y 19
#define INST9_W 160
#define INST9_H 4
// [10] shape-line @ (160,18) 160x4
#define INST10_X 160
#define INST10_Y 18
#define INST10_W 160
#define INST10_H 4
// [11] shape-line @ (320,18) 159x4
#define INST11_X 320
#define INST11_Y 18
#define INST11_W 159
#define INST11_H 4
// [12] shape-line @ (0,24) 160x4
#define INST12_X 0
#define INST12_Y 24
#define INST12_W 160
#define INST12_H 4
// [13] shape-line @ (160,24) 160x4
#define INST13_X 160
#define INST13_Y 24
#define INST13_W 160
#define INST13_H 4
// [14] shape-line @ (320,25) 159x4
#define INST14_X 320
#define INST14_Y 25
#define INST14_W 159
#define INST14_H 4
// [15] shape-line @ (0,30) 160x4
#define INST15_X 0
#define INST15_Y 30
#define INST15_W 160
#define INST15_H 4
// [16] shape-line @ (160,30) 160x4
#define INST16_X 160
#define INST16_Y 30
#define INST16_W 160
#define INST16_H 4
// [17] shape-line @ (320,32) 159x4
#define INST17_X 320
#define INST17_Y 32
#define INST17_W 159
#define INST17_H 4
// [18] shape-line @ (0,36) 160x4
#define INST18_X 0
#define INST18_Y 36
#define INST18_W 160
#define INST18_H 4
// [19] shape-line @ (160,40) 160x4
#define INST19_X 160
#define INST19_Y 40
#define INST19_W 160
#define INST19_H 4
// [20] shape-line @ (320,37) 159x4
#define INST20_X 320
#define INST20_Y 37
#define INST20_W 159
#define INST20_H 4
// [21] shape-line @ (0,44) 160x4
#define INST21_X 0
#define INST21_Y 44
#define INST21_W 160
#define INST21_H 4
// [22] shape-line @ (160,44) 160x4
#define INST22_X 160
#define INST22_Y 44
#define INST22_W 160
#define INST22_H 4
// [23] shape-line @ (320,44) 159x4
#define INST23_X 320
#define INST23_Y 44
#define INST23_W 159
#define INST23_H 4
// [24] shape-line @ (0,53) 160x4
#define INST24_X 0
#define INST24_Y 53
#define INST24_W 160
#define INST24_H 4
// [25] shape-line @ (160,52) 160x4
#define INST25_X 160
#define INST25_Y 52
#define INST25_W 160
#define INST25_H 4
// [26] shape-line @ (320,52) 159x4
#define INST26_X 320
#define INST26_Y 52
#define INST26_W 159
#define INST26_H 4
// [27] shape-line @ (0,56) 160x4
#define INST27_X 0
#define INST27_Y 56
#define INST27_W 160
#define INST27_H 4
// [28] shape-line @ (160,56) 160x4
#define INST28_X 160
#define INST28_Y 56
#define INST28_W 160
#define INST28_H 4
// [29] shape-line @ (320,56) 159x4
#define INST29_X 320
#define INST29_Y 56
#define INST29_W 159
#define INST29_H 4
// [30] shape-line @ (0,64) 160x4
#define INST30_X 0
#define INST30_Y 64
#define INST30_W 160
#define INST30_H 4
// [31] shape-line @ (160,63) 160x4
#define INST31_X 160
#define INST31_Y 63
#define INST31_W 160
#define INST31_H 4
// [32] shape-line @ (320,63) 159x4
#define INST32_X 320
#define INST32_Y 63
#define INST32_W 159
#define INST32_H 4
// [33] shape-line @ (0,66) 160x4
#define INST33_X 0
#define INST33_Y 66
#define INST33_W 160
#define INST33_H 4
// [34] shape-line @ (160,69) 160x4
#define INST34_X 160
#define INST34_Y 69
#define INST34_W 160
#define INST34_H 4
// [35] shape-line @ (320,67) 159x4
#define INST35_X 320
#define INST35_Y 67
#define INST35_W 159
#define INST35_H 4
// [36] shape-line @ (0,73) 160x4
#define INST36_X 0
#define INST36_Y 73
#define INST36_W 160
#define INST36_H 4
// [37] shape-line @ (160,73) 160x4
#define INST37_X 160
#define INST37_Y 73
#define INST37_W 160
#define INST37_H 4
// [38] shape-line @ (320,73) 159x4
#define INST38_X 320
#define INST38_Y 73
#define INST38_W 159
#define INST38_H 4
// [39] shape-line @ (0,81) 160x4
#define INST39_X 0
#define INST39_Y 81
#define INST39_W 160
#define INST39_H 4
// [40] shape-line @ (160,82) 160x4
#define INST40_X 160
#define INST40_Y 82
#define INST40_W 160
#define INST40_H 4
// [41] shape-line @ (320,82) 159x4
#define INST41_X 320
#define INST41_Y 82
#define INST41_W 159
#define INST41_H 4
// [42] shape-line @ (0,86) 160x4
#define INST42_X 0
#define INST42_Y 86
#define INST42_W 160
#define INST42_H 4
// [43] shape-line @ (160,84) 160x4
#define INST43_X 160
#define INST43_Y 84
#define INST43_W 160
#define INST43_H 4
// [44] shape-line @ (320,84) 159x4
#define INST44_X 320
#define INST44_Y 84
#define INST44_W 159
#define INST44_H 4
// [45] shape-line @ (0,94) 160x4
#define INST45_X 0
#define INST45_Y 94
#define INST45_W 160
#define INST45_H 4
// [46] shape-line @ (160,93) 160x4
#define INST46_X 160
#define INST46_Y 93
#define INST46_W 160
#define INST46_H 4
// [47] shape-line @ (320,93) 159x4
#define INST47_X 320
#define INST47_Y 93
#define INST47_W 159
#define INST47_H 4
// [48] shape-line @ (0,98) 160x4
#define INST48_X 0
#define INST48_Y 98
#define INST48_W 160
#define INST48_H 4
// [49] shape-line @ (160,97) 160x4
#define INST49_X 160
#define INST49_Y 97
#define INST49_W 160
#define INST49_H 4
// [50] shape-line @ (320,97) 159x4
#define INST50_X 320
#define INST50_Y 97
#define INST50_W 159
#define INST50_H 4
// [51] shape-line @ (0,103) 160x4
#define INST51_X 0
#define INST51_Y 103
#define INST51_W 160
#define INST51_H 4
// [52] shape-line @ (160,103) 160x4
#define INST52_X 160
#define INST52_Y 103
#define INST52_W 160
#define INST52_H 4
// [53] shape-line @ (320,103) 159x4
#define INST53_X 320
#define INST53_Y 103
#define INST53_W 159
#define INST53_H 4
// [54] shape-line @ (0,109) 160x4
#define INST54_X 0
#define INST54_Y 109
#define INST54_W 160
#define INST54_H 4
// [55] shape-line @ (160,110) 160x4
#define INST55_X 160
#define INST55_Y 110
#define INST55_W 160
#define INST55_H 4
// [56] shape-line @ (320,112) 159x4
#define INST56_X 320
#define INST56_Y 112
#define INST56_W 159
#define INST56_H 4
// [57] shape-line @ (0,117) 160x4
#define INST57_X 0
#define INST57_Y 117
#define INST57_W 160
#define INST57_H 4
// [58] shape-line @ (160,116) 160x4
#define INST58_X 160
#define INST58_Y 116
#define INST58_W 160
#define INST58_H 4
// [59] shape-line @ (320,116) 159x4
#define INST59_X 320
#define INST59_Y 116
#define INST59_W 159
#define INST59_H 4
// [60] shape-line @ (0,122) 160x4
#define INST60_X 0
#define INST60_Y 122
#define INST60_W 160
#define INST60_H 4
// [61] shape-line @ (160,121) 160x4
#define INST61_X 160
#define INST61_Y 121
#define INST61_W 160
#define INST61_H 4
// [62] shape-line @ (320,121) 159x4
#define INST62_X 320
#define INST62_Y 121
#define INST62_W 159
#define INST62_H 4
// [63] shape-line @ (0,128) 160x4
#define INST63_X 0
#define INST63_Y 128
#define INST63_W 160
#define INST63_H 4
// [64] shape-line @ (160,128) 160x4
#define INST64_X 160
#define INST64_Y 128
#define INST64_W 160
#define INST64_H 4
// [65] shape-line @ (320,131) 159x4
#define INST65_X 320
#define INST65_Y 131
#define INST65_W 159
#define INST65_H 4
// [66] shape-line @ (0,133) 160x4
#define INST66_X 0
#define INST66_Y 133
#define INST66_W 160
#define INST66_H 4
// [67] shape-line @ (160,134) 160x4
#define INST67_X 160
#define INST67_Y 134
#define INST67_W 160
#define INST67_H 4
// [68] shape-line @ (320,136) 159x4
#define INST68_X 320
#define INST68_Y 136
#define INST68_W 159
#define INST68_H 4
// [69] shape-line @ (0,141) 160x4
#define INST69_X 0
#define INST69_Y 141
#define INST69_W 160
#define INST69_H 4
// [70] shape-line @ (160,141) 160x4
#define INST70_X 160
#define INST70_Y 141
#define INST70_W 160
#define INST70_H 4
// [71] shape-line @ (320,144) 159x4
#define INST71_X 320
#define INST71_Y 144
#define INST71_W 159
#define INST71_H 4
// [72] shape-line @ (0,146) 160x4
#define INST72_X 0
#define INST72_Y 146
#define INST72_W 160
#define INST72_H 4
// [73] shape-line @ (160,149) 160x4
#define INST73_X 160
#define INST73_Y 149
#define INST73_W 160
#define INST73_H 4
// [74] shape-line @ (320,149) 159x4
#define INST74_X 320
#define INST74_Y 149
#define INST74_W 159
#define INST74_H 4
// [75] shape-line @ (0,151) 160x4
#define INST75_X 0
#define INST75_Y 151
#define INST75_W 160
#define INST75_H 4
// [76] shape-line @ (160,154) 160x4
#define INST76_X 160
#define INST76_Y 154
#define INST76_W 160
#define INST76_H 4
// [77] shape-line @ (320,151) 159x4
#define INST77_X 320
#define INST77_Y 151
#define INST77_W 159
#define INST77_H 4
// [78] shape-line @ (0,157) 160x4
#define INST78_X 0
#define INST78_Y 157
#define INST78_W 160
#define INST78_H 4
// [79] shape-line @ (160,156) 160x4
#define INST79_X 160
#define INST79_Y 156
#define INST79_W 160
#define INST79_H 4
// [80] shape-line @ (320,156) 159x4
#define INST80_X 320
#define INST80_Y 156
#define INST80_W 159
#define INST80_H 4
// [81] shape-line @ (0,162) 160x4
#define INST81_X 0
#define INST81_Y 162
#define INST81_W 160
#define INST81_H 4
// [82] shape-line @ (160,163) 160x4
#define INST82_X 160
#define INST82_Y 163
#define INST82_W 160
#define INST82_H 4
// [83] shape-line @ (320,163) 159x4
#define INST83_X 320
#define INST83_Y 163
#define INST83_W 159
#define INST83_H 4
// [84] shape-line @ (0,170) 160x4
#define INST84_X 0
#define INST84_Y 170
#define INST84_W 160
#define INST84_H 4
// [85] shape-line @ (160,170) 160x4
#define INST85_X 160
#define INST85_Y 170
#define INST85_W 160
#define INST85_H 4
// [86] shape-line @ (320,171) 159x4
#define INST86_X 320
#define INST86_Y 171
#define INST86_W 159
#define INST86_H 4
// [87] shape-line @ (0,178) 160x4
#define INST87_X 0
#define INST87_Y 178
#define INST87_W 160
#define INST87_H 4
// [88] shape-line @ (160,178) 160x4
#define INST88_X 160
#define INST88_Y 178
#define INST88_W 160
#define INST88_H 4
// [89] shape-line @ (320,178) 159x4
#define INST89_X 320
#define INST89_Y 178
#define INST89_W 159
#define INST89_H 4
// [90] shape-line @ (0,183) 160x4
#define INST90_X 0
#define INST90_Y 183
#define INST90_W 160
#define INST90_H 4
// [91] shape-line @ (160,183) 160x4
#define INST91_X 160
#define INST91_Y 183
#define INST91_W 160
#define INST91_H 4
// [92] shape-line @ (320,183) 159x4
#define INST92_X 320
#define INST92_Y 183
#define INST92_W 159
#define INST92_H 4
// [93] shape-line @ (0,186) 160x4
#define INST93_X 0
#define INST93_Y 186
#define INST93_W 160
#define INST93_H 4
// [94] shape-line @ (160,188) 160x4
#define INST94_X 160
#define INST94_Y 188
#define INST94_W 160
#define INST94_H 4
// [95] shape-line @ (320,188) 159x4
#define INST95_X 320
#define INST95_Y 188
#define INST95_W 159
#define INST95_H 4
// [96] shape-line @ (0,194) 160x4
#define INST96_X 0
#define INST96_Y 194
#define INST96_W 160
#define INST96_H 4
// [97] shape-line @ (160,195) 160x4
#define INST97_X 160
#define INST97_Y 195
#define INST97_W 160
#define INST97_H 4
// [98] shape-line @ (320,196) 159x4
#define INST98_X 320
#define INST98_Y 196
#define INST98_W 159
#define INST98_H 4
// [99] shape-line @ (0,200) 160x4
#define INST99_X 0
#define INST99_Y 200
#define INST99_W 160
#define INST99_H 4
// [100] shape-line @ (160,202) 160x4
#define INST100_X 160
#define INST100_Y 202
#define INST100_W 160
#define INST100_H 4
// [101] shape-line @ (320,200) 159x4
#define INST101_X 320
#define INST101_Y 200
#define INST101_W 159
#define INST101_H 4
// [102] shape-line @ (0,207) 160x4
#define INST102_X 0
#define INST102_Y 207
#define INST102_W 160
#define INST102_H 4
// [103] shape-line @ (160,207) 160x4
#define INST103_X 160
#define INST103_Y 207
#define INST103_W 160
#define INST103_H 4
// [104] shape-line @ (320,207) 159x4
#define INST104_X 320
#define INST104_Y 207
#define INST104_W 159
#define INST104_H 4
// [105] shape-line @ (0,213) 160x4
#define INST105_X 0
#define INST105_Y 213
#define INST105_W 160
#define INST105_H 4
// [106] shape-line @ (160,213) 160x4
#define INST106_X 160
#define INST106_Y 213
#define INST106_W 160
#define INST106_H 4
// [107] shape-line @ (320,213) 159x4
#define INST107_X 320
#define INST107_Y 213
#define INST107_W 159
#define INST107_H 4
// [108] shape-line @ (0,219) 160x4
#define INST108_X 0
#define INST108_Y 219
#define INST108_W 160
#define INST108_H 4
// [109] shape-line @ (160,219) 160x4
#define INST109_X 160
#define INST109_Y 219
#define INST109_W 160
#define INST109_H 4
// [110] shape-line @ (320,221) 159x4
#define INST110_X 320
#define INST110_Y 221
#define INST110_W 159
#define INST110_H 4
// [111] shape-line @ (0,222) 160x4
#define INST111_X 0
#define INST111_Y 222
#define INST111_W 160
#define INST111_H 4
// [112] shape-line @ (160,224) 160x4
#define INST112_X 160
#define INST112_Y 224
#define INST112_W 160
#define INST112_H 4
// [113] shape-line @ (320,224) 159x4
#define INST113_X 320
#define INST113_Y 224
#define INST113_W 159
#define INST113_H 4
// [114] shape-line @ (0,232) 160x4
#define INST114_X 0
#define INST114_Y 232
#define INST114_W 160
#define INST114_H 4
// [115] shape-line @ (160,232) 160x4
#define INST115_X 160
#define INST115_Y 232
#define INST115_W 160
#define INST115_H 4
// [116] shape-line @ (320,232) 159x4
#define INST116_X 320
#define INST116_Y 232
#define INST116_W 159
#define INST116_H 4
// [117] shape-line @ (0,235) 160x4
#define INST117_X 0
#define INST117_Y 235
#define INST117_W 160
#define INST117_H 4
// [118] shape-line @ (160,235) 160x4
#define INST118_X 160
#define INST118_Y 235
#define INST118_W 160
#define INST118_H 4
// [119] shape-line @ (320,235) 159x4
#define INST119_X 320
#define INST119_Y 235
#define INST119_W 159
#define INST119_H 4
// [120] shape-line @ (0,242) 160x4
#define INST120_X 0
#define INST120_Y 242
#define INST120_W 160
#define INST120_H 4
// [121] shape-line @ (160,242) 160x4
#define INST121_X 160
#define INST121_Y 242
#define INST121_W 160
#define INST121_H 4
// [122] shape-line @ (320,244) 159x4
#define INST122_X 320
#define INST122_Y 244
#define INST122_W 159
#define INST122_H 4
// [123] shape-line @ (0,248) 160x4
#define INST123_X 0
#define INST123_Y 248
#define INST123_W 160
#define INST123_H 4
// [124] shape-line @ (160,249) 160x4
#define INST124_X 160
#define INST124_Y 249
#define INST124_W 160
#define INST124_H 4
// [125] shape-line @ (320,249) 159x4
#define INST125_X 320
#define INST125_Y 249
#define INST125_W 159
#define INST125_H 4
// [126] shape-line @ (0,254) 160x4
#define INST126_X 0
#define INST126_Y 254
#define INST126_W 160
#define INST126_H 4
// [127] shape-line @ (160,254) 160x4
#define INST127_X 160
#define INST127_Y 254
#define INST127_W 160
#define INST127_H 4
// [128] shape-line @ (320,257) 159x4
#define INST128_X 320
#define INST128_Y 257
#define INST128_W 159
#define INST128_H 4
// [129] shape-line @ (0,259) 160x4
#define INST129_X 0
#define INST129_Y 259
#define INST129_W 160
#define INST129_H 4
// [130] shape-line @ (160,259) 160x4
#define INST130_X 160
#define INST130_Y 259
#define INST130_W 160
#define INST130_H 4
// [131] shape-line @ (320,258) 159x4
#define INST131_X 320
#define INST131_Y 258
#define INST131_W 159
#define INST131_H 4
// [132] shape-line @ (0,266) 160x4
#define INST132_X 0
#define INST132_Y 266
#define INST132_W 160
#define INST132_H 4
// [133] shape-line @ (160,269) 160x4
#define INST133_X 160
#define INST133_Y 269
#define INST133_W 160
#define INST133_H 4
// [134] shape-line @ (320,268) 159x4
#define INST134_X 320
#define INST134_Y 268
#define INST134_W 159
#define INST134_H 4
// [135] shape-line @ (0,274) 160x4
#define INST135_X 0
#define INST135_Y 274
#define INST135_W 160
#define INST135_H 4
// [136] shape-line @ (160,271) 160x4
#define INST136_X 160
#define INST136_Y 271
#define INST136_W 160
#define INST136_H 4
// [137] shape-line @ (320,270) 159x4
#define INST137_X 320
#define INST137_Y 270
#define INST137_W 159
#define INST137_H 4
// [138] shape-line @ (0,278) 160x4
#define INST138_X 0
#define INST138_Y 278
#define INST138_W 160
#define INST138_H 4
// [139] shape-line @ (160,279) 160x4
#define INST139_X 160
#define INST139_Y 279
#define INST139_W 160
#define INST139_H 4
// [140] shape-line @ (320,279) 159x4
#define INST140_X 320
#define INST140_Y 279
#define INST140_W 159
#define INST140_H 4
// [141] shape-line @ (0,283) 160x4
#define INST141_X 0
#define INST141_Y 283
#define INST141_W 160
#define INST141_H 4
// [142] shape-line @ (160,283) 160x4
#define INST142_X 160
#define INST142_Y 283
#define INST142_W 160
#define INST142_H 4
// [143] shape-line @ (320,284) 159x4
#define INST143_X 320
#define INST143_Y 284
#define INST143_W 159
#define INST143_H 4
// [144] shape-line @ (0,291) 160x4
#define INST144_X 0
#define INST144_Y 291
#define INST144_W 160
#define INST144_H 4
// [145] shape-line @ (160,292) 160x4
#define INST145_X 160
#define INST145_Y 292
#define INST145_W 160
#define INST145_H 4
// [146] shape-line @ (320,290) 159x4
#define INST146_X 320
#define INST146_Y 290
#define INST146_W 159
#define INST146_H 4
// [147] shape-line @ (0,298) 160x4
#define INST147_X 0
#define INST147_Y 298
#define INST147_W 160
#define INST147_H 4
// [148] shape-line @ (160,299) 160x4
#define INST148_X 160
#define INST148_Y 299
#define INST148_W 160
#define INST148_H 4
// [149] shape-line @ (320,298) 159x4
#define INST149_X 320
#define INST149_Y 298
#define INST149_W 159
#define INST149_H 4
// [150] shape-line @ (0,303) 160x4
#define INST150_X 0
#define INST150_Y 303
#define INST150_W 160
#define INST150_H 4
// [151] shape-line @ (160,306) 160x4
#define INST151_X 160
#define INST151_Y 306
#define INST151_W 160
#define INST151_H 4
// [152] shape-line @ (320,302) 159x4
#define INST152_X 320
#define INST152_Y 302
#define INST152_W 159
#define INST152_H 4
// [153] shape-line @ (0,308) 160x4
#define INST153_X 0
#define INST153_Y 308
#define INST153_W 160
#define INST153_H 4
// [154] shape-line @ (160,309) 160x4
#define INST154_X 160
#define INST154_Y 309
#define INST154_W 160
#define INST154_H 4
// [155] shape-line @ (320,309) 159x4
#define INST155_X 320
#define INST155_Y 309
#define INST155_W 159
#define INST155_H 4
// [156] shape-line @ (0,314) 160x4
#define INST156_X 0
#define INST156_Y 314
#define INST156_W 160
#define INST156_H 4
// [157] shape-line @ (160,314) 160x4
#define INST157_X 160
#define INST157_Y 314
#define INST157_W 160
#define INST157_H 4
// [158] shape-line @ (320,314) 159x4
#define INST158_X 320
#define INST158_Y 314
#define INST158_W 159
#define INST158_H 4
// [159] shape-circle @ (6,9) 123x123
#define INST159_X 6
#define INST159_Y 9
#define INST159_W 123
#define INST159_H 123
// [160] shape-circle @ (3,5) 123x123
#define INST160_X 3
#define INST160_Y 5
#define INST160_W 123
#define INST160_H 123
// [161] shape-circle @ (3,5) 121x121
#define INST161_X 3
#define INST161_Y 5
#define INST161_W 121
#define INST161_H 121
// [162] shape-circle @ (5,7) 119x119
#define INST162_X 5
#define INST162_Y 7
#define INST162_W 119
#define INST162_H 119
// [163] shape-line @ (9,40) 4x11
#define INST163_X 9
#define INST163_Y 40
#define INST163_W 4
#define INST163_H 11
// [164] shape-line @ (13,30) 7x10
#define INST164_X 13
#define INST164_Y 30
#define INST164_W 7
#define INST164_H 10
// [165] shape-line @ (20,22) 8x8
#define INST165_X 20
#define INST165_Y 22
#define INST165_W 8
#define INST165_H 8
// [166] shape-line @ (28,15) 10x7
#define INST166_X 28
#define INST166_Y 15
#define INST166_W 10
#define INST166_H 7
// [167] shape-line @ (38,11) 11x4
#define INST167_X 38
#define INST167_Y 11
#define INST167_W 11
#define INST167_H 4
// [168] shape-line @ (115,81) 4x11
#define INST168_X 115
#define INST168_Y 81
#define INST168_W 4
#define INST168_H 11
// [169] shape-line @ (108,92) 7x10
#define INST169_X 108
#define INST169_Y 92
#define INST169_W 7
#define INST169_H 10
// [170] shape-line @ (100,102) 8x8
#define INST170_X 100
#define INST170_Y 102
#define INST170_W 8
#define INST170_H 8
// [171] shape-line @ (90,110) 10x7
#define INST171_X 90
#define INST171_Y 110
#define INST171_W 10
#define INST171_H 7
// [172] shape-line @ (79,117) 11x4
#define INST172_X 79
#define INST172_Y 117
#define INST172_W 11
#define INST172_H 4
// [173] shape-circle @ (14,16) 103x103
#define INST173_X 14
#define INST173_Y 16
#define INST173_W 103
#define INST173_H 103
// [174] shape-circle @ (12,14) 103x103
#define INST174_X 12
#define INST174_Y 14
#define INST174_W 103
#define INST174_H 103
// [175] shape-circle @ (15,17) 99x99
#define INST175_X 15
#define INST175_Y 17
#define INST175_W 99
#define INST175_H 99
// [176] shape-circle @ (17,19) 95x95
#define INST176_X 17
#define INST176_Y 19
#define INST176_W 95
#define INST176_H 95
// [177] shape-circle @ (107,89) 11x11
#define INST177_X 107
#define INST177_Y 89
#define INST177_W 11
#define INST177_H 11
// [178] shape-circle @ (108,90) 9x9
#define INST178_X 108
#define INST178_Y 90
#define INST178_W 9
#define INST178_H 9
// [179] shape-circle @ (109,91) 5x5
#define INST179_X 109
#define INST179_Y 91
#define INST179_W 5
#define INST179_H 5
// [180] shape-line @ (110,92) 4x4
#define INST180_X 110
#define INST180_Y 92
#define INST180_W 4
#define INST180_H 4
// [181] shape-circle @ (59,117) 11x11
#define INST181_X 59
#define INST181_Y 117
#define INST181_W 11
#define INST181_H 11
// [182] shape-circle @ (60,118) 9x9
#define INST182_X 60
#define INST182_Y 118
#define INST182_W 9
#define INST182_H 9
// [183] shape-circle @ (61,119) 5x5
#define INST183_X 61
#define INST183_Y 119
#define INST183_W 5
#define INST183_H 5
// [184] shape-line @ (63,119) 4x6
#define INST184_X 63
#define INST184_Y 119
#define INST184_W 4
#define INST184_H 6
// [185] shape-circle @ (11,89) 11x11
#define INST185_X 11
#define INST185_Y 89
#define INST185_W 11
#define INST185_H 11
// [186] shape-circle @ (12,90) 9x9
#define INST186_X 12
#define INST186_Y 90
#define INST186_W 9
#define INST186_H 9
// [187] shape-circle @ (13,91) 5x5
#define INST187_X 13
#define INST187_Y 91
#define INST187_W 5
#define INST187_H 5
// [188] shape-line @ (15,91) 4x6
#define INST188_X 15
#define INST188_Y 91
#define INST188_W 4
#define INST188_H 6
// [189] shape-circle @ (11,33) 11x11
#define INST189_X 11
#define INST189_Y 33
#define INST189_W 11
#define INST189_H 11
// [190] shape-circle @ (12,34) 9x9
#define INST190_X 12
#define INST190_Y 34
#define INST190_W 9
#define INST190_H 9
// [191] shape-circle @ (13,35) 5x5
#define INST191_X 13
#define INST191_Y 35
#define INST191_W 5
#define INST191_H 5
// [192] shape-line @ (13,37) 6x4
#define INST192_X 13
#define INST192_Y 37
#define INST192_W 6
#define INST192_H 4
// [193] shape-circle @ (59,5) 11x11
#define INST193_X 59
#define INST193_Y 5
#define INST193_W 11
#define INST193_H 11
// [194] shape-circle @ (60,6) 9x9
#define INST194_X 60
#define INST194_Y 6
#define INST194_W 9
#define INST194_H 9
// [195] shape-circle @ (61,7) 5x5
#define INST195_X 61
#define INST195_Y 7
#define INST195_W 5
#define INST195_H 5
// [196] shape-line @ (63,7) 4x6
#define INST196_X 63
#define INST196_Y 7
#define INST196_W 4
#define INST196_H 6
// [197] shape-circle @ (107,33) 11x11
#define INST197_X 107
#define INST197_Y 33
#define INST197_W 11
#define INST197_H 11
// [198] shape-circle @ (108,34) 9x9
#define INST198_X 108
#define INST198_Y 34
#define INST198_W 9
#define INST198_H 9
// [199] shape-circle @ (109,35) 5x5
#define INST199_X 109
#define INST199_Y 35
#define INST199_W 5
#define INST199_H 5
// [200] shape-line @ (109,37) 6x4
#define INST200_X 109
#define INST200_Y 37
#define INST200_W 6
#define INST200_H 4
// [201] shape-line @ (90,28) 9x8
#define INST201_X 90
#define INST201_Y 28
#define INST201_W 9
#define INST201_H 8
// [202] shape-line @ (89,29) 9x7
#define INST202_X 89
#define INST202_Y 29
#define INST202_W 9
#define INST202_H 7
// [203] shape-line @ (99,36) 6x10
#define INST203_X 99
#define INST203_Y 36
#define INST203_W 6
#define INST203_H 10
// [204] shape-line @ (98,36) 6x10
#define INST204_X 98
#define INST204_Y 36
#define INST204_W 6
#define INST204_H 10
// [205] shape-line @ (105,46) 4x11
#define INST205_X 105
#define INST205_Y 46
#define INST205_W 4
#define INST205_H 11
// [206] shape-line @ (104,46) 4x12
#define INST206_X 104
#define INST206_Y 46
#define INST206_W 4
#define INST206_H 12
// [207] shape-line @ (109,57) 4x13
#define INST207_X 109
#define INST207_Y 57
#define INST207_W 4
#define INST207_H 13
// [208] shape-line @ (108,58) 4x12
#define INST208_X 108
#define INST208_Y 58
#define INST208_W 4
#define INST208_H 12
// [209] shape-line @ (108,70) 4x10
#define INST209_X 108
#define INST209_Y 70
#define INST209_W 4
#define INST209_H 10
// [210] shape-line @ (107,70) 4x10
#define INST210_X 107
#define INST210_Y 70
#define INST210_W 4
#define INST210_H 10
// [211] shape-line @ (103,80) 5x10
#define INST211_X 103
#define INST211_Y 80
#define INST211_W 5
#define INST211_H 10
// [212] shape-line @ (102,80) 5x10
#define INST212_X 102
#define INST212_Y 80
#define INST212_W 5
#define INST212_H 10
// [213] shape-line @ (97,90) 6x9
#define INST213_X 97
#define INST213_Y 90
#define INST213_W 6
#define INST213_H 9
// [214] shape-line @ (96,90) 6x8
#define INST214_X 96
#define INST214_Y 90
#define INST214_W 6
#define INST214_H 8
// [215] static-text @ (17,98) 94x10
#define INST215_X 17
#define INST215_Y 98
#define INST215_W 94
#define INST215_H 10
// [216] dial @ (15,17) 98x98
#define INST216_X 15
#define INST216_Y 17
#define INST216_W 98
#define INST216_H 98
// [217] dial @ (17,20) 98x98
#define INST217_X 17
#define INST217_Y 20
#define INST217_W 98
#define INST217_H 98
// [218] dial @ (16,17) 98x98
#define INST218_X 16
#define INST218_Y 17
#define INST218_W 98
#define INST218_H 98
// [219] dial @ (15,17) 98x98
#define INST219_X 15
#define INST219_Y 17
#define INST219_W 98
#define INST219_H 98
// [220] shape-circle @ (62,64) 4x4
#define INST220_X 62
#define INST220_Y 64
#define INST220_W 4
#define INST220_H 4
// [221] shape-line @ (19,42) 4x8
#define INST221_X 19
#define INST221_Y 42
#define INST221_W 4
#define INST221_H 8
// [222] shape-line @ (22,35) 5x7
#define INST222_X 22
#define INST222_Y 35
#define INST222_W 5
#define INST222_H 7
// [223] shape-line @ (27,29) 6x6
#define INST223_X 27
#define INST223_Y 29
#define INST223_W 6
#define INST223_H 6
// [224] shape-line @ (33,24) 7x5
#define INST224_X 33
#define INST224_Y 24
#define INST224_W 7
#define INST224_H 5
// [225] shape-line @ (40,21) 8x4
#define INST225_X 40
#define INST225_Y 21
#define INST225_W 8
#define INST225_H 4
// [226] shape-line @ (106,82) 4x8
#define INST226_X 106
#define INST226_Y 82
#define INST226_W 4
#define INST226_H 8
// [227] shape-line @ (101,90) 5x6
#define INST227_X 101
#define INST227_Y 90
#define INST227_W 5
#define INST227_H 6
// [228] shape-line @ (96,96) 5x6
#define INST228_X 96
#define INST228_Y 96
#define INST228_W 5
#define INST228_H 6
// [229] shape-circle @ (358,9) 123x123
#define INST229_X 358
#define INST229_Y 9
#define INST229_W 123
#define INST229_H 123
// [230] shape-circle @ (355,5) 123x123
#define INST230_X 355
#define INST230_Y 5
#define INST230_W 123
#define INST230_H 123
// [231] shape-circle @ (355,5) 121x121
#define INST231_X 355
#define INST231_Y 5
#define INST231_W 121
#define INST231_H 121
// [232] shape-circle @ (357,7) 119x119
#define INST232_X 357
#define INST232_Y 7
#define INST232_W 119
#define INST232_H 119
// [233] shape-line @ (361,40) 4x11
#define INST233_X 361
#define INST233_Y 40
#define INST233_W 4
#define INST233_H 11
// [234] shape-line @ (365,30) 7x10
#define INST234_X 365
#define INST234_Y 30
#define INST234_W 7
#define INST234_H 10
// [235] shape-line @ (372,22) 8x8
#define INST235_X 372
#define INST235_Y 22
#define INST235_W 8
#define INST235_H 8
// [236] shape-line @ (380,15) 10x7
#define INST236_X 380
#define INST236_Y 15
#define INST236_W 10
#define INST236_H 7
// [237] shape-line @ (390,11) 11x4
#define INST237_X 390
#define INST237_Y 11
#define INST237_W 11
#define INST237_H 4
// [238] shape-line @ (467,81) 4x11
#define INST238_X 467
#define INST238_Y 81
#define INST238_W 4
#define INST238_H 11
// [239] shape-line @ (460,92) 7x10
#define INST239_X 460
#define INST239_Y 92
#define INST239_W 7
#define INST239_H 10
// [240] shape-line @ (452,102) 8x8
#define INST240_X 452
#define INST240_Y 102
#define INST240_W 8
#define INST240_H 8
// [241] shape-line @ (442,110) 10x7
#define INST241_X 442
#define INST241_Y 110
#define INST241_W 10
#define INST241_H 7
// [242] shape-line @ (431,117) 11x4
#define INST242_X 431
#define INST242_Y 117
#define INST242_W 11
#define INST242_H 4
// [243] shape-circle @ (366,16) 103x103
#define INST243_X 366
#define INST243_Y 16
#define INST243_W 103
#define INST243_H 103
// [244] shape-circle @ (364,14) 103x103
#define INST244_X 364
#define INST244_Y 14
#define INST244_W 103
#define INST244_H 103
// [245] shape-circle @ (367,17) 99x99
#define INST245_X 367
#define INST245_Y 17
#define INST245_W 99
#define INST245_H 99
// [246] shape-circle @ (369,19) 95x95
#define INST246_X 369
#define INST246_Y 19
#define INST246_W 95
#define INST246_H 95
// [247] shape-circle @ (459,89) 11x11
#define INST247_X 459
#define INST247_Y 89
#define INST247_W 11
#define INST247_H 11
// [248] shape-circle @ (460,90) 9x9
#define INST248_X 460
#define INST248_Y 90
#define INST248_W 9
#define INST248_H 9
// [249] shape-circle @ (461,91) 5x5
#define INST249_X 461
#define INST249_Y 91
#define INST249_W 5
#define INST249_H 5
// [250] shape-line @ (462,92) 4x4
#define INST250_X 462
#define INST250_Y 92
#define INST250_W 4
#define INST250_H 4
// [251] shape-circle @ (411,117) 11x11
#define INST251_X 411
#define INST251_Y 117
#define INST251_W 11
#define INST251_H 11
// [252] shape-circle @ (412,118) 9x9
#define INST252_X 412
#define INST252_Y 118
#define INST252_W 9
#define INST252_H 9
// [253] shape-circle @ (413,119) 5x5
#define INST253_X 413
#define INST253_Y 119
#define INST253_W 5
#define INST253_H 5
// [254] shape-line @ (413,120) 6x4
#define INST254_X 413
#define INST254_Y 120
#define INST254_W 6
#define INST254_H 4
// [255] shape-circle @ (363,89) 11x11
#define INST255_X 363
#define INST255_Y 89
#define INST255_W 11
#define INST255_H 11
// [256] shape-circle @ (364,90) 9x9
#define INST256_X 364
#define INST256_Y 90
#define INST256_W 9
#define INST256_H 9
// [257] shape-circle @ (365,91) 5x5
#define INST257_X 365
#define INST257_Y 91
#define INST257_W 5
#define INST257_H 5
// [258] shape-line @ (367,91) 4x6
#define INST258_X 367
#define INST258_Y 91
#define INST258_W 4
#define INST258_H 6
// [259] shape-circle @ (363,33) 11x11
#define INST259_X 363
#define INST259_Y 33
#define INST259_W 11
#define INST259_H 11
// [260] shape-circle @ (364,34) 9x9
#define INST260_X 364
#define INST260_Y 34
#define INST260_W 9
#define INST260_H 9
// [261] shape-circle @ (365,35) 5x5
#define INST261_X 365
#define INST261_Y 35
#define INST261_W 5
#define INST261_H 5
// [262] shape-line @ (367,35) 4x6
#define INST262_X 367
#define INST262_Y 35
#define INST262_W 4
#define INST262_H 6
// [263] shape-circle @ (411,5) 11x11
#define INST263_X 411
#define INST263_Y 5
#define INST263_W 11
#define INST263_H 11
// [264] shape-circle @ (412,6) 9x9
#define INST264_X 412
#define INST264_Y 6
#define INST264_W 9
#define INST264_H 9
// [265] shape-circle @ (413,7) 5x5
#define INST265_X 413
#define INST265_Y 7
#define INST265_W 5
#define INST265_H 5
// [266] shape-line @ (413,9) 6x4
#define INST266_X 413
#define INST266_Y 9
#define INST266_W 6
#define INST266_H 4
// [267] shape-circle @ (459,33) 11x11
#define INST267_X 459
#define INST267_Y 33
#define INST267_W 11
#define INST267_H 11
// [268] shape-circle @ (460,34) 9x9
#define INST268_X 460
#define INST268_Y 34
#define INST268_W 9
#define INST268_H 9
// [269] shape-circle @ (461,35) 5x5
#define INST269_X 461
#define INST269_Y 35
#define INST269_W 5
#define INST269_H 5
// [270] shape-line @ (461,38) 6x4
#define INST270_X 461
#define INST270_Y 38
#define INST270_W 6
#define INST270_H 4
// [271] altimeter-dial @ (367,17) 98x98
#define INST271_X 367
#define INST271_Y 17
#define INST271_W 98
#define INST271_H 98
// [272] static-text @ (396,76) 40x10
#define INST272_X 396
#define INST272_Y 76
#define INST272_W 40
#define INST272_H 10
// [273] shape-line @ (371,42) 4x8
#define INST273_X 371
#define INST273_Y 42
#define INST273_W 4
#define INST273_H 8
// [274] shape-line @ (374,35) 5x7
#define INST274_X 374
#define INST274_Y 35
#define INST274_W 5
#define INST274_H 7
// [275] shape-line @ (379,29) 6x6
#define INST275_X 379
#define INST275_Y 29
#define INST275_W 6
#define INST275_H 6
// [276] shape-line @ (385,24) 7x5
#define INST276_X 385
#define INST276_Y 24
#define INST276_W 7
#define INST276_H 5
// [277] shape-line @ (392,21) 8x4
#define INST277_X 392
#define INST277_Y 21
#define INST277_W 8
#define INST277_H 4
// [278] shape-line @ (458,82) 4x8
#define INST278_X 458
#define INST278_Y 82
#define INST278_W 4
#define INST278_H 8
// [279] shape-line @ (453,90) 5x6
#define INST279_X 453
#define INST279_Y 90
#define INST279_W 5
#define INST279_H 6
// [280] shape-line @ (448,96) 5x6
#define INST280_X 448
#define INST280_Y 96
#define INST280_W 5
#define INST280_H 6
// [281] shape-circle @ (6,139) 123x123
#define INST281_X 6
#define INST281_Y 139
#define INST281_W 123
#define INST281_H 123
// [282] shape-circle @ (3,135) 123x123
#define INST282_X 3
#define INST282_Y 135
#define INST282_W 123
#define INST282_H 123
// [283] shape-circle @ (3,135) 121x121
#define INST283_X 3
#define INST283_Y 135
#define INST283_W 121
#define INST283_H 121
// [284] shape-circle @ (5,137) 119x119
#define INST284_X 5
#define INST284_Y 137
#define INST284_W 119
#define INST284_H 119
// [285] shape-line @ (9,170) 4x11
#define INST285_X 9
#define INST285_Y 170
#define INST285_W 4
#define INST285_H 11
// [286] shape-line @ (13,160) 7x10
#define INST286_X 13
#define INST286_Y 160
#define INST286_W 7
#define INST286_H 10
// [287] shape-line @ (20,152) 8x8
#define INST287_X 20
#define INST287_Y 152
#define INST287_W 8
#define INST287_H 8
// [288] shape-line @ (28,145) 10x7
#define INST288_X 28
#define INST288_Y 145
#define INST288_W 10
#define INST288_H 7
// [289] shape-line @ (38,141) 11x4
#define INST289_X 38
#define INST289_Y 141
#define INST289_W 11
#define INST289_H 4
// [290] shape-line @ (115,211) 4x11
#define INST290_X 115
#define INST290_Y 211
#define INST290_W 4
#define INST290_H 11
// [291] shape-line @ (108,222) 7x10
#define INST291_X 108
#define INST291_Y 222
#define INST291_W 7
#define INST291_H 10
// [292] shape-line @ (100,232) 8x8
#define INST292_X 100
#define INST292_Y 232
#define INST292_W 8
#define INST292_H 8
// [293] shape-line @ (90,240) 10x7
#define INST293_X 90
#define INST293_Y 240
#define INST293_W 10
#define INST293_H 7
// [294] shape-line @ (79,247) 11x4
#define INST294_X 79
#define INST294_Y 247
#define INST294_W 11
#define INST294_H 4
// [295] shape-circle @ (14,146) 103x103
#define INST295_X 14
#define INST295_Y 146
#define INST295_W 103
#define INST295_H 103
// [296] shape-circle @ (12,144) 103x103
#define INST296_X 12
#define INST296_Y 144
#define INST296_W 103
#define INST296_H 103
// [297] shape-circle @ (15,147) 99x99
#define INST297_X 15
#define INST297_Y 147
#define INST297_W 99
#define INST297_H 99
// [298] shape-circle @ (17,149) 95x95
#define INST298_X 17
#define INST298_Y 149
#define INST298_W 95
#define INST298_H 95
// [299] shape-circle @ (107,219) 11x11
#define INST299_X 107
#define INST299_Y 219
#define INST299_W 11
#define INST299_H 11
// [300] shape-circle @ (108,220) 9x9
#define INST300_X 108
#define INST300_Y 220
#define INST300_W 9
#define INST300_H 9
// [301] shape-circle @ (109,221) 5x5
#define INST301_X 109
#define INST301_Y 221
#define INST301_W 5
#define INST301_H 5
// [302] shape-line @ (111,221) 4x6
#define INST302_X 111
#define INST302_Y 221
#define INST302_W 4
#define INST302_H 6
// [303] shape-circle @ (59,247) 11x11
#define INST303_X 59
#define INST303_Y 247
#define INST303_W 11
#define INST303_H 11
// [304] shape-circle @ (60,248) 9x9
#define INST304_X 60
#define INST304_Y 248
#define INST304_W 9
#define INST304_H 9
// [305] shape-circle @ (61,249) 5x5
#define INST305_X 61
#define INST305_Y 249
#define INST305_W 5
#define INST305_H 5
// [306] shape-line @ (62,250) 4x4
#define INST306_X 62
#define INST306_Y 250
#define INST306_W 4
#define INST306_H 4
// [307] shape-circle @ (11,219) 11x11
#define INST307_X 11
#define INST307_Y 219
#define INST307_W 11
#define INST307_H 11
// [308] shape-circle @ (12,220) 9x9
#define INST308_X 12
#define INST308_Y 220
#define INST308_W 9
#define INST308_H 9
// [309] shape-circle @ (13,221) 5x5
#define INST309_X 13
#define INST309_Y 221
#define INST309_W 5
#define INST309_H 5
// [310] shape-line @ (15,221) 4x6
#define INST310_X 15
#define INST310_Y 221
#define INST310_W 4
#define INST310_H 6
// [311] shape-circle @ (11,163) 11x11
#define INST311_X 11
#define INST311_Y 163
#define INST311_W 11
#define INST311_H 11
// [312] shape-circle @ (12,164) 9x9
#define INST312_X 12
#define INST312_Y 164
#define INST312_W 9
#define INST312_H 9
// [313] shape-circle @ (13,165) 5x5
#define INST313_X 13
#define INST313_Y 165
#define INST313_W 5
#define INST313_H 5
// [314] shape-line @ (15,165) 4x6
#define INST314_X 15
#define INST314_Y 165
#define INST314_W 4
#define INST314_H 6
// [315] shape-circle @ (59,135) 11x11
#define INST315_X 59
#define INST315_Y 135
#define INST315_W 11
#define INST315_H 11
// [316] shape-circle @ (60,136) 9x9
#define INST316_X 60
#define INST316_Y 136
#define INST316_W 9
#define INST316_H 9
// [317] shape-circle @ (61,137) 5x5
#define INST317_X 61
#define INST317_Y 137
#define INST317_W 5
#define INST317_H 5
// [318] shape-line @ (64,137) 4x6
#define INST318_X 64
#define INST318_Y 137
#define INST318_W 4
#define INST318_H 6
// [319] shape-circle @ (107,163) 11x11
#define INST319_X 107
#define INST319_Y 163
#define INST319_W 11
#define INST319_H 11
// [320] shape-circle @ (108,164) 9x9
#define INST320_X 108
#define INST320_Y 164
#define INST320_W 9
#define INST320_H 9
// [321] shape-circle @ (109,165) 5x5
#define INST321_X 109
#define INST321_Y 165
#define INST321_W 5
#define INST321_H 5
// [322] shape-line @ (112,165) 4x6
#define INST322_X 112
#define INST322_Y 165
#define INST322_W 4
#define INST322_H 6
// [323] shape-line @ (108,200) 4x10
#define INST323_X 108
#define INST323_Y 200
#define INST323_W 4
#define INST323_H 10
// [324] shape-line @ (107,200) 4x10
#define INST324_X 107
#define INST324_Y 200
#define INST324_W 4
#define INST324_H 10
// [325] shape-line @ (103,210) 5x10
#define INST325_X 103
#define INST325_Y 210
#define INST325_W 5
#define INST325_H 10
// [326] shape-line @ (102,210) 5x10
#define INST326_X 102
#define INST326_Y 210
#define INST326_W 5
#define INST326_H 10
// [327] shape-line @ (97,220) 6x9
#define INST327_X 97
#define INST327_Y 220
#define INST327_W 6
#define INST327_H 9
// [328] shape-line @ (96,220) 6x8
#define INST328_X 96
#define INST328_Y 220
#define INST328_W 6
#define INST328_H 8
// [329] static-text @ (17,228) 94x10
#define INST329_X 17
#define INST329_Y 228
#define INST329_W 94
#define INST329_H 10
// [330] dial @ (15,147) 98x98
#define INST330_X 15
#define INST330_Y 147
#define INST330_W 98
#define INST330_H 98
// [331] dial @ (17,150) 98x98
#define INST331_X 17
#define INST331_Y 150
#define INST331_W 98
#define INST331_H 98
// [332] dial @ (16,147) 98x98
#define INST332_X 16
#define INST332_Y 147
#define INST332_W 98
#define INST332_H 98
// [333] dial @ (15,147) 98x98
#define INST333_X 15
#define INST333_Y 147
#define INST333_W 98
#define INST333_H 98
// [334] shape-circle @ (62,194) 4x4
#define INST334_X 62
#define INST334_Y 194
#define INST334_W 4
#define INST334_H 4
// [335] shape-line @ (19,172) 4x8
#define INST335_X 19
#define INST335_Y 172
#define INST335_W 4
#define INST335_H 8
// [336] shape-line @ (22,165) 5x7
#define INST336_X 22
#define INST336_Y 165
#define INST336_W 5
#define INST336_H 7
// [337] shape-line @ (27,159) 6x6
#define INST337_X 27
#define INST337_Y 159
#define INST337_W 6
#define INST337_H 6
// [338] shape-line @ (33,154) 7x5
#define INST338_X 33
#define INST338_Y 154
#define INST338_W 7
#define INST338_H 5
// [339] shape-line @ (40,151) 8x4
#define INST339_X 40
#define INST339_Y 151
#define INST339_W 8
#define INST339_H 4
// [340] shape-line @ (106,212) 4x8
#define INST340_X 106
#define INST340_Y 212
#define INST340_W 4
#define INST340_H 8
// [341] shape-line @ (101,220) 5x6
#define INST341_X 101
#define INST341_Y 220
#define INST341_W 5
#define INST341_H 6
// [342] shape-line @ (96,226) 5x6
#define INST342_X 96
#define INST342_Y 226
#define INST342_W 5
#define INST342_H 6
// [343] shape-circle @ (358,139) 123x123
#define INST343_X 358
#define INST343_Y 139
#define INST343_W 123
#define INST343_H 123
// [344] shape-circle @ (355,135) 123x123
#define INST344_X 355
#define INST344_Y 135
#define INST344_W 123
#define INST344_H 123
// [345] shape-circle @ (355,135) 121x121
#define INST345_X 355
#define INST345_Y 135
#define INST345_W 121
#define INST345_H 121
// [346] shape-circle @ (357,137) 119x119
#define INST346_X 357
#define INST346_Y 137
#define INST346_W 119
#define INST346_H 119
// [347] shape-line @ (361,170) 4x11
#define INST347_X 361
#define INST347_Y 170
#define INST347_W 4
#define INST347_H 11
// [348] shape-line @ (365,160) 7x10
#define INST348_X 365
#define INST348_Y 160
#define INST348_W 7
#define INST348_H 10
// [349] shape-line @ (372,152) 8x8
#define INST349_X 372
#define INST349_Y 152
#define INST349_W 8
#define INST349_H 8
// [350] shape-line @ (380,145) 10x7
#define INST350_X 380
#define INST350_Y 145
#define INST350_W 10
#define INST350_H 7
// [351] shape-line @ (390,141) 11x4
#define INST351_X 390
#define INST351_Y 141
#define INST351_W 11
#define INST351_H 4
// [352] shape-line @ (467,211) 4x11
#define INST352_X 467
#define INST352_Y 211
#define INST352_W 4
#define INST352_H 11
// [353] shape-line @ (460,222) 7x10
#define INST353_X 460
#define INST353_Y 222
#define INST353_W 7
#define INST353_H 10
// [354] shape-line @ (452,232) 8x8
#define INST354_X 452
#define INST354_Y 232
#define INST354_W 8
#define INST354_H 8
// [355] shape-line @ (442,240) 10x7
#define INST355_X 442
#define INST355_Y 240
#define INST355_W 10
#define INST355_H 7
// [356] shape-line @ (431,247) 11x4
#define INST356_X 431
#define INST356_Y 247
#define INST356_W 11
#define INST356_H 4
// [357] shape-circle @ (366,146) 103x103
#define INST357_X 366
#define INST357_Y 146
#define INST357_W 103
#define INST357_H 103
// [358] shape-circle @ (364,144) 103x103
#define INST358_X 364
#define INST358_Y 144
#define INST358_W 103
#define INST358_H 103
// [359] shape-circle @ (367,147) 99x99
#define INST359_X 367
#define INST359_Y 147
#define INST359_W 99
#define INST359_H 99
// [360] shape-circle @ (369,149) 95x95
#define INST360_X 369
#define INST360_Y 149
#define INST360_W 95
#define INST360_H 95
// [361] shape-circle @ (459,219) 11x11
#define INST361_X 459
#define INST361_Y 219
#define INST361_W 11
#define INST361_H 11
// [362] shape-circle @ (460,220) 9x9
#define INST362_X 460
#define INST362_Y 220
#define INST362_W 9
#define INST362_H 9
// [363] shape-circle @ (461,221) 5x5
#define INST363_X 461
#define INST363_Y 221
#define INST363_W 5
#define INST363_H 5
// [364] shape-line @ (462,221) 4x6
#define INST364_X 462
#define INST364_Y 221
#define INST364_W 4
#define INST364_H 6
// [365] shape-circle @ (411,247) 11x11
#define INST365_X 411
#define INST365_Y 247
#define INST365_W 11
#define INST365_H 11
// [366] shape-circle @ (412,248) 9x9
#define INST366_X 412
#define INST366_Y 248
#define INST366_W 9
#define INST366_H 9
// [367] shape-circle @ (413,249) 5x5
#define INST367_X 413
#define INST367_Y 249
#define INST367_W 5
#define INST367_H 5
// [368] shape-line @ (416,249) 4x6
#define INST368_X 416
#define INST368_Y 249
#define INST368_W 4
#define INST368_H 6
// [369] shape-circle @ (363,219) 11x11
#define INST369_X 363
#define INST369_Y 219
#define INST369_W 11
#define INST369_H 11
// [370] shape-circle @ (364,220) 9x9
#define INST370_X 364
#define INST370_Y 220
#define INST370_W 9
#define INST370_H 9
// [371] shape-circle @ (365,221) 5x5
#define INST371_X 365
#define INST371_Y 221
#define INST371_W 5
#define INST371_H 5
// [372] shape-line @ (365,223) 6x4
#define INST372_X 365
#define INST372_Y 223
#define INST372_W 6
#define INST372_H 4
// [373] shape-circle @ (363,163) 11x11
#define INST373_X 363
#define INST373_Y 163
#define INST373_W 11
#define INST373_H 11
// [374] shape-circle @ (364,164) 9x9
#define INST374_X 364
#define INST374_Y 164
#define INST374_W 9
#define INST374_H 9
// [375] shape-circle @ (365,165) 5x5
#define INST375_X 365
#define INST375_Y 165
#define INST375_W 5
#define INST375_H 5
// [376] shape-line @ (365,167) 6x4
#define INST376_X 365
#define INST376_Y 167
#define INST376_W 6
#define INST376_H 4
// [377] shape-circle @ (411,135) 11x11
#define INST377_X 411
#define INST377_Y 135
#define INST377_W 11
#define INST377_H 11
// [378] shape-circle @ (412,136) 9x9
#define INST378_X 412
#define INST378_Y 136
#define INST378_W 9
#define INST378_H 9
// [379] shape-circle @ (413,137) 5x5
#define INST379_X 413
#define INST379_Y 137
#define INST379_W 5
#define INST379_H 5
// [380] shape-line @ (413,139) 6x4
#define INST380_X 413
#define INST380_Y 139
#define INST380_W 6
#define INST380_H 4
// [381] shape-circle @ (459,163) 11x11
#define INST381_X 459
#define INST381_Y 163
#define INST381_W 11
#define INST381_H 11
// [382] shape-circle @ (460,164) 9x9
#define INST382_X 460
#define INST382_Y 164
#define INST382_W 9
#define INST382_H 9
// [383] shape-circle @ (461,165) 5x5
#define INST383_X 461
#define INST383_Y 165
#define INST383_W 5
#define INST383_H 5
// [384] shape-line @ (462,166) 4x4
#define INST384_X 462
#define INST384_Y 166
#define INST384_W 4
#define INST384_H 4
// [385] static-text @ (369,228) 94x10
#define INST385_X 369
#define INST385_Y 228
#define INST385_W 94
#define INST385_H 10
// [386] dial @ (367,147) 98x98
#define INST386_X 367
#define INST386_Y 147
#define INST386_W 98
#define INST386_H 98
// [387] dial @ (369,150) 98x98
#define INST387_X 369
#define INST387_Y 150
#define INST387_W 98
#define INST387_H 98
// [388] dial @ (368,147) 98x98
#define INST388_X 368
#define INST388_Y 147
#define INST388_W 98
#define INST388_H 98
// [389] dial @ (367,147) 98x98
#define INST389_X 367
#define INST389_Y 147
#define INST389_W 98
#define INST389_H 98
// [390] shape-circle @ (414,194) 4x4
#define INST390_X 414
#define INST390_Y 194
#define INST390_W 4
#define INST390_H 4
// [391] shape-line @ (371,172) 4x8
#define INST391_X 371
#define INST391_Y 172
#define INST391_W 4
#define INST391_H 8
// [392] shape-line @ (374,165) 5x7
#define INST392_X 374
#define INST392_Y 165
#define INST392_W 5
#define INST392_H 7
// [393] shape-line @ (379,159) 6x6
#define INST393_X 379
#define INST393_Y 159
#define INST393_W 6
#define INST393_H 6
// [394] shape-line @ (385,154) 7x5
#define INST394_X 385
#define INST394_Y 154
#define INST394_W 7
#define INST394_H 5
// [395] shape-line @ (392,151) 8x4
#define INST395_X 392
#define INST395_Y 151
#define INST395_W 8
#define INST395_H 4
// [396] shape-line @ (458,212) 4x8
#define INST396_X 458
#define INST396_Y 212
#define INST396_W 4
#define INST396_H 8
// [397] shape-line @ (453,220) 5x6
#define INST397_X 453
#define INST397_Y 220
#define INST397_W 5
#define INST397_H 6
// [398] shape-line @ (448,226) 5x6
#define INST398_X 448
#define INST398_Y 226
#define INST398_W 5
#define INST398_H 6
// [399] shape-circle @ (136,7) 215x215
#define INST399_X 136
#define INST399_Y 7
#define INST399_W 215
#define INST399_H 215
// [400] shape-circle @ (133,3) 215x215
#define INST400_X 133
#define INST400_Y 3
#define INST400_W 215
#define INST400_H 215
// [401] shape-circle @ (133,3) 213x213
#define INST401_X 133
#define INST401_Y 3
#define INST401_W 213
#define INST401_H 213
// [402] shape-circle @ (135,5) 211x211
#define INST402_X 135
#define INST402_Y 5
#define INST402_W 211
#define INST402_H 211
// [403] shape-line @ (141,63) 7x20
#define INST403_X 141
#define INST403_Y 63
#define INST403_W 7
#define INST403_H 20
// [404] shape-line @ (148,45) 12x18
#define INST404_X 148
#define INST404_Y 45
#define INST404_W 12
#define INST404_H 18
// [405] shape-line @ (160,30) 15x15
#define INST405_X 160
#define INST405_Y 30
#define INST405_W 15
#define INST405_H 15
// [406] shape-line @ (175,18) 18x12
#define INST406_X 175
#define INST406_Y 18
#define INST406_W 18
#define INST406_H 12
// [407] shape-line @ (193,11) 20x7
#define INST407_X 193
#define INST407_Y 11
#define INST407_W 20
#define INST407_H 7
// [408] shape-line @ (332,137) 7x20
#define INST408_X 332
#define INST408_Y 137
#define INST408_W 7
#define INST408_H 20
// [409] shape-line @ (320,157) 12x18
#define INST409_X 320
#define INST409_Y 157
#define INST409_W 12
#define INST409_H 18
// [410] shape-line @ (305,175) 15x15
#define INST410_X 305
#define INST410_Y 175
#define INST410_W 15
#define INST410_H 15
// [411] shape-line @ (287,190) 18x12
#define INST411_X 287
#define INST411_Y 190
#define INST411_W 18
#define INST411_H 12
// [412] shape-line @ (267,202) 20x7
#define INST412_X 267
#define INST412_Y 202
#define INST412_W 20
#define INST412_H 7
// [413] shape-circle @ (151,21) 181x181
#define INST413_X 151
#define INST413_Y 21
#define INST413_W 181
#define INST413_H 181
// [414] shape-circle @ (149,19) 181x181
#define INST414_X 149
#define INST414_Y 19
#define INST414_W 181
#define INST414_H 181
// [415] shape-circle @ (152,22) 177x177
#define INST415_X 152
#define INST415_Y 22
#define INST415_W 177
#define INST415_H 177
// [416] shape-circle @ (154,24) 173x173
#define INST416_X 154
#define INST416_Y 24
#define INST416_W 173
#define INST416_H 173
// [417] shape-circle @ (325,142) 13x13
#define INST417_X 325
#define INST417_Y 142
#define INST417_W 13
#define INST417_H 13
// [418] shape-circle @ (326,143) 11x11
#define INST418_X 326
#define INST418_Y 143
#define INST418_W 11
#define INST418_H 11
// [419] shape-circle @ (327,144) 7x7
#define INST419_X 327
#define INST419_Y 144
#define INST419_W 7
#define INST419_H 7
// [420] shape-line @ (327,146) 8x4
#define INST420_X 327
#define INST420_Y 146
#define INST420_W 8
#define INST420_H 4
// [421] shape-circle @ (272,195) 13x13
#define INST421_X 272
#define INST421_Y 195
#define INST421_W 13
#define INST421_H 13
// [422] shape-circle @ (273,196) 11x11
#define INST422_X 273
#define INST422_Y 196
#define INST422_W 11
#define INST422_H 11
// [423] shape-circle @ (274,197) 7x7
#define INST423_X 274
#define INST423_Y 197
#define INST423_W 7
#define INST423_H 7
// [424] shape-line @ (275,198) 6x6
#define INST424_X 275
#define INST424_Y 198
#define INST424_W 6
#define INST424_H 6
// [425] shape-circle @ (196,195) 13x13
#define INST425_X 196
#define INST425_Y 195
#define INST425_W 13
#define INST425_H 13
// [426] shape-circle @ (197,196) 11x11
#define INST426_X 197
#define INST426_Y 196
#define INST426_W 11
#define INST426_H 11
// [427] shape-circle @ (198,197) 7x7
#define INST427_X 198
#define INST427_Y 197
#define INST427_W 7
#define INST427_H 7
// [428] shape-line @ (201,197) 4x8
#define INST428_X 201
#define INST428_Y 197
#define INST428_W 4
#define INST428_H 8
// [429] shape-circle @ (143,142) 13x13
#define INST429_X 143
#define INST429_Y 142
#define INST429_W 13
#define INST429_H 13
// [430] shape-circle @ (144,143) 11x11
#define INST430_X 144
#define INST430_Y 143
#define INST430_W 11
#define INST430_H 11
// [431] shape-circle @ (145,144) 7x7
#define INST431_X 145
#define INST431_Y 144
#define INST431_W 7
#define INST431_H 7
// [432] shape-line @ (146,146) 6x4
#define INST432_X 146
#define INST432_Y 146
#define INST432_W 6
#define INST432_H 4
// [433] shape-circle @ (143,66) 13x13
#define INST433_X 143
#define INST433_Y 66
#define INST433_W 13
#define INST433_H 13
// [434] shape-circle @ (144,67) 11x11
#define INST434_X 144
#define INST434_Y 67
#define INST434_W 11
#define INST434_H 11
// [435] shape-circle @ (145,68) 7x7
#define INST435_X 145
#define INST435_Y 68
#define INST435_W 7
#define INST435_H 7
// [436] shape-line @ (147,69) 4x6
#define INST436_X 147
#define INST436_Y 69
#define INST436_W 4
#define INST436_H 6
// [437] shape-circle @ (196,13) 13x13
#define INST437_X 196
#define INST437_Y 13
#define INST437_W 13
#define INST437_H 13
// [438] shape-circle @ (197,14) 11x11
#define INST438_X 197
#define INST438_Y 14
#define INST438_W 11
#define INST438_H 11
// [439] shape-circle @ (198,15) 7x7
#define INST439_X 198
#define INST439_Y 15
#define INST439_W 7
#define INST439_H 7
// [440] shape-line @ (199,17) 6x4
#define INST440_X 199
#define INST440_Y 17
#define INST440_W 6
#define INST440_H 4
// [441] shape-circle @ (272,13) 13x13
#define INST441_X 272
#define INST441_Y 13
#define INST441_W 13
#define INST441_H 13
// [442] shape-circle @ (273,14) 11x11
#define INST442_X 273
#define INST442_Y 14
#define INST442_W 11
#define INST442_H 11
// [443] shape-circle @ (274,15) 7x7
#define INST443_X 274
#define INST443_Y 15
#define INST443_W 7
#define INST443_H 7
// [444] shape-line @ (277,15) 4x8
#define INST444_X 277
#define INST444_Y 15
#define INST444_W 4
#define INST444_H 8
// [445] shape-circle @ (325,66) 13x13
#define INST445_X 325
#define INST445_Y 66
#define INST445_W 13
#define INST445_H 13
// [446] shape-circle @ (326,67) 11x11
#define INST446_X 326
#define INST446_Y 67
#define INST446_W 11
#define INST446_H 11
// [447] shape-circle @ (327,68) 7x7
#define INST447_X 327
#define INST447_Y 68
#define INST447_W 7
#define INST447_H 7
// [448] shape-line @ (330,68) 4x8
#define INST448_X 330
#define INST448_Y 68
#define INST448_W 4
#define INST448_H 8
// [449] attitude-sphere @ (152,22) 176x176
#define INST449_X 152
#define INST449_Y 22
#define INST449_W 176
#define INST449_H 176
// [450] shape-line @ (158,66) 7x14
#define INST450_X 158
#define INST450_Y 66
#define INST450_W 7
#define INST450_H 14
// [451] shape-line @ (165,54) 8x12
#define INST451_X 165
#define INST451_Y 54
#define INST451_W 8
#define INST451_H 12
// [452] shape-line @ (173,43) 11x11
#define INST452_X 173
#define INST452_Y 43
#define INST452_W 11
#define INST452_H 11
// [453] shape-line @ (184,35) 12x8
#define INST453_X 184
#define INST453_Y 35
#define INST453_W 12
#define INST453_H 8
// [454] shape-line @ (196,28) 14x7
#define INST454_X 196
#define INST454_Y 28
#define INST454_W 14
#define INST454_H 7
// [455] shape-line @ (316,140) 6x13
#define INST455_X 316
#define INST455_Y 140
#define INST455_W 6
#define INST455_H 13
// [456] shape-line @ (308,153) 8x11
#define INST456_X 308
#define INST456_Y 153
#define INST456_W 8
#define INST456_H 11
// [457] shape-line @ (298,164) 10x11
#define INST457_X 298
#define INST457_Y 164
#define INST457_W 10
#define INST457_H 11
// [458] shape-circle @ (194,224) 99x99
#define INST458_X 194
#define INST458_Y 224
#define INST458_W 99
#define INST458_H 99
// [459] shape-circle @ (191,220) 99x99
#define INST459_X 191
#define INST459_Y 220
#define INST459_W 99
#define INST459_H 99
// [460] shape-circle @ (191,220) 97x97
#define INST460_X 191
#define INST460_Y 220
#define INST460_W 97
#define INST460_H 97
// [461] shape-circle @ (193,222) 95x95
#define INST461_X 193
#define INST461_Y 222
#define INST461_W 95
#define INST461_H 95
// [462] shape-line @ (197,249) 4x8
#define INST462_X 197
#define INST462_Y 249
#define INST462_W 4
#define INST462_H 8
// [463] shape-line @ (200,241) 5x8
#define INST463_X 200
#define INST463_Y 241
#define INST463_W 5
#define INST463_H 8
// [464] shape-line @ (205,234) 7x7
#define INST464_X 205
#define INST464_Y 234
#define INST464_W 7
#define INST464_H 7
// [465] shape-line @ (212,229) 8x5
#define INST465_X 212
#define INST465_Y 229
#define INST465_W 8
#define INST465_H 5
// [466] shape-line @ (220,226) 8x4
#define INST466_X 220
#define INST466_Y 226
#define INST466_W 8
#define INST466_H 4
// [467] shape-line @ (280,281) 4x8
#define INST467_X 280
#define INST467_Y 281
#define INST467_W 4
#define INST467_H 8
// [468] shape-line @ (275,289) 5x8
#define INST468_X 275
#define INST468_Y 289
#define INST468_W 5
#define INST468_H 8
// [469] shape-line @ (268,297) 7x7
#define INST469_X 268
#define INST469_Y 297
#define INST469_W 7
#define INST469_H 7
// [470] shape-line @ (260,304) 8x5
#define INST470_X 260
#define INST470_Y 304
#define INST470_W 8
#define INST470_H 5
// [471] shape-line @ (252,309) 8x4
#define INST471_X 252
#define INST471_Y 309
#define INST471_W 8
#define INST471_H 4
// [472] shape-circle @ (201,230) 81x81
#define INST472_X 201
#define INST472_Y 230
#define INST472_W 81
#define INST472_H 81
// [473] shape-circle @ (199,228) 81x81
#define INST473_X 199
#define INST473_Y 228
#define INST473_W 81
#define INST473_H 81
// [474] shape-circle @ (202,231) 77x77
#define INST474_X 202
#define INST474_Y 231
#define INST474_W 77
#define INST474_H 77
// [475] shape-circle @ (204,233) 73x73
#define INST475_X 204
#define INST475_Y 233
#define INST475_W 73
#define INST475_H 73
// [476] shape-circle @ (267,296) 9x9
#define INST476_X 267
#define INST476_Y 296
#define INST476_W 9
#define INST476_H 9
// [477] shape-circle @ (268,297) 7x7
#define INST477_X 268
#define INST477_Y 297
#define INST477_W 7
#define INST477_H 7
// [478] shape-circle @ (269,298) 4x4
#define INST478_X 269
#define INST478_Y 298
#define INST478_W 4
#define INST478_H 4
// [479] shape-line @ (271,298) 4x4
#define INST479_X 271
#define INST479_Y 298
#define INST479_W 4
#define INST479_H 4
// [480] shape-circle @ (205,296) 9x9
#define INST480_X 205
#define INST480_Y 296
#define INST480_W 9
#define INST480_H 9
// [481] shape-circle @ (206,297) 7x7
#define INST481_X 206
#define INST481_Y 297
#define INST481_W 7
#define INST481_H 7
// [482] shape-circle @ (207,298) 4x4
#define INST482_X 207
#define INST482_Y 298
#define INST482_W 4
#define INST482_H 4
// [483] shape-line @ (207,299) 4x4
#define INST483_X 207
#define INST483_Y 299
#define INST483_W 4
#define INST483_H 4
// [484] shape-circle @ (205,234) 9x9
#define INST484_X 205
#define INST484_Y 234
#define INST484_W 9
#define INST484_H 9
// [485] shape-circle @ (206,235) 7x7
#define INST485_X 206
#define INST485_Y 235
#define INST485_W 7
#define INST485_H 7
// [486] shape-circle @ (207,236) 4x4
#define INST486_X 207
#define INST486_Y 236
#define INST486_W 4
#define INST486_H 4
// [487] shape-line @ (207,237) 4x4
#define INST487_X 207
#define INST487_Y 237
#define INST487_W 4
#define INST487_H 4
// [488] shape-circle @ (267,234) 9x9
#define INST488_X 267
#define INST488_Y 234
#define INST488_W 9
#define INST488_H 9
// [489] shape-circle @ (268,235) 7x7
#define INST489_X 268
#define INST489_Y 235
#define INST489_W 7
#define INST489_H 7
// [490] shape-circle @ (269,236) 4x4
#define INST490_X 269
#define INST490_Y 236
#define INST490_W 4
#define INST490_H 4
// [491] shape-line @ (269,238) 4x4
#define INST491_X 269
#define INST491_Y 238
#define INST491_W 4
#define INST491_H 4
// [492] compass @ (202,231) 76x76
#define INST492_X 202
#define INST492_Y 231
#define INST492_W 76
#define INST492_H 76
// [493] hud-frame @ (8,267) 176x52
#define INST493_X 8
#define INST493_Y 267
#define INST493_W 176
#define INST493_H 52
// [494] hud-frame @ (6,264) 176x52
#define INST494_X 6
#define INST494_Y 264
#define INST494_W 176
#define INST494_H 52
// [495] hud-frame @ (6,264) 175x51
#define INST495_X 6
#define INST495_Y 264
#define INST495_W 175
#define INST495_H 51
// [496] hud-frame @ (7,265) 174x50
#define INST496_X 7
#define INST496_Y 265
#define INST496_W 174
#define INST496_H 50
// [497] shape-circle @ (8,266) 9x9
#define INST497_X 8
#define INST497_Y 266
#define INST497_W 9
#define INST497_H 9
// [498] shape-circle @ (9,267) 7x7
#define INST498_X 9
#define INST498_Y 267
#define INST498_W 7
#define INST498_H 7
// [499] shape-circle @ (10,268) 4x4
#define INST499_X 10
#define INST499_Y 268
#define INST499_W 4
#define INST499_H 4
// [500] shape-line @ (11,268) 4x4
#define INST500_X 11
#define INST500_Y 268
#define INST500_W 4
#define INST500_H 4
// [501] shape-circle @ (171,266) 9x9
#define INST501_X 171
#define INST501_Y 266
#define INST501_W 9
#define INST501_H 9
// [502] shape-circle @ (172,267) 7x7
#define INST502_X 172
#define INST502_Y 267
#define INST502_W 7
#define INST502_H 7
// [503] shape-circle @ (173,268) 4x4
#define INST503_X 173
#define INST503_Y 268
#define INST503_W 4
#define INST503_H 4
// [504] shape-line @ (173,269) 4x4
#define INST504_X 173
#define INST504_Y 269
#define INST504_W 4
#define INST504_H 4
// [505] shape-circle @ (8,305) 9x9
#define INST505_X 8
#define INST505_Y 305
#define INST505_W 9
#define INST505_H 9
// [506] shape-circle @ (9,306) 7x7
#define INST506_X 9
#define INST506_Y 306
#define INST506_W 7
#define INST506_H 7
// [507] shape-circle @ (10,307) 4x4
#define INST507_X 10
#define INST507_Y 307
#define INST507_W 4
#define INST507_H 4
// [508] shape-line @ (10,308) 4x4
#define INST508_X 10
#define INST508_Y 308
#define INST508_W 4
#define INST508_H 4
// [509] shape-circle @ (171,305) 9x9
#define INST509_X 171
#define INST509_Y 305
#define INST509_W 9
#define INST509_H 9
// [510] shape-circle @ (172,306) 7x7
#define INST510_X 172
#define INST510_Y 306
#define INST510_W 7
#define INST510_H 7
// [511] shape-circle @ (173,307) 4x4
#define INST511_X 173
#define INST511_Y 307
#define INST511_W 4
#define INST511_H 4
// [512] shape-line @ (173,308) 4x4
#define INST512_X 173
#define INST512_Y 308
#define INST512_W 4
#define INST512_H 4
// [513] hud-frame @ (300,267) 176x52
#define INST513_X 300
#define INST513_Y 267
#define INST513_W 176
#define INST513_H 52
// [514] hud-frame @ (298,264) 176x52
#define INST514_X 298
#define INST514_Y 264
#define INST514_W 176
#define INST514_H 52
// [515] hud-frame @ (298,264) 175x51
#define INST515_X 298
#define INST515_Y 264
#define INST515_W 175
#define INST515_H 51
// [516] hud-frame @ (299,265) 174x50
#define INST516_X 299
#define INST516_Y 265
#define INST516_W 174
#define INST516_H 50
// [517] shape-circle @ (300,266) 9x9
#define INST517_X 300
#define INST517_Y 266
#define INST517_W 9
#define INST517_H 9
// [518] shape-circle @ (301,267) 7x7
#define INST518_X 301
#define INST518_Y 267
#define INST518_W 7
#define INST518_H 7
// [519] shape-circle @ (302,268) 4x4
#define INST519_X 302
#define INST519_Y 268
#define INST519_W 4
#define INST519_H 4
// [520] shape-line @ (303,268) 4x4
#define INST520_X 303
#define INST520_Y 268
#define INST520_W 4
#define INST520_H 4
// [521] shape-circle @ (463,266) 9x9
#define INST521_X 463
#define INST521_Y 266
#define INST521_W 9
#define INST521_H 9
// [522] shape-circle @ (464,267) 7x7
#define INST522_X 464
#define INST522_Y 267
#define INST522_W 7
#define INST522_H 7
// [523] shape-circle @ (465,268) 4x4
#define INST523_X 465
#define INST523_Y 268
#define INST523_W 4
#define INST523_H 4
// [524] shape-line @ (467,268) 4x4
#define INST524_X 467
#define INST524_Y 268
#define INST524_W 4
#define INST524_H 4
// [525] shape-circle @ (300,305) 9x9
#define INST525_X 300
#define INST525_Y 305
#define INST525_W 9
#define INST525_H 9
// [526] shape-circle @ (301,306) 7x7
#define INST526_X 301
#define INST526_Y 306
#define INST526_W 7
#define INST526_H 7
// [527] shape-circle @ (302,307) 4x4
#define INST527_X 302
#define INST527_Y 307
#define INST527_W 4
#define INST527_H 4
// [528] shape-line @ (302,308) 4x4
#define INST528_X 302
#define INST528_Y 308
#define INST528_W 4
#define INST528_H 4
// [529] shape-circle @ (463,305) 9x9
#define INST529_X 463
#define INST529_Y 305
#define INST529_W 9
#define INST529_H 9
// [530] shape-circle @ (464,306) 7x7
#define INST530_X 464
#define INST530_Y 306
#define INST530_W 7
#define INST530_H 7
// [531] shape-circle @ (465,307) 4x4
#define INST531_X 465
#define INST531_Y 307
#define INST531_W 4
#define INST531_H 4
// [532] shape-line @ (467,307) 4x4
#define INST532_X 467
#define INST532_Y 307
#define INST532_W 4
#define INST532_H 4
// [533] static-text @ (22,268) 66x10
#define INST533_X 22
#define INST533_Y 268
#define INST533_W 66
#define INST533_H 10
// [534] shape-rectangle @ (20,279) 70x24
#define INST534_X 20
#define INST534_Y 279
#define INST534_W 70
#define INST534_H 24
// [535] shape-rectangle @ (22,281) 68x22
#define INST535_X 22
#define INST535_Y 281
#define INST535_W 68
#define INST535_H 22
// [536] shape-rectangle @ (22,281) 66x20
#define INST536_X 22
#define INST536_Y 281
#define INST536_W 66
#define INST536_H 20
// [537] text-value @ (22,283) 65x18
#define INST537_X 22
#define INST537_Y 283
#define INST537_W 65
#define INST537_H 18
// [538] static-text @ (100,268) 66x10
#define INST538_X 100
#define INST538_Y 268
#define INST538_W 66
#define INST538_H 10
// [539] shape-rectangle @ (98,279) 70x24
#define INST539_X 98
#define INST539_Y 279
#define INST539_W 70
#define INST539_H 24
// [540] shape-rectangle @ (100,281) 68x22
#define INST540_X 100
#define INST540_Y 281
#define INST540_W 68
#define INST540_H 22
// [541] shape-rectangle @ (100,281) 66x20
#define INST541_X 100
#define INST541_Y 281
#define INST541_W 66
#define INST541_H 20
// [542] text-value @ (100,283) 65x18
#define INST542_X 100
#define INST542_Y 283
#define INST542_W 65
#define INST542_H 18
// [543] shape-circle @ (316,271) 19x19
#define INST543_X 316
#define INST543_Y 271
#define INST543_W 19
#define INST543_H 19
// [544] shape-circle @ (315,269) 19x19
#define INST544_X 315
#define INST544_Y 269
#define INST544_W 19
#define INST544_H 19
// [545] shape-circle @ (317,271) 15x15
#define INST545_X 317
#define INST545_Y 271
#define INST545_W 15
#define INST545_H 15
// [546] indicator @ (318,272) 13x13
#define INST546_X 318
#define INST546_Y 272
#define INST546_W 13
#define INST546_H 13
// [547] shape-oval @ (320,273) 5x4
#define INST547_X 320
#define INST547_Y 273
#define INST547_W 5
#define INST547_H 4
// [548] static-text @ (304,289) 40x10
#define INST548_X 304
#define INST548_Y 289
#define INST548_W 40
#define INST548_H 10
// [549] shape-circle @ (358,271) 19x19
#define INST549_X 358
#define INST549_Y 271
#define INST549_W 19
#define INST549_H 19
// [550] shape-circle @ (357,269) 19x19
#define INST550_X 357
#define INST550_Y 269
#define INST550_W 19
#define INST550_H 19
// [551] shape-circle @ (359,271) 15x15
#define INST551_X 359
#define INST551_Y 271
#define INST551_W 15
#define INST551_H 15
// [552] indicator @ (360,272) 13x13
#define INST552_X 360
#define INST552_Y 272
#define INST552_W 13
#define INST552_H 13
// [553] shape-oval @ (362,273) 5x4
#define INST553_X 362
#define INST553_Y 273
#define INST553_W 5
#define INST553_H 4
// [554] static-text @ (346,289) 40x10
#define INST554_X 346
#define INST554_Y 289
#define INST554_W 40
#define INST554_H 10
// [555] shape-circle @ (400,271) 19x19
#define INST555_X 400
#define INST555_Y 271
#define INST555_W 19
#define INST555_H 19
// [556] shape-circle @ (399,269) 19x19
#define INST556_X 399
#define INST556_Y 269
#define INST556_W 19
#define INST556_H 19
// [557] shape-circle @ (401,271) 15x15
#define INST557_X 401
#define INST557_Y 271
#define INST557_W 15
#define INST557_H 15
// [558] indicator @ (402,272) 13x13
#define INST558_X 402
#define INST558_Y 272
#define INST558_W 13
#define INST558_H 13
// [559] shape-oval @ (404,273) 5x4
#define INST559_X 404
#define INST559_Y 273
#define INST559_W 5
#define INST559_H 4
// [560] static-text @ (388,289) 40x10
#define INST560_X 388
#define INST560_Y 289
#define INST560_W 40
#define INST560_H 10
// [561] shape-circle @ (438,271) 19x19
#define INST561_X 438
#define INST561_Y 271
#define INST561_W 19
#define INST561_H 19
// [562] shape-circle @ (437,269) 19x19
#define INST562_X 437
#define INST562_Y 269
#define INST562_W 19
#define INST562_H 19
// [563] shape-circle @ (439,271) 15x15
#define INST563_X 439
#define INST563_Y 271
#define INST563_W 15
#define INST563_H 15
// [564] indicator @ (440,272) 13x13
#define INST564_X 440
#define INST564_Y 272
#define INST564_W 13
#define INST564_H 13
// [565] shape-oval @ (442,273) 5x4
#define INST565_X 442
#define INST565_Y 273
#define INST565_W 5
#define INST565_H 4
// [566] static-text @ (426,289) 40x10
#define INST566_X 426
#define INST566_Y 289
#define INST566_W 40
#define INST566_H 10
// [567] mode-indicator @ (318,301) 136x12
#define INST567_X 318
#define INST567_Y 301
#define INST567_W 136
#define INST567_H 12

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
  draw_shape_line_46(INST46_X, INST46_Y, INST46_W, INST46_H);
  draw_shape_line_47(INST47_X, INST47_Y, INST47_W, INST47_H);
  draw_shape_line_48(INST48_X, INST48_Y, INST48_W, INST48_H);
  draw_shape_line_49(INST49_X, INST49_Y, INST49_W, INST49_H);
  draw_shape_line_50(INST50_X, INST50_Y, INST50_W, INST50_H);
  draw_shape_line_51(INST51_X, INST51_Y, INST51_W, INST51_H);
  draw_shape_line_52(INST52_X, INST52_Y, INST52_W, INST52_H);
  draw_shape_line_53(INST53_X, INST53_Y, INST53_W, INST53_H);
  draw_shape_line_54(INST54_X, INST54_Y, INST54_W, INST54_H);
  draw_shape_line_55(INST55_X, INST55_Y, INST55_W, INST55_H);
  draw_shape_line_56(INST56_X, INST56_Y, INST56_W, INST56_H);
  draw_shape_line_57(INST57_X, INST57_Y, INST57_W, INST57_H);
  draw_shape_line_58(INST58_X, INST58_Y, INST58_W, INST58_H);
  draw_shape_line_59(INST59_X, INST59_Y, INST59_W, INST59_H);
  draw_shape_line_60(INST60_X, INST60_Y, INST60_W, INST60_H);
  draw_shape_line_61(INST61_X, INST61_Y, INST61_W, INST61_H);
  draw_shape_line_62(INST62_X, INST62_Y, INST62_W, INST62_H);
  draw_shape_line_63(INST63_X, INST63_Y, INST63_W, INST63_H);
  draw_shape_line_64(INST64_X, INST64_Y, INST64_W, INST64_H);
  draw_shape_line_65(INST65_X, INST65_Y, INST65_W, INST65_H);
  draw_shape_line_66(INST66_X, INST66_Y, INST66_W, INST66_H);
  draw_shape_line_67(INST67_X, INST67_Y, INST67_W, INST67_H);
  draw_shape_line_68(INST68_X, INST68_Y, INST68_W, INST68_H);
  draw_shape_line_69(INST69_X, INST69_Y, INST69_W, INST69_H);
  draw_shape_line_70(INST70_X, INST70_Y, INST70_W, INST70_H);
  draw_shape_line_71(INST71_X, INST71_Y, INST71_W, INST71_H);
  draw_shape_line_72(INST72_X, INST72_Y, INST72_W, INST72_H);
  draw_shape_line_73(INST73_X, INST73_Y, INST73_W, INST73_H);
  draw_shape_line_74(INST74_X, INST74_Y, INST74_W, INST74_H);
  draw_shape_line_75(INST75_X, INST75_Y, INST75_W, INST75_H);
  draw_shape_line_76(INST76_X, INST76_Y, INST76_W, INST76_H);
  draw_shape_line_77(INST77_X, INST77_Y, INST77_W, INST77_H);
  draw_shape_line_78(INST78_X, INST78_Y, INST78_W, INST78_H);
  draw_shape_line_79(INST79_X, INST79_Y, INST79_W, INST79_H);
  draw_shape_line_80(INST80_X, INST80_Y, INST80_W, INST80_H);
  draw_shape_line_81(INST81_X, INST81_Y, INST81_W, INST81_H);
  draw_shape_line_82(INST82_X, INST82_Y, INST82_W, INST82_H);
  draw_shape_line_83(INST83_X, INST83_Y, INST83_W, INST83_H);
  draw_shape_line_84(INST84_X, INST84_Y, INST84_W, INST84_H);
  draw_shape_line_85(INST85_X, INST85_Y, INST85_W, INST85_H);
  draw_shape_line_86(INST86_X, INST86_Y, INST86_W, INST86_H);
  draw_shape_line_87(INST87_X, INST87_Y, INST87_W, INST87_H);
  draw_shape_line_88(INST88_X, INST88_Y, INST88_W, INST88_H);
  draw_shape_line_89(INST89_X, INST89_Y, INST89_W, INST89_H);
  draw_shape_line_90(INST90_X, INST90_Y, INST90_W, INST90_H);
  draw_shape_line_91(INST91_X, INST91_Y, INST91_W, INST91_H);
  draw_shape_line_92(INST92_X, INST92_Y, INST92_W, INST92_H);
  draw_shape_line_93(INST93_X, INST93_Y, INST93_W, INST93_H);
  draw_shape_line_94(INST94_X, INST94_Y, INST94_W, INST94_H);
  draw_shape_line_95(INST95_X, INST95_Y, INST95_W, INST95_H);
  draw_shape_line_96(INST96_X, INST96_Y, INST96_W, INST96_H);
  draw_shape_line_97(INST97_X, INST97_Y, INST97_W, INST97_H);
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
  draw_shape_line_138(INST138_X, INST138_Y, INST138_W, INST138_H);
  draw_shape_line_139(INST139_X, INST139_Y, INST139_W, INST139_H);
  draw_shape_line_140(INST140_X, INST140_Y, INST140_W, INST140_H);
  draw_shape_line_141(INST141_X, INST141_Y, INST141_W, INST141_H);
  draw_shape_line_142(INST142_X, INST142_Y, INST142_W, INST142_H);
  draw_shape_line_143(INST143_X, INST143_Y, INST143_W, INST143_H);
  draw_shape_line_144(INST144_X, INST144_Y, INST144_W, INST144_H);
  draw_shape_line_145(INST145_X, INST145_Y, INST145_W, INST145_H);
  draw_shape_line_146(INST146_X, INST146_Y, INST146_W, INST146_H);
  draw_shape_line_147(INST147_X, INST147_Y, INST147_W, INST147_H);
  draw_shape_line_148(INST148_X, INST148_Y, INST148_W, INST148_H);
  draw_shape_line_149(INST149_X, INST149_Y, INST149_W, INST149_H);
  draw_shape_line_150(INST150_X, INST150_Y, INST150_W, INST150_H);
  draw_shape_line_151(INST151_X, INST151_Y, INST151_W, INST151_H);
  draw_shape_line_152(INST152_X, INST152_Y, INST152_W, INST152_H);
  draw_shape_line_153(INST153_X, INST153_Y, INST153_W, INST153_H);
  draw_shape_line_154(INST154_X, INST154_Y, INST154_W, INST154_H);
  draw_shape_line_155(INST155_X, INST155_Y, INST155_W, INST155_H);
  draw_shape_line_156(INST156_X, INST156_Y, INST156_W, INST156_H);
  draw_shape_line_157(INST157_X, INST157_Y, INST157_W, INST157_H);
  draw_shape_line_158(INST158_X, INST158_Y, INST158_W, INST158_H);
  draw_shape_circle_159(INST159_X, INST159_Y, INST159_W, INST159_H);
  draw_shape_circle_160(INST160_X, INST160_Y, INST160_W, INST160_H);
  draw_shape_circle_161(INST161_X, INST161_Y, INST161_W, INST161_H);
  draw_shape_circle_162(INST162_X, INST162_Y, INST162_W, INST162_H);
  draw_shape_line_163(INST163_X, INST163_Y, INST163_W, INST163_H);
  draw_shape_line_164(INST164_X, INST164_Y, INST164_W, INST164_H);
  draw_shape_line_165(INST165_X, INST165_Y, INST165_W, INST165_H);
  draw_shape_line_166(INST166_X, INST166_Y, INST166_W, INST166_H);
  draw_shape_line_167(INST167_X, INST167_Y, INST167_W, INST167_H);
  draw_shape_line_168(INST168_X, INST168_Y, INST168_W, INST168_H);
  draw_shape_line_169(INST169_X, INST169_Y, INST169_W, INST169_H);
  draw_shape_line_170(INST170_X, INST170_Y, INST170_W, INST170_H);
  draw_shape_line_171(INST171_X, INST171_Y, INST171_W, INST171_H);
  draw_shape_line_172(INST172_X, INST172_Y, INST172_W, INST172_H);
  draw_shape_circle_173(INST173_X, INST173_Y, INST173_W, INST173_H);
  draw_shape_circle_174(INST174_X, INST174_Y, INST174_W, INST174_H);
  draw_shape_circle_175(INST175_X, INST175_Y, INST175_W, INST175_H);
  draw_shape_circle_176(INST176_X, INST176_Y, INST176_W, INST176_H);
  draw_shape_circle_177(INST177_X, INST177_Y, INST177_W, INST177_H);
  draw_shape_circle_178(INST178_X, INST178_Y, INST178_W, INST178_H);
  draw_shape_circle_179(INST179_X, INST179_Y, INST179_W, INST179_H);
  draw_shape_line_180(INST180_X, INST180_Y, INST180_W, INST180_H);
  draw_shape_circle_181(INST181_X, INST181_Y, INST181_W, INST181_H);
  draw_shape_circle_182(INST182_X, INST182_Y, INST182_W, INST182_H);
  draw_shape_circle_183(INST183_X, INST183_Y, INST183_W, INST183_H);
  draw_shape_line_184(INST184_X, INST184_Y, INST184_W, INST184_H);
  draw_shape_circle_185(INST185_X, INST185_Y, INST185_W, INST185_H);
  draw_shape_circle_186(INST186_X, INST186_Y, INST186_W, INST186_H);
  draw_shape_circle_187(INST187_X, INST187_Y, INST187_W, INST187_H);
  draw_shape_line_188(INST188_X, INST188_Y, INST188_W, INST188_H);
  draw_shape_circle_189(INST189_X, INST189_Y, INST189_W, INST189_H);
  draw_shape_circle_190(INST190_X, INST190_Y, INST190_W, INST190_H);
  draw_shape_circle_191(INST191_X, INST191_Y, INST191_W, INST191_H);
  draw_shape_line_192(INST192_X, INST192_Y, INST192_W, INST192_H);
  draw_shape_circle_193(INST193_X, INST193_Y, INST193_W, INST193_H);
  draw_shape_circle_194(INST194_X, INST194_Y, INST194_W, INST194_H);
  draw_shape_circle_195(INST195_X, INST195_Y, INST195_W, INST195_H);
  draw_shape_line_196(INST196_X, INST196_Y, INST196_W, INST196_H);
  draw_shape_circle_197(INST197_X, INST197_Y, INST197_W, INST197_H);
  draw_shape_circle_198(INST198_X, INST198_Y, INST198_W, INST198_H);
  draw_shape_circle_199(INST199_X, INST199_Y, INST199_W, INST199_H);
  draw_shape_line_200(INST200_X, INST200_Y, INST200_W, INST200_H);
  draw_shape_line_201(INST201_X, INST201_Y, INST201_W, INST201_H);
  draw_shape_line_202(INST202_X, INST202_Y, INST202_W, INST202_H);
  draw_shape_line_203(INST203_X, INST203_Y, INST203_W, INST203_H);
  draw_shape_line_204(INST204_X, INST204_Y, INST204_W, INST204_H);
  draw_shape_line_205(INST205_X, INST205_Y, INST205_W, INST205_H);
  draw_shape_line_206(INST206_X, INST206_Y, INST206_W, INST206_H);
  draw_shape_line_207(INST207_X, INST207_Y, INST207_W, INST207_H);
  draw_shape_line_208(INST208_X, INST208_Y, INST208_W, INST208_H);
  draw_shape_line_209(INST209_X, INST209_Y, INST209_W, INST209_H);
  draw_shape_line_210(INST210_X, INST210_Y, INST210_W, INST210_H);
  draw_shape_line_211(INST211_X, INST211_Y, INST211_W, INST211_H);
  draw_shape_line_212(INST212_X, INST212_Y, INST212_W, INST212_H);
  draw_shape_line_213(INST213_X, INST213_Y, INST213_W, INST213_H);
  draw_shape_line_214(INST214_X, INST214_Y, INST214_W, INST214_H);
  draw_static_text_215(INST215_X, INST215_Y, INST215_W, INST215_H);
  draw_dial_216(INST216_X, INST216_Y, INST216_W, INST216_H);
  draw_dial_217(INST217_X, INST217_Y, INST217_W, INST217_H);
  draw_dial_218(INST218_X, INST218_Y, INST218_W, INST218_H);
  draw_dial_219(INST219_X, INST219_Y, INST219_W, INST219_H);
  draw_shape_circle_220(INST220_X, INST220_Y, INST220_W, INST220_H);
  draw_shape_line_221(INST221_X, INST221_Y, INST221_W, INST221_H);
  draw_shape_line_222(INST222_X, INST222_Y, INST222_W, INST222_H);
  draw_shape_line_223(INST223_X, INST223_Y, INST223_W, INST223_H);
  draw_shape_line_224(INST224_X, INST224_Y, INST224_W, INST224_H);
  draw_shape_line_225(INST225_X, INST225_Y, INST225_W, INST225_H);
  draw_shape_line_226(INST226_X, INST226_Y, INST226_W, INST226_H);
  draw_shape_line_227(INST227_X, INST227_Y, INST227_W, INST227_H);
  draw_shape_line_228(INST228_X, INST228_Y, INST228_W, INST228_H);
  draw_shape_circle_229(INST229_X, INST229_Y, INST229_W, INST229_H);
  draw_shape_circle_230(INST230_X, INST230_Y, INST230_W, INST230_H);
  draw_shape_circle_231(INST231_X, INST231_Y, INST231_W, INST231_H);
  draw_shape_circle_232(INST232_X, INST232_Y, INST232_W, INST232_H);
  draw_shape_line_233(INST233_X, INST233_Y, INST233_W, INST233_H);
  draw_shape_line_234(INST234_X, INST234_Y, INST234_W, INST234_H);
  draw_shape_line_235(INST235_X, INST235_Y, INST235_W, INST235_H);
  draw_shape_line_236(INST236_X, INST236_Y, INST236_W, INST236_H);
  draw_shape_line_237(INST237_X, INST237_Y, INST237_W, INST237_H);
  draw_shape_line_238(INST238_X, INST238_Y, INST238_W, INST238_H);
  draw_shape_line_239(INST239_X, INST239_Y, INST239_W, INST239_H);
  draw_shape_line_240(INST240_X, INST240_Y, INST240_W, INST240_H);
  draw_shape_line_241(INST241_X, INST241_Y, INST241_W, INST241_H);
  draw_shape_line_242(INST242_X, INST242_Y, INST242_W, INST242_H);
  draw_shape_circle_243(INST243_X, INST243_Y, INST243_W, INST243_H);
  draw_shape_circle_244(INST244_X, INST244_Y, INST244_W, INST244_H);
  draw_shape_circle_245(INST245_X, INST245_Y, INST245_W, INST245_H);
  draw_shape_circle_246(INST246_X, INST246_Y, INST246_W, INST246_H);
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
  draw_shape_circle_263(INST263_X, INST263_Y, INST263_W, INST263_H);
  draw_shape_circle_264(INST264_X, INST264_Y, INST264_W, INST264_H);
  draw_shape_circle_265(INST265_X, INST265_Y, INST265_W, INST265_H);
  draw_shape_line_266(INST266_X, INST266_Y, INST266_W, INST266_H);
  draw_shape_circle_267(INST267_X, INST267_Y, INST267_W, INST267_H);
  draw_shape_circle_268(INST268_X, INST268_Y, INST268_W, INST268_H);
  draw_shape_circle_269(INST269_X, INST269_Y, INST269_W, INST269_H);
  draw_shape_line_270(INST270_X, INST270_Y, INST270_W, INST270_H);
  draw_altimeter_dial_271(INST271_X, INST271_Y, INST271_W, INST271_H);
  draw_static_text_272(INST272_X, INST272_Y, INST272_W, INST272_H);
  draw_shape_line_273(INST273_X, INST273_Y, INST273_W, INST273_H);
  draw_shape_line_274(INST274_X, INST274_Y, INST274_W, INST274_H);
  draw_shape_line_275(INST275_X, INST275_Y, INST275_W, INST275_H);
  draw_shape_line_276(INST276_X, INST276_Y, INST276_W, INST276_H);
  draw_shape_line_277(INST277_X, INST277_Y, INST277_W, INST277_H);
  draw_shape_line_278(INST278_X, INST278_Y, INST278_W, INST278_H);
  draw_shape_line_279(INST279_X, INST279_Y, INST279_W, INST279_H);
  draw_shape_line_280(INST280_X, INST280_Y, INST280_W, INST280_H);
  draw_shape_circle_281(INST281_X, INST281_Y, INST281_W, INST281_H);
  draw_shape_circle_282(INST282_X, INST282_Y, INST282_W, INST282_H);
  draw_shape_circle_283(INST283_X, INST283_Y, INST283_W, INST283_H);
  draw_shape_circle_284(INST284_X, INST284_Y, INST284_W, INST284_H);
  draw_shape_line_285(INST285_X, INST285_Y, INST285_W, INST285_H);
  draw_shape_line_286(INST286_X, INST286_Y, INST286_W, INST286_H);
  draw_shape_line_287(INST287_X, INST287_Y, INST287_W, INST287_H);
  draw_shape_line_288(INST288_X, INST288_Y, INST288_W, INST288_H);
  draw_shape_line_289(INST289_X, INST289_Y, INST289_W, INST289_H);
  draw_shape_line_290(INST290_X, INST290_Y, INST290_W, INST290_H);
  draw_shape_line_291(INST291_X, INST291_Y, INST291_W, INST291_H);
  draw_shape_line_292(INST292_X, INST292_Y, INST292_W, INST292_H);
  draw_shape_line_293(INST293_X, INST293_Y, INST293_W, INST293_H);
  draw_shape_line_294(INST294_X, INST294_Y, INST294_W, INST294_H);
  draw_shape_circle_295(INST295_X, INST295_Y, INST295_W, INST295_H);
  draw_shape_circle_296(INST296_X, INST296_Y, INST296_W, INST296_H);
  draw_shape_circle_297(INST297_X, INST297_Y, INST297_W, INST297_H);
  draw_shape_circle_298(INST298_X, INST298_Y, INST298_W, INST298_H);
  draw_shape_circle_299(INST299_X, INST299_Y, INST299_W, INST299_H);
  draw_shape_circle_300(INST300_X, INST300_Y, INST300_W, INST300_H);
  draw_shape_circle_301(INST301_X, INST301_Y, INST301_W, INST301_H);
  draw_shape_line_302(INST302_X, INST302_Y, INST302_W, INST302_H);
  draw_shape_circle_303(INST303_X, INST303_Y, INST303_W, INST303_H);
  draw_shape_circle_304(INST304_X, INST304_Y, INST304_W, INST304_H);
  draw_shape_circle_305(INST305_X, INST305_Y, INST305_W, INST305_H);
  draw_shape_line_306(INST306_X, INST306_Y, INST306_W, INST306_H);
  draw_shape_circle_307(INST307_X, INST307_Y, INST307_W, INST307_H);
  draw_shape_circle_308(INST308_X, INST308_Y, INST308_W, INST308_H);
  draw_shape_circle_309(INST309_X, INST309_Y, INST309_W, INST309_H);
  draw_shape_line_310(INST310_X, INST310_Y, INST310_W, INST310_H);
  draw_shape_circle_311(INST311_X, INST311_Y, INST311_W, INST311_H);
  draw_shape_circle_312(INST312_X, INST312_Y, INST312_W, INST312_H);
  draw_shape_circle_313(INST313_X, INST313_Y, INST313_W, INST313_H);
  draw_shape_line_314(INST314_X, INST314_Y, INST314_W, INST314_H);
  draw_shape_circle_315(INST315_X, INST315_Y, INST315_W, INST315_H);
  draw_shape_circle_316(INST316_X, INST316_Y, INST316_W, INST316_H);
  draw_shape_circle_317(INST317_X, INST317_Y, INST317_W, INST317_H);
  draw_shape_line_318(INST318_X, INST318_Y, INST318_W, INST318_H);
  draw_shape_circle_319(INST319_X, INST319_Y, INST319_W, INST319_H);
  draw_shape_circle_320(INST320_X, INST320_Y, INST320_W, INST320_H);
  draw_shape_circle_321(INST321_X, INST321_Y, INST321_W, INST321_H);
  draw_shape_line_322(INST322_X, INST322_Y, INST322_W, INST322_H);
  draw_shape_line_323(INST323_X, INST323_Y, INST323_W, INST323_H);
  draw_shape_line_324(INST324_X, INST324_Y, INST324_W, INST324_H);
  draw_shape_line_325(INST325_X, INST325_Y, INST325_W, INST325_H);
  draw_shape_line_326(INST326_X, INST326_Y, INST326_W, INST326_H);
  draw_shape_line_327(INST327_X, INST327_Y, INST327_W, INST327_H);
  draw_shape_line_328(INST328_X, INST328_Y, INST328_W, INST328_H);
  draw_static_text_329(INST329_X, INST329_Y, INST329_W, INST329_H);
  draw_dial_330(INST330_X, INST330_Y, INST330_W, INST330_H);
  draw_dial_331(INST331_X, INST331_Y, INST331_W, INST331_H);
  draw_dial_332(INST332_X, INST332_Y, INST332_W, INST332_H);
  draw_dial_333(INST333_X, INST333_Y, INST333_W, INST333_H);
  draw_shape_circle_334(INST334_X, INST334_Y, INST334_W, INST334_H);
  draw_shape_line_335(INST335_X, INST335_Y, INST335_W, INST335_H);
  draw_shape_line_336(INST336_X, INST336_Y, INST336_W, INST336_H);
  draw_shape_line_337(INST337_X, INST337_Y, INST337_W, INST337_H);
  draw_shape_line_338(INST338_X, INST338_Y, INST338_W, INST338_H);
  draw_shape_line_339(INST339_X, INST339_Y, INST339_W, INST339_H);
  draw_shape_line_340(INST340_X, INST340_Y, INST340_W, INST340_H);
  draw_shape_line_341(INST341_X, INST341_Y, INST341_W, INST341_H);
  draw_shape_line_342(INST342_X, INST342_Y, INST342_W, INST342_H);
  draw_shape_circle_343(INST343_X, INST343_Y, INST343_W, INST343_H);
  draw_shape_circle_344(INST344_X, INST344_Y, INST344_W, INST344_H);
  draw_shape_circle_345(INST345_X, INST345_Y, INST345_W, INST345_H);
  draw_shape_circle_346(INST346_X, INST346_Y, INST346_W, INST346_H);
  draw_shape_line_347(INST347_X, INST347_Y, INST347_W, INST347_H);
  draw_shape_line_348(INST348_X, INST348_Y, INST348_W, INST348_H);
  draw_shape_line_349(INST349_X, INST349_Y, INST349_W, INST349_H);
  draw_shape_line_350(INST350_X, INST350_Y, INST350_W, INST350_H);
  draw_shape_line_351(INST351_X, INST351_Y, INST351_W, INST351_H);
  draw_shape_line_352(INST352_X, INST352_Y, INST352_W, INST352_H);
  draw_shape_line_353(INST353_X, INST353_Y, INST353_W, INST353_H);
  draw_shape_line_354(INST354_X, INST354_Y, INST354_W, INST354_H);
  draw_shape_line_355(INST355_X, INST355_Y, INST355_W, INST355_H);
  draw_shape_line_356(INST356_X, INST356_Y, INST356_W, INST356_H);
  draw_shape_circle_357(INST357_X, INST357_Y, INST357_W, INST357_H);
  draw_shape_circle_358(INST358_X, INST358_Y, INST358_W, INST358_H);
  draw_shape_circle_359(INST359_X, INST359_Y, INST359_W, INST359_H);
  draw_shape_circle_360(INST360_X, INST360_Y, INST360_W, INST360_H);
  draw_shape_circle_361(INST361_X, INST361_Y, INST361_W, INST361_H);
  draw_shape_circle_362(INST362_X, INST362_Y, INST362_W, INST362_H);
  draw_shape_circle_363(INST363_X, INST363_Y, INST363_W, INST363_H);
  draw_shape_line_364(INST364_X, INST364_Y, INST364_W, INST364_H);
  draw_shape_circle_365(INST365_X, INST365_Y, INST365_W, INST365_H);
  draw_shape_circle_366(INST366_X, INST366_Y, INST366_W, INST366_H);
  draw_shape_circle_367(INST367_X, INST367_Y, INST367_W, INST367_H);
  draw_shape_line_368(INST368_X, INST368_Y, INST368_W, INST368_H);
  draw_shape_circle_369(INST369_X, INST369_Y, INST369_W, INST369_H);
  draw_shape_circle_370(INST370_X, INST370_Y, INST370_W, INST370_H);
  draw_shape_circle_371(INST371_X, INST371_Y, INST371_W, INST371_H);
  draw_shape_line_372(INST372_X, INST372_Y, INST372_W, INST372_H);
  draw_shape_circle_373(INST373_X, INST373_Y, INST373_W, INST373_H);
  draw_shape_circle_374(INST374_X, INST374_Y, INST374_W, INST374_H);
  draw_shape_circle_375(INST375_X, INST375_Y, INST375_W, INST375_H);
  draw_shape_line_376(INST376_X, INST376_Y, INST376_W, INST376_H);
  draw_shape_circle_377(INST377_X, INST377_Y, INST377_W, INST377_H);
  draw_shape_circle_378(INST378_X, INST378_Y, INST378_W, INST378_H);
  draw_shape_circle_379(INST379_X, INST379_Y, INST379_W, INST379_H);
  draw_shape_line_380(INST380_X, INST380_Y, INST380_W, INST380_H);
  draw_shape_circle_381(INST381_X, INST381_Y, INST381_W, INST381_H);
  draw_shape_circle_382(INST382_X, INST382_Y, INST382_W, INST382_H);
  draw_shape_circle_383(INST383_X, INST383_Y, INST383_W, INST383_H);
  draw_shape_line_384(INST384_X, INST384_Y, INST384_W, INST384_H);
  draw_static_text_385(INST385_X, INST385_Y, INST385_W, INST385_H);
  draw_dial_386(INST386_X, INST386_Y, INST386_W, INST386_H);
  draw_dial_387(INST387_X, INST387_Y, INST387_W, INST387_H);
  draw_dial_388(INST388_X, INST388_Y, INST388_W, INST388_H);
  draw_dial_389(INST389_X, INST389_Y, INST389_W, INST389_H);
  draw_shape_circle_390(INST390_X, INST390_Y, INST390_W, INST390_H);
  draw_shape_line_391(INST391_X, INST391_Y, INST391_W, INST391_H);
  draw_shape_line_392(INST392_X, INST392_Y, INST392_W, INST392_H);
  draw_shape_line_393(INST393_X, INST393_Y, INST393_W, INST393_H);
  draw_shape_line_394(INST394_X, INST394_Y, INST394_W, INST394_H);
  draw_shape_line_395(INST395_X, INST395_Y, INST395_W, INST395_H);
  draw_shape_line_396(INST396_X, INST396_Y, INST396_W, INST396_H);
  draw_shape_line_397(INST397_X, INST397_Y, INST397_W, INST397_H);
  draw_shape_line_398(INST398_X, INST398_Y, INST398_W, INST398_H);
  draw_shape_circle_399(INST399_X, INST399_Y, INST399_W, INST399_H);
  draw_shape_circle_400(INST400_X, INST400_Y, INST400_W, INST400_H);
  draw_shape_circle_401(INST401_X, INST401_Y, INST401_W, INST401_H);
  draw_shape_circle_402(INST402_X, INST402_Y, INST402_W, INST402_H);
  draw_shape_line_403(INST403_X, INST403_Y, INST403_W, INST403_H);
  draw_shape_line_404(INST404_X, INST404_Y, INST404_W, INST404_H);
  draw_shape_line_405(INST405_X, INST405_Y, INST405_W, INST405_H);
  draw_shape_line_406(INST406_X, INST406_Y, INST406_W, INST406_H);
  draw_shape_line_407(INST407_X, INST407_Y, INST407_W, INST407_H);
  draw_shape_line_408(INST408_X, INST408_Y, INST408_W, INST408_H);
  draw_shape_line_409(INST409_X, INST409_Y, INST409_W, INST409_H);
  draw_shape_line_410(INST410_X, INST410_Y, INST410_W, INST410_H);
  draw_shape_line_411(INST411_X, INST411_Y, INST411_W, INST411_H);
  draw_shape_line_412(INST412_X, INST412_Y, INST412_W, INST412_H);
  draw_shape_circle_413(INST413_X, INST413_Y, INST413_W, INST413_H);
  draw_shape_circle_414(INST414_X, INST414_Y, INST414_W, INST414_H);
  draw_shape_circle_415(INST415_X, INST415_Y, INST415_W, INST415_H);
  draw_shape_circle_416(INST416_X, INST416_Y, INST416_W, INST416_H);
  draw_shape_circle_417(INST417_X, INST417_Y, INST417_W, INST417_H);
  draw_shape_circle_418(INST418_X, INST418_Y, INST418_W, INST418_H);
  draw_shape_circle_419(INST419_X, INST419_Y, INST419_W, INST419_H);
  draw_shape_line_420(INST420_X, INST420_Y, INST420_W, INST420_H);
  draw_shape_circle_421(INST421_X, INST421_Y, INST421_W, INST421_H);
  draw_shape_circle_422(INST422_X, INST422_Y, INST422_W, INST422_H);
  draw_shape_circle_423(INST423_X, INST423_Y, INST423_W, INST423_H);
  draw_shape_line_424(INST424_X, INST424_Y, INST424_W, INST424_H);
  draw_shape_circle_425(INST425_X, INST425_Y, INST425_W, INST425_H);
  draw_shape_circle_426(INST426_X, INST426_Y, INST426_W, INST426_H);
  draw_shape_circle_427(INST427_X, INST427_Y, INST427_W, INST427_H);
  draw_shape_line_428(INST428_X, INST428_Y, INST428_W, INST428_H);
  draw_shape_circle_429(INST429_X, INST429_Y, INST429_W, INST429_H);
  draw_shape_circle_430(INST430_X, INST430_Y, INST430_W, INST430_H);
  draw_shape_circle_431(INST431_X, INST431_Y, INST431_W, INST431_H);
  draw_shape_line_432(INST432_X, INST432_Y, INST432_W, INST432_H);
  draw_shape_circle_433(INST433_X, INST433_Y, INST433_W, INST433_H);
  draw_shape_circle_434(INST434_X, INST434_Y, INST434_W, INST434_H);
  draw_shape_circle_435(INST435_X, INST435_Y, INST435_W, INST435_H);
  draw_shape_line_436(INST436_X, INST436_Y, INST436_W, INST436_H);
  draw_shape_circle_437(INST437_X, INST437_Y, INST437_W, INST437_H);
  draw_shape_circle_438(INST438_X, INST438_Y, INST438_W, INST438_H);
  draw_shape_circle_439(INST439_X, INST439_Y, INST439_W, INST439_H);
  draw_shape_line_440(INST440_X, INST440_Y, INST440_W, INST440_H);
  draw_shape_circle_441(INST441_X, INST441_Y, INST441_W, INST441_H);
  draw_shape_circle_442(INST442_X, INST442_Y, INST442_W, INST442_H);
  draw_shape_circle_443(INST443_X, INST443_Y, INST443_W, INST443_H);
  draw_shape_line_444(INST444_X, INST444_Y, INST444_W, INST444_H);
  draw_shape_circle_445(INST445_X, INST445_Y, INST445_W, INST445_H);
  draw_shape_circle_446(INST446_X, INST446_Y, INST446_W, INST446_H);
  draw_shape_circle_447(INST447_X, INST447_Y, INST447_W, INST447_H);
  draw_shape_line_448(INST448_X, INST448_Y, INST448_W, INST448_H);
  draw_attitude_sphere_449(INST449_X, INST449_Y, INST449_W, INST449_H);
  draw_shape_line_450(INST450_X, INST450_Y, INST450_W, INST450_H);
  draw_shape_line_451(INST451_X, INST451_Y, INST451_W, INST451_H);
  draw_shape_line_452(INST452_X, INST452_Y, INST452_W, INST452_H);
  draw_shape_line_453(INST453_X, INST453_Y, INST453_W, INST453_H);
  draw_shape_line_454(INST454_X, INST454_Y, INST454_W, INST454_H);
  draw_shape_line_455(INST455_X, INST455_Y, INST455_W, INST455_H);
  draw_shape_line_456(INST456_X, INST456_Y, INST456_W, INST456_H);
  draw_shape_line_457(INST457_X, INST457_Y, INST457_W, INST457_H);
  draw_shape_circle_458(INST458_X, INST458_Y, INST458_W, INST458_H);
  draw_shape_circle_459(INST459_X, INST459_Y, INST459_W, INST459_H);
  draw_shape_circle_460(INST460_X, INST460_Y, INST460_W, INST460_H);
  draw_shape_circle_461(INST461_X, INST461_Y, INST461_W, INST461_H);
  draw_shape_line_462(INST462_X, INST462_Y, INST462_W, INST462_H);
  draw_shape_line_463(INST463_X, INST463_Y, INST463_W, INST463_H);
  draw_shape_line_464(INST464_X, INST464_Y, INST464_W, INST464_H);
  draw_shape_line_465(INST465_X, INST465_Y, INST465_W, INST465_H);
  draw_shape_line_466(INST466_X, INST466_Y, INST466_W, INST466_H);
  draw_shape_line_467(INST467_X, INST467_Y, INST467_W, INST467_H);
  draw_shape_line_468(INST468_X, INST468_Y, INST468_W, INST468_H);
  draw_shape_line_469(INST469_X, INST469_Y, INST469_W, INST469_H);
  draw_shape_line_470(INST470_X, INST470_Y, INST470_W, INST470_H);
  draw_shape_line_471(INST471_X, INST471_Y, INST471_W, INST471_H);
  draw_shape_circle_472(INST472_X, INST472_Y, INST472_W, INST472_H);
  draw_shape_circle_473(INST473_X, INST473_Y, INST473_W, INST473_H);
  draw_shape_circle_474(INST474_X, INST474_Y, INST474_W, INST474_H);
  draw_shape_circle_475(INST475_X, INST475_Y, INST475_W, INST475_H);
  draw_shape_circle_476(INST476_X, INST476_Y, INST476_W, INST476_H);
  draw_shape_circle_477(INST477_X, INST477_Y, INST477_W, INST477_H);
  draw_shape_circle_478(INST478_X, INST478_Y, INST478_W, INST478_H);
  draw_shape_line_479(INST479_X, INST479_Y, INST479_W, INST479_H);
  draw_shape_circle_480(INST480_X, INST480_Y, INST480_W, INST480_H);
  draw_shape_circle_481(INST481_X, INST481_Y, INST481_W, INST481_H);
  draw_shape_circle_482(INST482_X, INST482_Y, INST482_W, INST482_H);
  draw_shape_line_483(INST483_X, INST483_Y, INST483_W, INST483_H);
  draw_shape_circle_484(INST484_X, INST484_Y, INST484_W, INST484_H);
  draw_shape_circle_485(INST485_X, INST485_Y, INST485_W, INST485_H);
  draw_shape_circle_486(INST486_X, INST486_Y, INST486_W, INST486_H);
  draw_shape_line_487(INST487_X, INST487_Y, INST487_W, INST487_H);
  draw_shape_circle_488(INST488_X, INST488_Y, INST488_W, INST488_H);
  draw_shape_circle_489(INST489_X, INST489_Y, INST489_W, INST489_H);
  draw_shape_circle_490(INST490_X, INST490_Y, INST490_W, INST490_H);
  draw_shape_line_491(INST491_X, INST491_Y, INST491_W, INST491_H);
  draw_compass_492(INST492_X, INST492_Y, INST492_W, INST492_H);
  draw_hud_frame_493(INST493_X, INST493_Y, INST493_W, INST493_H);
  draw_hud_frame_494(INST494_X, INST494_Y, INST494_W, INST494_H);
  draw_hud_frame_495(INST495_X, INST495_Y, INST495_W, INST495_H);
  draw_hud_frame_496(INST496_X, INST496_Y, INST496_W, INST496_H);
  draw_shape_circle_497(INST497_X, INST497_Y, INST497_W, INST497_H);
  draw_shape_circle_498(INST498_X, INST498_Y, INST498_W, INST498_H);
  draw_shape_circle_499(INST499_X, INST499_Y, INST499_W, INST499_H);
  draw_shape_line_500(INST500_X, INST500_Y, INST500_W, INST500_H);
  draw_shape_circle_501(INST501_X, INST501_Y, INST501_W, INST501_H);
  draw_shape_circle_502(INST502_X, INST502_Y, INST502_W, INST502_H);
  draw_shape_circle_503(INST503_X, INST503_Y, INST503_W, INST503_H);
  draw_shape_line_504(INST504_X, INST504_Y, INST504_W, INST504_H);
  draw_shape_circle_505(INST505_X, INST505_Y, INST505_W, INST505_H);
  draw_shape_circle_506(INST506_X, INST506_Y, INST506_W, INST506_H);
  draw_shape_circle_507(INST507_X, INST507_Y, INST507_W, INST507_H);
  draw_shape_line_508(INST508_X, INST508_Y, INST508_W, INST508_H);
  draw_shape_circle_509(INST509_X, INST509_Y, INST509_W, INST509_H);
  draw_shape_circle_510(INST510_X, INST510_Y, INST510_W, INST510_H);
  draw_shape_circle_511(INST511_X, INST511_Y, INST511_W, INST511_H);
  draw_shape_line_512(INST512_X, INST512_Y, INST512_W, INST512_H);
  draw_hud_frame_513(INST513_X, INST513_Y, INST513_W, INST513_H);
  draw_hud_frame_514(INST514_X, INST514_Y, INST514_W, INST514_H);
  draw_hud_frame_515(INST515_X, INST515_Y, INST515_W, INST515_H);
  draw_hud_frame_516(INST516_X, INST516_Y, INST516_W, INST516_H);
  draw_shape_circle_517(INST517_X, INST517_Y, INST517_W, INST517_H);
  draw_shape_circle_518(INST518_X, INST518_Y, INST518_W, INST518_H);
  draw_shape_circle_519(INST519_X, INST519_Y, INST519_W, INST519_H);
  draw_shape_line_520(INST520_X, INST520_Y, INST520_W, INST520_H);
  draw_shape_circle_521(INST521_X, INST521_Y, INST521_W, INST521_H);
  draw_shape_circle_522(INST522_X, INST522_Y, INST522_W, INST522_H);
  draw_shape_circle_523(INST523_X, INST523_Y, INST523_W, INST523_H);
  draw_shape_line_524(INST524_X, INST524_Y, INST524_W, INST524_H);
  draw_shape_circle_525(INST525_X, INST525_Y, INST525_W, INST525_H);
  draw_shape_circle_526(INST526_X, INST526_Y, INST526_W, INST526_H);
  draw_shape_circle_527(INST527_X, INST527_Y, INST527_W, INST527_H);
  draw_shape_line_528(INST528_X, INST528_Y, INST528_W, INST528_H);
  draw_shape_circle_529(INST529_X, INST529_Y, INST529_W, INST529_H);
  draw_shape_circle_530(INST530_X, INST530_Y, INST530_W, INST530_H);
  draw_shape_circle_531(INST531_X, INST531_Y, INST531_W, INST531_H);
  draw_shape_line_532(INST532_X, INST532_Y, INST532_W, INST532_H);
  draw_static_text_533(INST533_X, INST533_Y, INST533_W, INST533_H);
  draw_shape_rectangle_534(INST534_X, INST534_Y, INST534_W, INST534_H);
  draw_shape_rectangle_535(INST535_X, INST535_Y, INST535_W, INST535_H);
  draw_shape_rectangle_536(INST536_X, INST536_Y, INST536_W, INST536_H);
  draw_text_value_537(INST537_X, INST537_Y, INST537_W, INST537_H);
  draw_static_text_538(INST538_X, INST538_Y, INST538_W, INST538_H);
  draw_shape_rectangle_539(INST539_X, INST539_Y, INST539_W, INST539_H);
  draw_shape_rectangle_540(INST540_X, INST540_Y, INST540_W, INST540_H);
  draw_shape_rectangle_541(INST541_X, INST541_Y, INST541_W, INST541_H);
  draw_text_value_542(INST542_X, INST542_Y, INST542_W, INST542_H);
  draw_shape_circle_543(INST543_X, INST543_Y, INST543_W, INST543_H);
  draw_shape_circle_544(INST544_X, INST544_Y, INST544_W, INST544_H);
  draw_shape_circle_545(INST545_X, INST545_Y, INST545_W, INST545_H);
  draw_indicator_546(INST546_X, INST546_Y, INST546_W, INST546_H);
  draw_shape_oval_547(INST547_X, INST547_Y, INST547_W, INST547_H);
  draw_static_text_548(INST548_X, INST548_Y, INST548_W, INST548_H);
  draw_shape_circle_549(INST549_X, INST549_Y, INST549_W, INST549_H);
  draw_shape_circle_550(INST550_X, INST550_Y, INST550_W, INST550_H);
  draw_shape_circle_551(INST551_X, INST551_Y, INST551_W, INST551_H);
  draw_indicator_552(INST552_X, INST552_Y, INST552_W, INST552_H);
  draw_shape_oval_553(INST553_X, INST553_Y, INST553_W, INST553_H);
  draw_static_text_554(INST554_X, INST554_Y, INST554_W, INST554_H);
  draw_shape_circle_555(INST555_X, INST555_Y, INST555_W, INST555_H);
  draw_shape_circle_556(INST556_X, INST556_Y, INST556_W, INST556_H);
  draw_shape_circle_557(INST557_X, INST557_Y, INST557_W, INST557_H);
  draw_indicator_558(INST558_X, INST558_Y, INST558_W, INST558_H);
  draw_shape_oval_559(INST559_X, INST559_Y, INST559_W, INST559_H);
  draw_static_text_560(INST560_X, INST560_Y, INST560_W, INST560_H);
  draw_shape_circle_561(INST561_X, INST561_Y, INST561_W, INST561_H);
  draw_shape_circle_562(INST562_X, INST562_Y, INST562_W, INST562_H);
  draw_shape_circle_563(INST563_X, INST563_Y, INST563_W, INST563_H);
  draw_indicator_564(INST564_X, INST564_Y, INST564_W, INST564_H);
  draw_shape_oval_565(INST565_X, INST565_Y, INST565_W, INST565_H);
  draw_static_text_566(INST566_X, INST566_Y, INST566_W, INST566_H);
  draw_mode_indicator_567(INST567_X, INST567_Y, INST567_W, INST567_H);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #18:  ----
void draw_shape_line_12(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #19:  ----
void draw_shape_line_13(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #20:  ----
void draw_shape_line_14(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #21:  ----
void draw_shape_line_15(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #22:  ----
void draw_shape_line_16(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #23:  ----
void draw_shape_line_17(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #24:  ----
void draw_shape_line_18(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #25:  ----
void draw_shape_line_19(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #26:  ----
void draw_shape_line_20(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #27:  ----
void draw_shape_line_21(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #28:  ----
void draw_shape_line_22(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #29:  ----
void draw_shape_line_23(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #30:  ----
void draw_shape_line_24(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #31:  ----
void draw_shape_line_25(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #32:  ----
void draw_shape_line_26(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #33:  ----
void draw_shape_line_27(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #34:  ----
void draw_shape_line_28(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #35:  ----
void draw_shape_line_29(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #36:  ----
void draw_shape_line_30(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #37:  ----
void draw_shape_line_31(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #38:  ----
void draw_shape_line_32(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #39:  ----
void draw_shape_line_33(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #40:  ----
void draw_shape_line_34(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #41:  ----
void draw_shape_line_35(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #42:  ----
void draw_shape_line_36(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #43:  ----
void draw_shape_line_37(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #44:  ----
void draw_shape_line_38(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #45:  ----
void draw_shape_line_39(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #46:  ----
void draw_shape_line_40(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #47:  ----
void draw_shape_line_41(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #48:  ----
void draw_shape_line_42(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #49:  ----
void draw_shape_line_43(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #50:  ----
void draw_shape_line_44(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #51:  ----
void draw_shape_line_45(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #52:  ----
void draw_shape_line_46(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #53:  ----
void draw_shape_line_47(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #54:  ----
void draw_shape_line_48(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #55:  ----
void draw_shape_line_49(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #56:  ----
void draw_shape_line_50(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #57:  ----
void draw_shape_line_51(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #58:  ----
void draw_shape_line_52(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #59:  ----
void draw_shape_line_53(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #60:  ----
void draw_shape_line_54(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #61:  ----
void draw_shape_line_55(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #62:  ----
void draw_shape_line_56(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #63:  ----
void draw_shape_line_57(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #64:  ----
void draw_shape_line_58(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #65:  ----
void draw_shape_line_59(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #66:  ----
void draw_shape_line_60(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #67:  ----
void draw_shape_line_61(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #68:  ----
void draw_shape_line_62(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #69:  ----
void draw_shape_line_63(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #70:  ----
void draw_shape_line_64(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #71:  ----
void draw_shape_line_65(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #72:  ----
void draw_shape_line_66(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #73:  ----
void draw_shape_line_67(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #74:  ----
void draw_shape_line_68(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #75:  ----
void draw_shape_line_69(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #76:  ----
void draw_shape_line_70(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #77:  ----
void draw_shape_line_71(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #78:  ----
void draw_shape_line_72(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #79:  ----
void draw_shape_line_73(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #80:  ----
void draw_shape_line_74(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #81:  ----
void draw_shape_line_75(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #82:  ----
void draw_shape_line_76(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #83:  ----
void draw_shape_line_77(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #84:  ----
void draw_shape_line_78(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #85:  ----
void draw_shape_line_79(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #86:  ----
void draw_shape_line_80(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #87:  ----
void draw_shape_line_81(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #88:  ----
void draw_shape_line_82(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #89:  ----
void draw_shape_line_83(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #90:  ----
void draw_shape_line_84(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #91:  ----
void draw_shape_line_85(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #92:  ----
void draw_shape_line_86(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #93:  ----
void draw_shape_line_87(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #94:  ----
void draw_shape_line_88(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #95:  ----
void draw_shape_line_89(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #96:  ----
void draw_shape_line_90(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #97:  ----
void draw_shape_line_91(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #98:  ----
void draw_shape_line_92(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #99:  ----
void draw_shape_line_93(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #100:  ----
void draw_shape_line_94(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #101:  ----
void draw_shape_line_95(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #102:  ----
void draw_shape_line_96(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #103:  ----
void draw_shape_line_97(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #104:  ----
void draw_shape_line_98(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #105:  ----
void draw_shape_line_99(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #106:  ----
void draw_shape_line_100(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #107:  ----
void draw_shape_line_101(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #108:  ----
void draw_shape_line_102(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #109:  ----
void draw_shape_line_103(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #110:  ----
void draw_shape_line_104(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #111:  ----
void draw_shape_line_105(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #112:  ----
void draw_shape_line_106(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #113:  ----
void draw_shape_line_107(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #114:  ----
void draw_shape_line_108(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #115:  ----
void draw_shape_line_109(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #116:  ----
void draw_shape_line_110(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #117:  ----
void draw_shape_line_111(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #118:  ----
void draw_shape_line_112(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #119:  ----
void draw_shape_line_113(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #120:  ----
void draw_shape_line_114(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #121:  ----
void draw_shape_line_115(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #122:  ----
void draw_shape_line_116(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #123:  ----
void draw_shape_line_117(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #124:  ----
void draw_shape_line_118(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #125:  ----
void draw_shape_line_119(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #126:  ----
void draw_shape_line_120(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #127:  ----
void draw_shape_line_121(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #128:  ----
void draw_shape_line_122(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #129:  ----
void draw_shape_line_123(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #130:  ----
void draw_shape_line_124(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #131:  ----
void draw_shape_line_125(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #132:  ----
void draw_shape_line_126(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #133:  ----
void draw_shape_line_127(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #134:  ----
void draw_shape_line_128(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #135:  ----
void draw_shape_line_129(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #136:  ----
void draw_shape_line_130(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #137:  ----
void draw_shape_line_131(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #138:  ----
void draw_shape_line_132(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #139:  ----
void draw_shape_line_133(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #140:  ----
void draw_shape_line_134(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #141:  ----
void draw_shape_line_135(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #142:  ----
void draw_shape_line_136(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #143:  ----
void draw_shape_line_137(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x84;
  uint16_t ladderColor= 0x84;
  uint16_t ladderColorUp   = 0x84;
  uint16_t ladderColorDown = 0x84;
  uint16_t ladderLineColorUp   = 0x84;
  uint16_t ladderLineColorDown = 0x84;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x84;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #144:  ----
void draw_shape_line_138(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #145:  ----
void draw_shape_line_139(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #146:  ----
void draw_shape_line_140(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #147:  ----
void draw_shape_line_141(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #148:  ----
void draw_shape_line_142(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #149:  ----
void draw_shape_line_143(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #150:  ----
void draw_shape_line_144(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #151:  ----
void draw_shape_line_145(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #152:  ----
void draw_shape_line_146(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.5000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #153:  ----
void draw_shape_line_147(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #154:  ----
void draw_shape_line_148(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #155:  ----
void draw_shape_line_149(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.2500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #156:  ----
void draw_shape_line_150(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-line #157:  ----
void draw_shape_line_151(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #158:  ----
void draw_shape_line_152(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x64;
  uint16_t ladderColor= 0x64;
  uint16_t ladderColorUp   = 0x64;
  uint16_t ladderColorDown = 0x64;
  uint16_t ladderLineColorUp   = 0x64;
  uint16_t ladderLineColorDown = 0x64;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x64;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #159:  ----
void draw_shape_line_153(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.2500f, 1, lnColor);
}

// ---- shape-line #160:  ----
void draw_shape_line_154(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #161:  ----
void draw_shape_line_155(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #162:  ----
void draw_shape_line_156(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #163:  ----
void draw_shape_line_157(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #164:  ----
void draw_shape_line_158(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x40;
  uint16_t ladderColor= 0x40;
  uint16_t ladderColorUp   = 0x40;
  uint16_t ladderColorDown = 0x40;
  uint16_t ladderLineColorUp   = 0x40;
  uint16_t ladderLineColorDown = 0x40;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x40;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #165:  ----
void draw_shape_circle_159(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x00;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD5;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #169:  ----
void draw_shape_line_163(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #170:  ----
void draw_shape_line_164(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #171:  ----
void draw_shape_line_165(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #172:  ----
void draw_shape_line_166(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #173:  ----
void draw_shape_line_167(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #174:  ----
void draw_shape_line_168(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #175:  ----
void draw_shape_line_169(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #176:  ----
void draw_shape_line_170(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #177:  ----
void draw_shape_line_171(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #178:  ----
void draw_shape_line_172(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #179:  ----
void draw_shape_circle_173(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #186:  ----
void draw_shape_line_180(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #187:  ----
void draw_shape_circle_181(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #188:  ----
void draw_shape_circle_182(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #190:  ----
void draw_shape_line_184(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #191:  ----
void draw_shape_circle_185(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #192:  ----
void draw_shape_circle_186(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #194:  ----
void draw_shape_line_188(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #195:  ----
void draw_shape_circle_189(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #196:  ----
void draw_shape_circle_190(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #197:  ----
void draw_shape_circle_191(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #198:  ----
void draw_shape_line_192(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #199:  ----
void draw_shape_circle_193(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #200:  ----
void draw_shape_circle_194(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #203:  ----
void draw_shape_circle_197(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #206:  ----
void draw_shape_line_200(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-line #207:  ----
void draw_shape_line_201(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #208:  ----
void draw_shape_line_202(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #209:  ----
void draw_shape_line_203(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #210:  ----
void draw_shape_line_204(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #211:  ----
void draw_shape_line_205(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #212:  ----
void draw_shape_line_206(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #213:  ----
void draw_shape_line_207(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #214:  ----
void draw_shape_line_208(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xCC;
  uint16_t ladderColor= 0xCC;
  uint16_t ladderColorUp   = 0xCC;
  uint16_t ladderColorDown = 0xCC;
  uint16_t ladderLineColorUp   = 0xCC;
  uint16_t ladderLineColorDown = 0xCC;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xCC;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.2500f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #215:  ----
void draw_shape_line_209(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #216:  ----
void draw_shape_line_210(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #217:  ----
void draw_shape_line_211(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #218:  ----
void draw_shape_line_212(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #219:  ----
void draw_shape_line_213(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #220:  ----
void draw_shape_line_214(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #221:  ----
void draw_static_text_215(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("KM/H", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #222: VFR_HUD.groundspeed ----
void draw_dial_216(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x20;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x20;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
  uint16_t minorTickColor = 0x20;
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
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #223: VFR_HUD.groundspeed ----
void draw_dial_217(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x00;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0x00;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #224: VFR_HUD.groundspeed ----
void draw_dial_218(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x80;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0x80;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #225: VFR_HUD.groundspeed ----
void draw_dial_219(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xA0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0xA0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #226:  ----
void draw_shape_circle_220(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xDA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #227:  ----
void draw_shape_line_221(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #228:  ----
void draw_shape_line_222(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #229:  ----
void draw_shape_line_223(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #230:  ----
void draw_shape_line_224(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #231:  ----
void draw_shape_line_225(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #232:  ----
void draw_shape_line_226(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #233:  ----
void draw_shape_line_227(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #234:  ----
void draw_shape_line_228(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #235:  ----
void draw_shape_circle_229(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x00;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #236:  ----
void draw_shape_circle_230(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #237:  ----
void draw_shape_circle_231(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #238:  ----
void draw_shape_circle_232(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD5;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #239:  ----
void draw_shape_line_233(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #240:  ----
void draw_shape_line_234(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #241:  ----
void draw_shape_line_235(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #242:  ----
void draw_shape_line_236(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #243:  ----
void draw_shape_line_237(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #244:  ----
void draw_shape_line_238(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #245:  ----
void draw_shape_line_239(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #246:  ----
void draw_shape_line_240(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #247:  ----
void draw_shape_line_241(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #248:  ----
void draw_shape_line_242(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #249:  ----
void draw_shape_circle_243(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #251:  ----
void draw_shape_circle_245(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #252:  ----
void draw_shape_circle_246(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #253:  ----
void draw_shape_circle_247(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #257:  ----
void draw_shape_circle_251(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #261:  ----
void draw_shape_circle_255(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #265:  ----
void draw_shape_circle_259(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #269:  ----
void draw_shape_circle_263(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #270:  ----
void draw_shape_circle_264(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #271:  ----
void draw_shape_circle_265(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #272:  ----
void draw_shape_line_266(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #273:  ----
void draw_shape_circle_267(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #274:  ----
void draw_shape_circle_268(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #275:  ----
void draw_shape_circle_269(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #276:  ----
void draw_shape_line_270(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- altimeter-dial #277: GLOBAL_POSITION_INT.relative_alt ----
void draw_altimeter_dial_271(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x20;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x20;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;
  uint16_t digColor   = 0x20;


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
  uint16_t minorTickColor = 0x20;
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
  altHand(1000.0f, fmaxf(10.0f, r*0.42f), 0.0f, 3, 0xA0);
  altHand(100.0f, fmaxf(14.0f, r*0.64f), 0.0f, 2, 0x60);
  altHand(10.0f, r-10.0f, r*0.12f, 1, 0x20);
  if (showHub) { int hr = constrain((int)(r*0.16f), 3, 5); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hr, hubColor); if (0xA0 != C_TRANSPARENT) GFX.drawCircle(cx, cy, hr, 0xA0); }
  if (showDigital) { char dbuf[16]; snprintf(dbuf, sizeof(dbuf), "%ld %s", lroundf(altitude), "m"); if (isnan(altRaw)) strcpy(dbuf, "--"); drawTxt(dbuf, r*0.14f, cx, cy + r*0.55f, 1, 1, digColor, C_TRANSPARENT, 3, 2); }
}

// ---- static-text #278:  ----
void draw_static_text_272(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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

// ---- shape-line #279:  ----
void draw_shape_line_273(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #280:  ----
void draw_shape_line_274(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #281:  ----
void draw_shape_line_275(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #282:  ----
void draw_shape_line_276(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #283:  ----
void draw_shape_line_277(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #284:  ----
void draw_shape_line_278(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #285:  ----
void draw_shape_line_279(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #286:  ----
void draw_shape_line_280(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #287:  ----
void draw_shape_circle_281(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x00;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD5;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #291:  ----
void draw_shape_line_285(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #292:  ----
void draw_shape_line_286(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #293:  ----
void draw_shape_line_287(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #294:  ----
void draw_shape_line_288(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #295:  ----
void draw_shape_line_289(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #296:  ----
void draw_shape_line_290(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #297:  ----
void draw_shape_line_291(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #298:  ----
void draw_shape_line_292(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #299:  ----
void draw_shape_line_293(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #300:  ----
void draw_shape_line_294(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #301:  ----
void draw_shape_circle_295(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #302:  ----
void draw_shape_circle_296(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #303:  ----
void draw_shape_circle_297(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #304:  ----
void draw_shape_circle_298(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #307:  ----
void draw_shape_circle_301(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #308:  ----
void draw_shape_line_302(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #309:  ----
void draw_shape_circle_303(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #310:  ----
void draw_shape_circle_304(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #311:  ----
void draw_shape_circle_305(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #312:  ----
void draw_shape_line_306(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #313:  ----
void draw_shape_circle_307(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #314:  ----
void draw_shape_circle_308(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #315:  ----
void draw_shape_circle_309(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #316:  ----
void draw_shape_line_310(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #317:  ----
void draw_shape_circle_311(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #318:  ----
void draw_shape_circle_312(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #319:  ----
void draw_shape_circle_313(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #320:  ----
void draw_shape_line_314(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #321:  ----
void draw_shape_circle_315(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #322:  ----
void draw_shape_circle_316(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #324:  ----
void draw_shape_line_318(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #325:  ----
void draw_shape_circle_319(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #328:  ----
void draw_shape_line_322(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #329:  ----
void draw_shape_line_323(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #330:  ----
void draw_shape_line_324(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #331:  ----
void draw_shape_line_325(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #332:  ----
void draw_shape_line_326(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #333:  ----
void draw_shape_line_327(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #334:  ----
void draw_shape_line_328(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xC0;
  uint16_t ladderColor= 0xC0;
  uint16_t ladderColorUp   = 0xC0;
  uint16_t ladderColorDown = 0xC0;
  uint16_t ladderLineColorUp   = 0xC0;
  uint16_t ladderLineColorDown = 0xC0;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xC0;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #335:  ----
void draw_static_text_329(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("POWER", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- dial #336: VFR_HUD.throttle ----
void draw_dial_330(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x20;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x20;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
  uint16_t minorTickColor = 0x20;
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
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #337: VFR_HUD.throttle ----
void draw_dial_331(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x00;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0x00;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #338: VFR_HUD.throttle ----
void draw_dial_332(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x80;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0x80;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #339: VFR_HUD.throttle ----
void draw_dial_333(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xA0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0xA0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #340:  ----
void draw_shape_circle_334(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xDA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #341:  ----
void draw_shape_line_335(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #342:  ----
void draw_shape_line_336(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #343:  ----
void draw_shape_line_337(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #344:  ----
void draw_shape_line_338(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #345:  ----
void draw_shape_line_339(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #346:  ----
void draw_shape_line_340(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #347:  ----
void draw_shape_line_341(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #348:  ----
void draw_shape_line_342(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #349:  ----
void draw_shape_circle_343(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x00;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #350:  ----
void draw_shape_circle_344(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #351:  ----
void draw_shape_circle_345(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #352:  ----
void draw_shape_circle_346(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD5;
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #354:  ----
void draw_shape_line_348(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #355:  ----
void draw_shape_line_349(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #356:  ----
void draw_shape_line_350(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #357:  ----
void draw_shape_line_351(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #358:  ----
void draw_shape_line_352(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #359:  ----
void draw_shape_line_353(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #360:  ----
void draw_shape_line_354(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #361:  ----
void draw_shape_line_355(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #362:  ----
void draw_shape_line_356(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #363:  ----
void draw_shape_circle_357(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #364:  ----
void draw_shape_circle_358(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #365:  ----
void draw_shape_circle_359(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #366:  ----
void draw_shape_circle_360(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #367:  ----
void draw_shape_circle_361(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #368:  ----
void draw_shape_circle_362(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #369:  ----
void draw_shape_circle_363(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #370:  ----
void draw_shape_line_364(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #371:  ----
void draw_shape_circle_365(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #372:  ----
void draw_shape_circle_366(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #373:  ----
void draw_shape_circle_367(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #374:  ----
void draw_shape_line_368(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #375:  ----
void draw_shape_circle_369(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #376:  ----
void draw_shape_circle_370(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #377:  ----
void draw_shape_circle_371(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #378:  ----
void draw_shape_line_372(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #379:  ----
void draw_shape_circle_373(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #380:  ----
void draw_shape_circle_374(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #381:  ----
void draw_shape_circle_375(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #382:  ----
void draw_shape_line_376(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #383:  ----
void draw_shape_circle_377(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #384:  ----
void draw_shape_circle_378(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #385:  ----
void draw_shape_circle_379(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #386:  ----
void draw_shape_line_380(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #387:  ----
void draw_shape_circle_381(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #388:  ----
void draw_shape_circle_382(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #389:  ----
void draw_shape_circle_383(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #390:  ----
void draw_shape_line_384(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #391:  ----
void draw_static_text_385(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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

// ---- dial #392: VFR_HUD.climb ----
void draw_dial_386(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = C_TRANSPARENT;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x20;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = C_TRANSPARENT;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x20;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
  uint16_t minorTickColor = 0x20;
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
    if (showHub) { int hubR = max(3.0f, r*0.07f); if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #393: VFR_HUD.climb ----
void draw_dial_387(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x00;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0x00;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #394: VFR_HUD.climb ----
void draw_dial_388(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x80;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0x80;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- dial #395: VFR_HUD.climb ----
void draw_dial_389(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xA0;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = C_TRANSPARENT;
  uint16_t labelColor  = C_TRANSPARENT;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0xA0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0x5B;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = C_TRANSPARENT;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;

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
    if (showHub) { int hubR = 6; if (hubColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, hubR, hubColor); GFX.drawCircle(cx, cy, hubR, 0x8C); }
  }
  // Digital value + label + unit
  if (showValue) { char vbuf[16]; dtostrf(constrain(value,minV,maxV), 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--"); drawTxt(vbuf, r*0.2f, cx, cy + r*0.42f, 1, 1, color, valueBoxColor, 2, 2); }
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<2;bi++) GFX.drawCircle(cx, cy, r-bi, borderColor);
}

// ---- shape-circle #396:  ----
void draw_shape_circle_390(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xDA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #397:  ----
void draw_shape_line_391(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #398:  ----
void draw_shape_line_392(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #399:  ----
void draw_shape_line_393(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #400:  ----
void draw_shape_line_394(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #401:  ----
void draw_shape_line_395(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xB1;
  uint16_t ladderColor= 0xB1;
  uint16_t ladderColorUp   = 0xB1;
  uint16_t ladderColorDown = 0xB1;
  uint16_t ladderLineColorUp   = 0xB1;
  uint16_t ladderLineColorDown = 0xB1;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xB1;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #402:  ----
void draw_shape_line_396(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #403:  ----
void draw_shape_line_397(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #404:  ----
void draw_shape_line_398(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x68;
  uint16_t ladderColor= 0x68;
  uint16_t ladderColorUp   = 0x68;
  uint16_t ladderColorDown = 0x68;
  uint16_t ladderLineColorUp   = 0x68;
  uint16_t ladderLineColorDown = 0x68;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x68;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #405:  ----
void draw_shape_circle_399(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x00;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #406:  ----
void draw_shape_circle_400(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #407:  ----
void draw_shape_circle_401(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #408:  ----
void draw_shape_circle_402(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD5;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #409:  ----
void draw_shape_line_403(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #410:  ----
void draw_shape_line_404(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #411:  ----
void draw_shape_line_405(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #412:  ----
void draw_shape_line_406(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #413:  ----
void draw_shape_line_407(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #414:  ----
void draw_shape_line_408(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #415:  ----
void draw_shape_line_409(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #416:  ----
void draw_shape_line_410(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #417:  ----
void draw_shape_line_411(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #418:  ----
void draw_shape_line_412(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #419:  ----
void draw_shape_circle_413(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #420:  ----
void draw_shape_circle_414(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #421:  ----
void draw_shape_circle_415(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #422:  ----
void draw_shape_circle_416(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #423:  ----
void draw_shape_circle_417(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #424:  ----
void draw_shape_circle_418(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #425:  ----
void draw_shape_circle_419(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #426:  ----
void draw_shape_line_420(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #427:  ----
void draw_shape_circle_421(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #428:  ----
void draw_shape_circle_422(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #429:  ----
void draw_shape_circle_423(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #430:  ----
void draw_shape_line_424(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #431:  ----
void draw_shape_circle_425(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #432:  ----
void draw_shape_circle_426(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #433:  ----
void draw_shape_circle_427(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #434:  ----
void draw_shape_line_428(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #435:  ----
void draw_shape_circle_429(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #436:  ----
void draw_shape_circle_430(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #437:  ----
void draw_shape_circle_431(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #438:  ----
void draw_shape_line_432(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #439:  ----
void draw_shape_circle_433(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #440:  ----
void draw_shape_circle_434(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #441:  ----
void draw_shape_circle_435(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #442:  ----
void draw_shape_line_436(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #443:  ----
void draw_shape_circle_437(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #444:  ----
void draw_shape_circle_438(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #445:  ----
void draw_shape_circle_439(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #446:  ----
void draw_shape_line_440(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #447:  ----
void draw_shape_circle_441(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #448:  ----
void draw_shape_circle_442(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #449:  ----
void draw_shape_circle_443(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #450:  ----
void draw_shape_line_444(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #451:  ----
void draw_shape_circle_445(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #452:  ----
void draw_shape_circle_446(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #453:  ----
void draw_shape_circle_447(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #454:  ----
void draw_shape_line_448(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.5000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- attitude-sphere #455: ATTITUDE.roll ----
void draw_attitude_sphere_449(int x, int y, int w, int h) {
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
  uint16_t gndColor   = 0x88;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xE4;
  uint16_t northColor = 0xC0;

  ;

  // --- Attitude Sphere (sizes and shades are fixed at design time) ---
  float yaw = mav.heading, pitch = mav.pitch, roll = mav.roll;
  static const uint16_t PAL[72] = {0x04,0x29,0x29,0x4E,0x52,0x72,0x77,0x9B,0x9B,0x9B,0x9B,0x9B,0x00,0x20,0x20,0x44,0x44,0x64,0x64,0x88,0x88,0x88,0x88,0x88,0x28,0x49,0x6D,0x71,0x92,0x96,0xBA,0xDE,0xDF,0xDF,0xDF,0xDF,0x24,0x48,0x68,0x6C,0x8D,0x91,0xB1,0xD5,0xD5,0xD5,0xD5,0xD5,0x6D,0x92,0x92,0xB6,0xB6,0xDB,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x60,0x60,0x80,0x80,0xA0,0xA0,0xC0,0xC0,0xC0,0xC0,0xC0,0xC0};
  static const AttSphere S = {65, 73, 86, 0, 8, true, true, true,
    0xF9, 0x6C, 0xC0, 0xFF, 0xFA, 0x8C, 0xE4, 0xFF,
    8.0f, 0, 0};
  S.draw(x, y, w, h, yaw, pitch, roll, PAL);
}

// ---- shape-line #456:  ----
void draw_shape_line_450(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8D;
  uint16_t ladderColor= 0x8D;
  uint16_t ladderColorUp   = 0x8D;
  uint16_t ladderColorDown = 0x8D;
  uint16_t ladderLineColorUp   = 0x8D;
  uint16_t ladderLineColorDown = 0x8D;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #457:  ----
void draw_shape_line_451(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8D;
  uint16_t ladderColor= 0x8D;
  uint16_t ladderColorUp   = 0x8D;
  uint16_t ladderColorDown = 0x8D;
  uint16_t ladderLineColorUp   = 0x8D;
  uint16_t ladderLineColorDown = 0x8D;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #458:  ----
void draw_shape_line_452(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8D;
  uint16_t ladderColor= 0x8D;
  uint16_t ladderColorUp   = 0x8D;
  uint16_t ladderColorDown = 0x8D;
  uint16_t ladderLineColorUp   = 0x8D;
  uint16_t ladderLineColorDown = 0x8D;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #459:  ----
void draw_shape_line_453(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8D;
  uint16_t ladderColor= 0x8D;
  uint16_t ladderColorUp   = 0x8D;
  uint16_t ladderColorDown = 0x8D;
  uint16_t ladderLineColorUp   = 0x8D;
  uint16_t ladderLineColorDown = 0x8D;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #460:  ----
void draw_shape_line_454(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8D;
  uint16_t ladderColor= 0x8D;
  uint16_t ladderColorUp   = 0x8D;
  uint16_t ladderColorDown = 0x8D;
  uint16_t ladderLineColorUp   = 0x8D;
  uint16_t ladderLineColorDown = 0x8D;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8D;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #461:  ----
void draw_shape_line_455(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x44;
  uint16_t ladderColor= 0x44;
  uint16_t ladderColorUp   = 0x44;
  uint16_t ladderColorDown = 0x44;
  uint16_t ladderLineColorUp   = 0x44;
  uint16_t ladderLineColorDown = 0x44;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x44;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #462:  ----
void draw_shape_line_456(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x44;
  uint16_t ladderColor= 0x44;
  uint16_t ladderColorUp   = 0x44;
  uint16_t ladderColorDown = 0x44;
  uint16_t ladderLineColorUp   = 0x44;
  uint16_t ladderLineColorDown = 0x44;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x44;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #463:  ----
void draw_shape_line_457(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x44;
  uint16_t ladderColor= 0x44;
  uint16_t ladderColorUp   = 0x44;
  uint16_t ladderColorDown = 0x44;
  uint16_t ladderLineColorUp   = 0x44;
  uint16_t ladderLineColorDown = 0x44;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x44;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #464:  ----
void draw_shape_circle_458(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x00;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #465:  ----
void draw_shape_circle_459(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #466:  ----
void draw_shape_circle_460(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #467:  ----
void draw_shape_circle_461(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xD5;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #468:  ----
void draw_shape_line_462(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*0.7500f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #469:  ----
void draw_shape_line_463(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #470:  ----
void draw_shape_line_464(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #471:  ----
void draw_shape_line_465(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*1.0000f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #472:  ----
void draw_shape_line_466(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0xFF;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.7500f, x + w*1.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- shape-line #473:  ----
void draw_shape_line_467(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.7500f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #474:  ----
void draw_shape_line_468(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #475:  ----
void draw_shape_line_469(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #476:  ----
void draw_shape_line_470(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-line #477:  ----
void draw_shape_line_471(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x8C;
  uint16_t ladderColor= 0x8C;
  uint16_t ladderColorUp   = 0x8C;
  uint16_t ladderColorDown = 0x8C;
  uint16_t ladderLineColorUp   = 0x8C;
  uint16_t ladderLineColorDown = 0x8C;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x8C;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.7500f, 1, lnColor);
}

// ---- shape-circle #478:  ----
void draw_shape_circle_472(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #479:  ----
void draw_shape_circle_473(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #480:  ----
void draw_shape_circle_474(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x20;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #481:  ----
void draw_shape_circle_475(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #482:  ----
void draw_shape_circle_476(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #483:  ----
void draw_shape_circle_477(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #484:  ----
void draw_shape_circle_478(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #485:  ----
void draw_shape_line_479(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #486:  ----
void draw_shape_circle_480(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #487:  ----
void draw_shape_circle_481(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #488:  ----
void draw_shape_circle_482(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #489:  ----
void draw_shape_line_483(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #490:  ----
void draw_shape_circle_484(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #491:  ----
void draw_shape_circle_485(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #492:  ----
void draw_shape_circle_486(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #493:  ----
void draw_shape_line_487(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #494:  ----
void draw_shape_circle_488(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #495:  ----
void draw_shape_circle_489(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #496:  ----
void draw_shape_circle_490(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #497:  ----
void draw_shape_line_491(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.0000f, 1, lnColor);
}

// ---- compass #498: VFR_HUD.heading ----
void draw_compass_492(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xA0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x20;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x8C;
  uint16_t color      = 0xF0;
  uint16_t trackColor = C_TRANSPARENT;
  uint16_t boxBg      = 0xA0;
  uint16_t valueBoxColor = 0x04;
  uint16_t subTickColor = 0x20;
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;
  uint16_t northColor = 0xC0;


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
      int tLen = (major ? 6 : 3);
      int inner = (r - 2 - edgeDist) - tLen;
      GFX.drawLine(cx + rc*(r-2-edgeDist), cy + rs*(r-2-edgeDist),
                   cx + rc*inner, cy + rs*inner, tickColor);
    }
  }
  if (showLabels) {
    const char* cards[] = {"N","E","S","W"};
    uint16_t colors[] = {northColor, txtColor, txtColor, txtColor};
    float labelDist = 21.00f;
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
    drawTxt(hbuf, 8.00f, cx, cy + r*0.4f + (-14), 1, 1, txtColor, C_TRANSPARENT, 2, 2);
  }
}

// ---- hud-frame #499:  ----
void draw_hud_frame_493(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x00;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 170, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 170, y + 0, x + 175, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 175, y + 5, x + 175, y + 46, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 175, y + 46, x + 170, y + 51, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 170, y + 51, x + 5, y + 51, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 51, x + 0, y + 46, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 46, x + 0, y + 5, 1, hfLine);
}

// ---- hud-frame #500:  ----
void draw_hud_frame_494(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x68;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 170, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 170, y + 0, x + 175, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 175, y + 5, x + 175, y + 46, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 175, y + 46, x + 170, y + 51, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 170, y + 51, x + 5, y + 51, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 51, x + 0, y + 46, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 46, x + 0, y + 5, 1, hfLine);
}

// ---- hud-frame #501:  ----
void draw_hud_frame_495(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0xFA;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 169, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 169, y + 0, x + 174, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 174, y + 5, x + 174, y + 45, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 174, y + 45, x + 169, y + 50, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 169, y + 50, x + 5, y + 50, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 50, x + 0, y + 45, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 45, x + 0, y + 5, 1, hfLine);
}

// ---- hud-frame #502:  ----
void draw_hud_frame_496(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0xD5;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 168, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 168, y + 0, x + 173, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 173, y + 5, x + 173, y + 44, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 173, y + 44, x + 168, y + 49, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 168, y + 49, x + 5, y + 49, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 49, x + 0, y + 44, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 44, x + 0, y + 5, 1, hfLine);
}

// ---- shape-circle #503:  ----
void draw_shape_circle_497(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #504:  ----
void draw_shape_circle_498(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #505:  ----
void draw_shape_circle_499(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #506:  ----
void draw_shape_line_500(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #507:  ----
void draw_shape_circle_501(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #508:  ----
void draw_shape_circle_502(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #509:  ----
void draw_shape_circle_503(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #510:  ----
void draw_shape_line_504(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #511:  ----
void draw_shape_circle_505(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #512:  ----
void draw_shape_circle_506(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #513:  ----
void draw_shape_circle_507(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #514:  ----
void draw_shape_line_508(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*1.0000f, y + h*0.0000f, x + w*0.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #515:  ----
void draw_shape_circle_509(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #516:  ----
void draw_shape_circle_510(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #517:  ----
void draw_shape_circle_511(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #518:  ----
void draw_shape_line_512(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- hud-frame #519:  ----
void draw_hud_frame_513(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x00;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 170, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 170, y + 0, x + 175, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 175, y + 5, x + 175, y + 46, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 175, y + 46, x + 170, y + 51, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 170, y + 51, x + 5, y + 51, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 51, x + 0, y + 46, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 46, x + 0, y + 5, 1, hfLine);
}

// ---- hud-frame #520:  ----
void draw_hud_frame_514(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0x68;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 170, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 170, y + 0, x + 175, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 175, y + 5, x + 175, y + 46, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 175, y + 46, x + 170, y + 51, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 170, y + 51, x + 5, y + 51, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 51, x + 0, y + 46, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 46, x + 0, y + 5, 1, hfLine);
}

// ---- hud-frame #521:  ----
void draw_hud_frame_515(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0xFA;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 169, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 169, y + 0, x + 174, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 174, y + 5, x + 174, y + 45, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 174, y + 45, x + 169, y + 50, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 169, y + 50, x + 5, y + 50, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 50, x + 0, y + 45, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 45, x + 0, y + 5, 1, hfLine);
}

// ---- hud-frame #522:  ----
void draw_hud_frame_516(int x, int y, int w, int h) {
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
  uint16_t lineColor  = C_TRANSPARENT;
  uint16_t ladderColor= C_TRANSPARENT;
  uint16_t ladderColorUp   = C_TRANSPARENT;
  uint16_t ladderColorDown = C_TRANSPARENT;
  uint16_t ladderLineColorUp   = C_TRANSPARENT;
  uint16_t ladderLineColorDown = C_TRANSPARENT;
  uint16_t refColor   = 0xF0;


  // --- HUD Frame (lines only; geometry fixed at design time) ---
  uint16_t hfLine = C_TRANSPARENT;
  uint16_t hfAccent = C_TRANSPARENT;
  uint16_t hfInner = C_TRANSPARENT;
  uint16_t hfFill = 0xD5;
  if (hfFill != C_TRANSPARENT) {
    for (int yy = 0; yy < h; yy++) {
      int li = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      int ri = yy < 5 ? 5 - yy : (yy > h-1-5 ? yy - (h-1-5) : 0);
      if (w - li - ri > 0) GFX.drawFastHLine(x + li, y + yy, w - li - ri, hfFill);
    }
  }
  if (hfAccent != C_TRANSPARENT) thickLine(x + 0, y + 5, x + 5, y + 0, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 5, y + 0, x + 168, y + 0, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 168, y + 0, x + 173, y + 5, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 173, y + 5, x + 173, y + 44, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 173, y + 44, x + 168, y + 49, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 168, y + 49, x + 5, y + 49, 1, hfLine);
  if (hfAccent != C_TRANSPARENT) thickLine(x + 5, y + 49, x + 0, y + 44, 1, hfAccent);
  if (hfLine != C_TRANSPARENT) thickLine(x + 0, y + 44, x + 0, y + 5, 1, hfLine);
}

// ---- shape-circle #523:  ----
void draw_shape_circle_517(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #524:  ----
void draw_shape_circle_518(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #525:  ----
void draw_shape_circle_519(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #526:  ----
void draw_shape_line_520(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.5000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #527:  ----
void draw_shape_circle_521(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #528:  ----
void draw_shape_circle_522(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #529:  ----
void draw_shape_circle_523(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #530:  ----
void draw_shape_line_524(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- shape-circle #531:  ----
void draw_shape_circle_525(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #532:  ----
void draw_shape_circle_526(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #533:  ----
void draw_shape_circle_527(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #534:  ----
void draw_shape_line_528(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*1.0000f, y + h*0.5000f, 1, lnColor);
}

// ---- shape-circle #535:  ----
void draw_shape_circle_529(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x24;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #536:  ----
void draw_shape_circle_530(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xB1;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #537:  ----
void draw_shape_circle_531(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-line #538:  ----
void draw_shape_line_532(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0x24;
  uint16_t ladderColor= 0x24;
  uint16_t ladderColorUp   = 0x24;
  uint16_t ladderColorDown = 0x24;
  uint16_t ladderLineColorUp   = 0x24;
  uint16_t ladderLineColorDown = 0x24;
  uint16_t refColor   = 0xF0;


  // --- Decorative line ---
  // Redrawn every frame like the other decorative shapes - see the
  // note on shape-rectangle/circle/oval for why drawing it only once
  // would eventually make it disappear.
  uint16_t lnColor = 0x24;
  if (lnColor != C_TRANSPARENT) thickLine(x + w*0.0000f, y + h*0.0000f, x + w*0.0000f, y + h*1.0000f, 1, lnColor);
}

// ---- static-text #539:  ----
void draw_static_text_533(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("VOLTS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-rectangle #540:  ----
void draw_shape_rectangle_534(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #541:  ----
void draw_shape_rectangle_535(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #542:  ----
void draw_shape_rectangle_536(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- text-value #543: SYS_STATUS.voltage ----
void draw_text_value_537(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x20;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x20;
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


  // --- Text value ---
  float valRaw = mav.voltage, value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 1, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- static-text #544:  ----
void draw_static_text_538(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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

// ---- shape-rectangle #545:  ----
void draw_shape_rectangle_539(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #546:  ----
void draw_shape_rectangle_540(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- shape-rectangle #547:  ----
void draw_shape_rectangle_541(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative rectangle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  if (fillColor != C_TRANSPARENT) GFX.fillRect(x + 0, y + 0, w - 0, h - 0, fillColor);
  if (outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawRect(x+i, y+i, w - i*2, h - i*2, outlineColor);
}

// ---- text-value #548: HOME_DISTANCE ----
void draw_text_value_542(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0x20;
  uint16_t txtColor    = 0xFF;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
  uint16_t hubColor    = 0x29;
  uint16_t color      = 0x20;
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


  // --- Text value ---
  float valRaw = homeDistanceM(), value = nz(valRaw);
  ;
  char vbuf[24]; dtostrf(value, 1, 0, vbuf); if (isnan(valRaw)) strcpy(vbuf, "--");
  drawTxt(vbuf, 16.00f, cx, y + h - 2, 1, 2, color);
}

// ---- shape-circle #549:  ----
void draw_shape_circle_543(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #550:  ----
void draw_shape_circle_544(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #551:  ----
void draw_shape_circle_545(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #552:  ----
void draw_indicator_546(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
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

  ;

  // --- Indicator lamp ---
  float _val = mav.battery_remaining;
  bool _cond = !isnan(_val) && (_val < 25.0000f);
  uint16_t _indColor = _cond ? 0xE4 : 0x60;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- shape-oval #553:  ----
void draw_shape_oval_547(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative oval ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xF6;
  uint16_t outlineColor = C_TRANSPARENT;
  static const int16_t ROWS[5][2] = {{2,1},{-1,6},{-1,6},{-1,6},{2,1}};   // start and length of each row
  for (int i = 0; i < 5; i++) GFX.drawFastHLine(x + ROWS[i][0], y + 0 + i, ROWS[i][1], fillColor);
}

// ---- static-text #554:  ----
void draw_static_text_548(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("BATT", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-circle #555:  ----
void draw_shape_circle_549(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #556:  ----
void draw_shape_circle_550(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #557:  ----
void draw_shape_circle_551(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #558:  ----
void draw_indicator_552(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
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

  ;

  // --- Indicator lamp ---
  float _val = mav.rssi;
  bool _cond = !isnan(_val) && (_val < 40.0000f);
  uint16_t _indColor = _cond ? 0xF0 : 0x64;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- shape-oval #559:  ----
void draw_shape_oval_553(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative oval ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFE;
  uint16_t outlineColor = C_TRANSPARENT;
  static const int16_t ROWS[5][2] = {{2,1},{-1,6},{-1,6},{-1,6},{2,1}};   // start and length of each row
  for (int i = 0; i < 5; i++) GFX.drawFastHLine(x + ROWS[i][0], y + 0 + i, ROWS[i][1], fillColor);
}

// ---- static-text #560:  ----
void draw_static_text_554(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("LINK", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-circle #561:  ----
void draw_shape_circle_555(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #562:  ----
void draw_shape_circle_556(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #563:  ----
void draw_shape_circle_557(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #564:  ----
void draw_indicator_558(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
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

  ;

  // --- Indicator lamp ---
  float _val = mav.satellites;
  bool _cond = !isnan(_val) && (_val < 6.0000f);
  uint16_t _indColor = _cond ? 0xF8 : 0x68;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- shape-oval #565:  ----
void draw_shape_oval_559(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative oval ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFE;
  uint16_t outlineColor = C_TRANSPARENT;
  static const int16_t ROWS[5][2] = {{2,1},{-1,6},{-1,6},{-1,6},{2,1}};   // start and length of each row
  for (int i = 0; i < 5; i++) GFX.drawFastHLine(x + ROWS[i][0], y + 0 + i, ROWS[i][1], fillColor);
}

// ---- static-text #566:  ----
void draw_static_text_560(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("GPS", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- shape-circle #567:  ----
void draw_shape_circle_561(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x48;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #568:  ----
void draw_shape_circle_562(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xFA;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- shape-circle #569:  ----
void draw_shape_circle_563(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative circle ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0x68;
  uint16_t outlineColor = C_TRANSPARENT;
  float scR = min(w,h)/2.0f - 0/2.0f;
  if (fillColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, max(0.0f, scR - 0/2.0f), fillColor);
  if (0 > 0 && outlineColor != C_TRANSPARENT) for (int i=0;i<0;i++) GFX.drawCircle(cx, cy, scR - i, outlineColor);
}

// ---- indicator #570:  ----
void draw_indicator_564(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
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

  ;

  // --- Indicator lamp ---
  float _val = mav.relAlt;
  bool _cond = !isnan(_val) && (_val > 120.0000f);
  uint16_t _indColor = _cond ? 0x33 : 0x05;
  int indR = min(w,h)/2 - 1;   // -1: a circle of radius r is 2r+1 pixels wide
  if (_indColor != C_TRANSPARENT) GFX.fillCircle(cx, cy, indR, _indColor);
}

// ---- shape-oval #571:  ----
void draw_shape_oval_565(int x, int y, int w, int h) {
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
  uint16_t lineColor  = 0xFF;
  uint16_t ladderColor= 0xFF;
  uint16_t ladderColorUp   = 0xFF;
  uint16_t ladderColorDown = 0xFF;
  uint16_t ladderLineColorUp   = 0xFF;
  uint16_t ladderLineColorDown = 0xFF;
  uint16_t refColor   = 0xF0;


  // --- Decorative oval ---
  // Redrawn every frame like everything else - drawing it only once
  // meant anything else redrawing its screen area later (another
  // instrument's normal per-frame redraw, a full clear, etc.) would
  // permanently erase it, since nothing was ever set up to redraw it.
  uint16_t fillColor = 0xBF;
  uint16_t outlineColor = C_TRANSPARENT;
  static const int16_t ROWS[5][2] = {{2,1},{-1,6},{-1,6},{-1,6},{2,1}};   // start and length of each row
  for (int i = 0; i < 5; i++) GFX.drawFastHLine(x + ROWS[i][0], y + 0 + i, ROWS[i][1], fillColor);
}

// ---- static-text #572:  ----
void draw_static_text_566(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  drawTxt("HIGH", 8.00f, cx, cy, 1, 1, txtColor);
}

// ---- mode-indicator #573: HEARTBEAT.custom_mode ----
void draw_mode_indicator_567(int x, int y, int w, int h) {
  int cx = x + w/2, cy = y + h/2;
  int r  = min(w, h)/2 - 2;
  float rot = 0;
  // Colors (RGB565)
  uint16_t bgColor     = C_TRANSPARENT;
  uint16_t borderColor = C_TRANSPARENT;
  uint16_t ptrColor    = 0xF0;
  uint16_t txtColor    = 0x20;
  uint16_t tickColor   = 0x72;
  uint16_t labelColor  = 0x20;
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
  ;
  if (borderColor != C_TRANSPARENT) for (int bi=0;bi<0;bi++) GFX.drawRect(x+bi, y+bi, w-2*bi, h-2*bi, borderColor);
  drawTxt(modeName, 8.00f, cx, cy, 1, 1, txtColor);
}


// ============================================================
// End of generated code - AvionixForge
// ============================================================
