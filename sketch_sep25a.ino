#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <Preferences.h>

// ---------------- Display + Touch ----------------
TFT_eSPI tft = TFT_eSPI();

// Touch pins for CYD (matches your working code)
#define XPT2046_IRQ 36
#define XPT2046_MOSI 32
#define XPT2046_MISO 39
#define XPT2046_CLK 25
#define XPT2046_CS 33

SPIClass touchscreenSPI = SPIClass(VSPI);
XPT2046_Touchscreen ts(XPT2046_CS, XPT2046_IRQ);

// ---------------- Helpers ----------------
struct Rect {
  int x, y, w, h;
  bool contains(int px, int py) {
    return (px >= x && px <= x + w && py >= y && py <= y + h);
  }
};

// Big number type: mantissa * 10^exp
struct BigNum {
  double m; // mantissa
  int e;    // exponent

  BigNum(double mm = 0, int ee = 0) {
    m = mm; e = ee;
    normalize();
  }

  void normalize() {
    while (m >= 10.0) { m /= 10.0; e++; }
    while (m > 0 && m < 1.0) { m *= 10.0; e--; }
  }

  BigNum operator+(const BigNum &o) const {
    if (m == 0) return o;
    if (o.m == 0) return *this;
    if (e > o.e + 6) return *this;
    if (o.e > e + 6) return o;
    int diff = e - o.e;
    if (diff >= 0) return BigNum(m + o.m / pow(10, diff), e);
    else return BigNum(o.m + m / pow(10, -diff), o.e);
  }

  BigNum& operator+=(const BigNum &o) { *this = *this + o; return *this; }

  BigNum operator*(double k) const {
    return BigNum(m * k, e);
  }

  bool ge(const BigNum &o) const { // >=
    if (e != o.e) return e > o.e;
    return m >= o.m;
  }

  String str() const {
    if (e < 6) return String((long)(m * pow(10, e)));
    char buf[20];
    snprintf(buf, sizeof(buf), "%.2fe%d", m, e);
    return String(buf);
  }
};

// ---------------- Game State ----------------
Preferences prefs;

BigNum cookies(0,0);
BigNum totalCookies(0,0);
BigNum cookiesPerClick(1,0);
BigNum cookiesPerSecond(0,0);

struct Generator {
  const char* name;
  BigNum baseCost;
  double costMult;
  BigNum cps;
  int qty;
  Rect rect;
} gens[] = {
  {"Cursor", BigNum(1,1), 1.15, BigNum(1,0), 0},
  {"Grandma", BigNum(1,2), 1.15, BigNum(10,0), 0},
  {"Farm",    BigNum(5,2), 1.15, BigNum(80,0), 0},
  {"Factory", BigNum(1,3), 1.15, BigNum(400,0), 0},
};
const int NUM_GENERATORS = sizeof(gens)/sizeof(gens[0]);

struct Upgrade {
  const char* name;
  BigNum cost;
  double multiplier;
  bool bought;
  Rect rect;
} clickUpgs[] = {
  {"Double Click", BigNum(5,2), 2.0, false},
  {"Quad Click",   BigNum(2,3), 2.0, false},
};
const int NUM_UPGRADES = sizeof(clickUpgs)/sizeof(clickUpgs[0]);

Rect cookieBtn = {110, 60, 100, 100};

// ---------------- Save & Load ----------------
void saveGame() {
  prefs.begin("cookie", false);

  auto store = [&](const char* key, const BigNum &b) {
    uint32_t mantInt = (uint32_t)(b.m * 1000000.0 + 0.5);
    prefs.putUInt((String(key) + "m").c_str(), mantInt);
    prefs.putInt((String(key) + "e").c_str(), b.e);
  };

  store("cookies", cookies);
  store("total", totalCookies);
  store("cpc", cookiesPerClick);
  store("cps", cookiesPerSecond);

  // generators
  for (int i = 0; i < NUM_GENERATORS; i++) {
    String key = "gq" + String(i);
    prefs.putUInt(key.c_str(), gens[i].qty);
  }

  // upgrades
  for (int i = 0; i < NUM_UPGRADES; i++) {
    String key = "cu" + String(i);
    prefs.putBool(key.c_str(), clickUpgs[i].bought);
  }

  prefs.end();
 tft.fillRect(0, 0, tft.width(), 20, TFT_LIGHTGREY);
  tft.setTextColor(TFT_BLACK, TFT_LIGHTGREY);
  tft.drawString("Saved!",4,4);
}

void loadGame() {
  prefs.begin("cookie", true);

  auto load = [&](const char* key, BigNum &b) {
    String mKey = String(key) + "m";
    String eKey = String(key) + "e";
    if (prefs.isKey(mKey.c_str()) && prefs.isKey(eKey.c_str())) {
      uint32_t mantInt = prefs.getUInt(mKey.c_str(), 0);
      int exp = prefs.getInt(eKey.c_str(), 0);
      b = BigNum(mantInt / 1000000.0, exp);
    }
  };

  load("cookies", cookies);
  load("total", totalCookies);
  load("cpc", cookiesPerClick);
  load("cps", cookiesPerSecond);

  for (int i = 0; i < NUM_GENERATORS; i++) {
    String key = "gq" + String(i);
    gens[i].qty = prefs.getUInt(key.c_str(), 0);
  }

  for (int i = 0; i < NUM_UPGRADES; i++) {
    String key = "cu" + String(i);
    clickUpgs[i].bought = prefs.getBool(key.c_str(), false);
  }

  prefs.end();
}

// ---------------- Drawing ----------------
#define SCREEN_WIDTH 320
#define SCREEN_HEIGHT 240

void drawUI() {
  tft.fillScreen(TFT_WHITE);

  // Cookie
  tft.fillCircle(cookieBtn.x + 50, cookieBtn.y + 50, 50, TFT_ORANGE);
  tft.setTextColor(TFT_BLACK, TFT_WHITE);
  tft.drawCentreString("Cookie", cookieBtn.x + 50, cookieBtn.y + 110, 2);

  // Stats
  tft.drawString("Cookies: " + cookies.str(), 4, 4, 2);
  tft.drawString("CPS: " + cookiesPerSecond.str(), 4, 24, 2);

  // Generators
  int y = 180;
  for (int i = 0; i < NUM_GENERATORS; i++) {
    gens[i].rect = {10 + i*75, y, 70, 50};
    tft.drawRect(gens[i].rect.x, gens[i].rect.y, gens[i].rect.w, gens[i].rect.h, TFT_BLUE);
    tft.drawCentreString(gens[i].name, gens[i].rect.x + gens[i].rect.w/2, gens[i].rect.y+5, 2);
    tft.drawCentreString("x" + String(gens[i].qty), gens[i].rect.x + gens[i].rect.w/2, gens[i].rect.y+25, 2);
  }

  // Upgrades
  y = 130;
  for (int i = 0; i < NUM_UPGRADES; i++) {
    clickUpgs[i].rect = {10 + i*150, y, 140, 40};
    tft.drawRect(clickUpgs[i].rect.x, clickUpgs[i].rect.y, clickUpgs[i].rect.w, clickUpgs[i].rect.h, TFT_GREEN);
    tft.drawCentreString(clickUpgs[i].name, clickUpgs[i].rect.x + clickUpgs[i].rect.w/2, clickUpgs[i].rect.y+10, 2);
  }
}

// ---------------- Setup & Loop ----------------
unsigned long lastSecond = 0;

void setup() {
  Serial.begin(115200);
  touchscreenSPI.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI, XPT2046_CS);
  ts.begin(touchscreenSPI);
  ts.setRotation(1);

  tft.init();
  tft.setRotation(1);

  loadGame();
  drawUI();
}

void loop() {
  if (ts.tirqTouched() && ts.touched()) {
    saveGame();
    TS_Point p = ts.getPoint();
    int x = map(p.x, 200, 3700, 1, SCREEN_WIDTH);
    int y = map(p.y, 240, 3800, 1, SCREEN_HEIGHT);

    // Cookie click
    if (cookieBtn.contains(x,y)) {
      cookies += cookiesPerClick;
      totalCookies += cookiesPerClick;
      drawUI();
    }

    // Generators
    for (int i=0;i<NUM_GENERATORS;i++) {
      if (gens[i].rect.contains(x,y)) {
        gens[i].qty++;
        cookiesPerSecond += gens[i].cps;
        drawUI();
      }
    }

    // Upgrades
    for (int i=0;i<NUM_UPGRADES;i++) {
      if (clickUpgs[i].rect.contains(x,y) && !clickUpgs[i].bought) {
        clickUpgs[i].bought = true;
        cookiesPerClick = cookiesPerClick * clickUpgs[i].multiplier;
        drawUI();
      }
    }
    delay(200);
  }

  // Add CPS each second
  if (millis() - lastSecond >= 1000) {
    cookies += cookiesPerSecond;
    totalCookies += cookiesPerSecond;
    lastSecond = millis();
    drawUI();
  }

}

