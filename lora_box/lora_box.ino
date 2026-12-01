/*
  LoRa Class Broadcast: ONE sketch for every box
  Olugbemi Tolulope Timothy, ND II Computer Science, Yabatech

  Every box is an ESP32 DevKit V1 + SX1278 (Ra-02) 433 MHz. Each box runs its own
  Wi-Fi hotspot (192.168.4.1) and serves the same phone page. The ROLE decides what it does:
    role 0      Lecturer box. Sends announcements (TYPE 0x01), counts reactions per room.
                Hotspot: YABATECH_LoRa_TX
    role 1..8   Room box N. Shows announcements on the I2C LCD, beeps, sends the automatic
                Received ACK in its time slot, sends a reaction when a button is pressed,
                and lets a class rep send a short text reply (TYPE 0x03) from the page.
                Hotspot: YABATECH_LoRa_R<N>
  The role is stored in flash (Preferences / NVS). Until one is saved, DEFAULT_ROLE is used.
  Change it from the page (gear button, needs SETUP_PIN) or by changing DEFAULT_ROLE and
  erasing flash. Flash the SAME binary to all boxes.

  HTTP (all JSON is compact)
    GET  /                       page, gzip, ETag + Cache-Control (phone keeps it)
    GET  /state?since=R&b=B      changes since revision R (204 No Content if nothing changed)
    POST /send   msg, c          lecturer: announcement; room: short text (60 bytes max).
                                 c is a client token so a retry is never sent twice.
    POST /react  id, c           room only: same as pressing button c (1..4) for message id
    POST /role   r, pin          save role (0..8) and restart

  Frames (LoRa_Reactions_Change_List.md 3.6.6). XOR over every byte before it, from START.
    0x01 announcement: AA 01 MSG_ID(2) LEN TEXT(<=200) XOR 55     (207 bytes max)
    0x02 reaction/ACK: AA 02 MSG_ID(2) NODE STUDENT(2)=0 CODE SEQ XOR 55   (11 bytes)
    0x03 room text   : AA 03 NODE SEQ LEN TEXT(<=60) XOR 55        (proposed, optional)
  Reaction codes: 0 Received (automatic), 1 Seen, 2 Understood, 3 Question, 4 Please repeat.

  Memory rules used here: fixed arrays only (no malloc after setup), no String building
  for responses (JSON goes through a 1.4 KB static buffer, sent in chunks), LoRa read by
  polling parsePacket() so nothing blocks except the short transmit itself.

  Libraries: "LoRa" by Sandeep Mistry, "LiquidCrystal I2C" by Frank de Brabander,
  and WiFi / WebServer / Preferences from the esp32 board package.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <stdarg.h>
#include "index_html.h"     // PAGE_GZ, PAGE_GZ_LEN, PAGE_ETAG, PAGE_BUILD (made by make_header.py)

// ---------------- Settings ----------------
#define DEFAULT_ROLE 0            // 0 = lecturer, 1..8 = room N (used until a role is saved)
#define NUM_ROOMS    2            // rooms the lecturer expects (shown even before first contact)
#define SETUP_PIN    "2580"       // needed to change the role from the page
const char* AP_PASS = "lecturer123";   // 8+ characters

#define LORA_SCK 18
#define LORA_MISO 19
#define LORA_MOSI 23
#define LORA_NSS 5
#define LORA_RST 14
#define LORA_DIO0 2               // boot strapping pin: unplug while uploading if upload fails
const long LORA_FREQ = 433E6;
#define LORA_SF 7
const long LORA_BW = 125E3;
#define LORA_CR 5                 // 4/5
#define LORA_TXPOW 10             // dBm, keep within NCC 10 mW ERP
#define SYNC_WORD 0x12

#define LCD_ADDR 0x27             // try 0x3F if the screen stays blank
#define LCD_COLS 16               // 20 for a 20x4
#define LCD_ROWS 2                // 4 for a 20x4
#define BUZZER 25
const uint8_t BTN[4] = {26, 27, 32, 33};   // Seen, Understood, Question, Please repeat

#define MAX_NODES   8
#define EV_SIZE     64            // events kept (announcements, texts, reactions)
#define TXT_SLOTS   16            // texts kept
#define TXT_LEN     200
#define ROOM_TXT    60
#define TALLY_SLOTS 16
#define RQ_SIZE     6             // room: pending ACKs / reactions
#define ANN_GAP_MS  1000          // lecturer: minimum gap between announcements
#define DUTY_BUDGET_MS 360000UL   // 10% of an hour

// ---------------- State ----------------
struct Event { uint32_t seq, t; uint16_t id; uint8_t kind, node, code; int8_t slot; };
struct TextSlot { uint32_t owner; char s[TXT_LEN + 1]; };
struct Tally { uint16_t id; uint32_t rev; uint8_t c[MAX_NODES + 1][5]; };
struct Node { uint32_t seen; int16_t rssi, snr10; int16_t lastSeq; uint32_t rev; };
struct RQ { bool used; uint16_t id; uint8_t code, tries; uint32_t due; };
struct Tok { uint16_t tok, id; };

enum { K_ANN = 0, K_TEXT = 1, K_REACT = 2 };

WebServer server(80);
Preferences prefs;
LiquidCrystal_I2C lcd(LCD_ADDR, LCD_COLS, LCD_ROWS);

Event ev[EV_SIZE];   uint8_t evHead = 0, evCount = 0;
TextSlot txt[TXT_SLOTS]; uint8_t txtHead = 0;
Tally tal[TALLY_SLOTS]; uint8_t talHead = 0;
Node nodes[MAX_NODES + 1];          // rooms 1..8; index 0 = lecturer (seen by rooms)
RQ rq[RQ_SIZE];
Tok toks[8]; uint8_t tokHead = 0;

uint8_t role;
bool loraOk = false;
uint32_t rev = 0, bootId, nodesRev = 0;
uint16_t nextMsgId = 1, nextTextId = 1, lastAnnId = 0;
uint8_t mySeq;
uint8_t txBuf[7 + TXT_LEN]; uint8_t txLen = 0;
uint32_t lastAnnMs = 0, airWin = 0, airUsed = 0, restartAt = 0, heapLog = 0;

// ---------------- Small helpers ----------------
uint32_t bump() { return ++rev; }

void addEvent(uint8_t kind, uint16_t id, uint8_t node, uint8_t code, const char* s) {
  Event& e = ev[evHead];
  e.seq = bump(); e.t = millis(); e.id = id; e.kind = kind; e.node = node; e.code = code; e.slot = -1;
  if (s) {
    TextSlot& ts = txt[txtHead];
    ts.owner = e.seq; strlcpy(ts.s, s, sizeof(ts.s));
    e.slot = txtHead; txtHead = (txtHead + 1) % TXT_SLOTS;
  }
  evHead = (evHead + 1) % EV_SIZE; if (evCount < EV_SIZE) evCount++;
}

Tally* tally(uint16_t id, bool create) {
  for (int i = 0; i < TALLY_SLOTS; i++) if (tal[i].id == id) return &tal[i];
  if (!create) return nullptr;
  Tally& t = tal[talHead]; memset(&t, 0, sizeof(t)); t.id = id; t.rev = rev;
  talHead = (talHead + 1) % TALLY_SLOTS;
  return &t;
}

void countReaction(uint16_t msgId, uint8_t node, uint8_t code) {
  Tally* t = tally(msgId, role != 0);   // the lecturer only counts its own messages
  if (!t) return;
  t->c[node][0] = 1;                     // any reaction proves the room received it
  if (code && t->c[node][code] < 255) t->c[node][code]++;
  t->rev = bump();
  if (code) addEvent(K_REACT, msgId, node, code, nullptr);
}

void heard(uint8_t node) {
  nodes[node].seen = millis(); nodes[node].rssi = LoRa.packetRssi();
  nodes[node].snr10 = (int16_t)(LoRa.packetSnr() * 10); nodesRev = bump();
}

uint8_t finishFrame(uint8_t* f, uint8_t n) {
  uint8_t x = 0; for (uint8_t i = 0; i < n; i++) x ^= f[i];
  f[n++] = x; f[n++] = 0x55; return n;
}

// Time on air, SX127x datasheet formula (explicit header, CRC on, no LDRO at SF7)
uint32_t airtimeMs(int len) {
  float tSym = (float)(1 << LORA_SF) / (LORA_BW / 1000.0);
  int sym = (int)ceil((8.0 * len - 4 * LORA_SF + 44) / (4.0 * LORA_SF)) * LORA_CR;
  return (uint32_t)((8 + 4.25 + 8 + (sym > 0 ? sym : 0)) * tSym + 0.5);
}

// Queue one frame for the radio. Returns nullptr on success, or a short error.
const char* queueFrame(const uint8_t* f, uint8_t n) {
  if (!loraOk) return "LoRa module not found, check wiring";
  if (txLen) return "busy";
  if (millis() - airWin > 3600000UL) { airWin = millis(); airUsed = 0; }
  if (airUsed + airtimeMs(n) > DUTY_BUDGET_MS) return "hourly airtime limit reached";
  memcpy(txBuf, f, n); txLen = n; return nullptr;
}

void serviceTx() {               // the only blocking part: about 0.33 s for the longest frame
  if (!txLen) return;
  LoRa.beginPacket(); LoRa.write(txBuf, txLen); LoRa.endPacket();
  airUsed += airtimeMs(txLen);
  txLen = 0;                     // next parsePacket() puts the radio back in receive mode
}

int tokLookup(uint16_t tok) { for (auto& t : toks) if (tok && t.tok == tok) return t.id; return -1; }
void tokSave(uint16_t tok, uint16_t id) { toks[tokHead] = {tok, id}; tokHead = (tokHead + 1) % 8; }

// ---------------- Chunked JSON writer (static 1.4 KB buffer) ----------------
static char ob[1400]; static size_t on = 0;
void oFlush() { if (on) { server.sendContent(ob, on); on = 0; } }
void oPut(const char* s, size_t n) {
  while (n) { size_t k = min(n, sizeof(ob) - on); memcpy(ob + on, s, k); on += k; s += k; n -= k; if (on == sizeof(ob)) oFlush(); }
}
void oS(const char* s) { oPut(s, strlen(s)); }
void oF(const char* fmt, ...) {
  char t[96]; va_list a; va_start(a, fmt); int n = vsnprintf(t, sizeof(t), fmt, a); va_end(a);
  if (n > 0) oPut(t, min(n, (int)sizeof(t) - 1));
}
void oText(const char* s) {
  oPut("\"", 1);
  for (; *s; s++) {
    char c = *s;
    if (c == '"' || c == '\\') { char e[2] = {'\\', c}; oPut(e, 2); }
    else if (c == '\n') oPut("\\n", 2);
    else if ((uint8_t)c < 0x20) oPut(" ", 1);
    else oPut(&c, 1);
  }
  oPut("\"", 1);
}
void sendSmall(int code, const char* fmt, ...) {
  char t[128]; va_list a; va_start(a, fmt); vsnprintf(t, sizeof(t), fmt, a); va_end(a);
  server.send(code, "application/json", t);
}
uint32_t argU(const char* k) { return server.hasArg(k) ? (uint32_t)server.arg(k).toInt() : 0; }

// ---------------- HTTP handlers ----------------
void hPage() {
  if (server.header("If-None-Match") == PAGE_ETAG) { server.send(304); return; }
  server.sendHeader("ETag", PAGE_ETAG);
  server.sendHeader("Cache-Control", "public, max-age=86400");
  server.sendHeader("Content-Encoding", "gzip");
  server.send_P(200, "text/html", (PGM_P)PAGE_GZ, PAGE_GZ_LEN);
}

void hState() {
  uint32_t since = argU("since");
  if (argU("b") != bootId || since > rev) since = 0;     // new phone or box restarted
  server.sendHeader("Cache-Control", "no-store");
  if (since && since == rev) { server.send(204); return; }
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");
  uint32_t now = millis();
  oF("{\"b\":%lu,\"r\":%lu,\"role\":%u,\"now\":%lu,\"pv\":\"%s\",\"h\":%lu,\"hm\":%lu,\"n\":[",
     (unsigned long)bootId, (unsigned long)rev, role, (unsigned long)now, PAGE_BUILD,
     (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap());
  bool first = true;
  for (int i = 0; i <= MAX_NODES; i++) {
    bool show = role ? (i == 0) : (i >= 1 && (i <= NUM_ROOMS || nodes[i].seen));
    if (!show) continue;
    long ago = nodes[i].seen ? (long)(now - nodes[i].seen) : -1;
    oF("%s[%d,%ld,%d,%d]", first ? "" : ",", i, ago, nodes[i].rssi, nodes[i].snr10); first = false;
  }
  oS("],\"e\":[");
  first = true;
  for (int k = 0; k < evCount; k++) {                   // oldest first
    Event& e = ev[(evHead + EV_SIZE - evCount + k) % EV_SIZE];
    if (e.seq <= since) continue;
    oF("%s[%lu,%u,%lu,%u,%u,%u,", first ? "" : ",", (unsigned long)e.seq, e.kind, (unsigned long)e.t, e.id, e.node, e.code);
    first = false;
    if (e.slot >= 0 && txt[e.slot].owner == e.seq) oText(txt[e.slot].s); else oS("\"\"");
    oS("]");
  }
  oS("],\"y\":[");
  first = true;
  for (int i = 0; i < TALLY_SLOTS; i++) {
    Tally& t = tal[i];
    if (!t.id || t.rev <= since) continue;
    oF("%s[%u", first ? "" : ",", t.id); first = false;
    for (int nd = 0; nd <= MAX_NODES; nd++) {
      uint8_t* c = t.c[nd];
      if (c[0] | c[1] | c[2] | c[3] | c[4]) oF(",[%d,%u,%u,%u,%u,%u]", nd, c[0], c[1], c[2], c[3], c[4]);
    }
    oS("]");
  }
  oS("]}");
  oFlush();
  server.sendContent("");                                // end of chunked reply
}

void hSend() {
  uint16_t tok = argU("c");
  int done = tokLookup(tok);
  if (done >= 0) { sendSmall(200, "{\"ok\":1,\"id\":%d,\"dup\":1}", done); return; }
  const String& m = server.arg("msg");                   // reference, no copy
  const char* s = m.c_str();
  size_t len = strlen(s);
  while (len && (s[len - 1] == ' ' || s[len - 1] == '\n')) len--;
  while (len && (*s == ' ' || *s == '\n')) { s++; len--; }
  size_t cap = role ? ROOM_TXT : TXT_LEN;
  if (!len) { sendSmall(400, "{\"ok\":0,\"error\":\"empty message\"}"); return; }
  if (len > cap) { sendSmall(400, "{\"ok\":0,\"error\":\"longer than %u bytes\"}", (unsigned)cap); return; }
  if (!role && millis() - lastAnnMs < ANN_GAP_MS) { sendSmall(503, "{\"ok\":0,\"error\":\"busy\"}"); return; }

  uint8_t f[7 + TXT_LEN]; uint8_t n = 0; uint16_t id;
  char clean[TXT_LEN + 1]; memcpy(clean, s, len); clean[len] = 0;
  if (!role) {
    id = nextMsgId;
    f[n++] = 0xAA; f[n++] = 0x01; f[n++] = id >> 8; f[n++] = id & 0xFF; f[n++] = len;
  } else {
    id = nextTextId;
    f[n++] = 0xAA; f[n++] = 0x03; f[n++] = role; f[n++] = mySeq + 1; f[n++] = len;
  }
  memcpy(f + n, clean, len); n += len; n = finishFrame(f, n);
  const char* err = queueFrame(f, n);
  if (err) { sendSmall(strcmp(err, "busy") ? 429 : 503, "{\"ok\":0,\"error\":\"%s\"}", err); return; }
  if (!role) { nextMsgId++; lastAnnMs = millis(); addEvent(K_ANN, id, 0, 0, clean); tally(id, true)->rev = rev; }
  else { nextTextId++; mySeq++; addEvent(K_TEXT, id, role, 0, clean); }
  tokSave(tok, id);
  sendSmall(200, "{\"ok\":1,\"id\":%u,\"air\":%lu}", id, (unsigned long)airtimeMs(n));
}

bool queueReaction(uint16_t id, uint8_t code, uint32_t delayMs) {
  for (auto& q : rq) if (!q.used) { q = {true, id, code, 0, millis() + delayMs}; return true; }
  return false;
}

void hReact() {
  uint16_t id = argU("id"); uint8_t code = argU("c");
  if (!role || code < 1 || code > 4 || !tally(id, false)) { sendSmall(400, "{\"ok\":0,\"error\":\"bad reaction\"}"); return; }
  if (!queueReaction(id, code, random(0, 2001))) { sendSmall(503, "{\"ok\":0,\"error\":\"busy\"}"); return; }
  countReaction(id, role, code);
  sendSmall(200, "{\"ok\":1}");
}

void hRole() {
  int r = server.hasArg("r") ? server.arg("r").toInt() : -1;
  if (server.arg("pin") != SETUP_PIN) { sendSmall(403, "{\"ok\":0,\"error\":\"wrong PIN\"}"); return; }
  if (r < 0 || r > MAX_NODES) { sendSmall(400, "{\"ok\":0,\"error\":\"role must be 0 to 8\"}"); return; }
  prefs.putUChar("role", r);
  sendSmall(200, "{\"ok\":1,\"role\":%d}", r);
  restartAt = millis() + 800;
}

// ---------------- LoRa receive ----------------
void lcdShowMessage(const char* s);
void beep(uint8_t n);

void handlePacket() {
  uint8_t b[7 + TXT_LEN]; int n = 0;
  while (LoRa.available() && n < (int)sizeof(b)) b[n++] = LoRa.read();
  while (LoRa.available()) LoRa.read();
  if (n < 6 || b[0] != 0xAA || b[n - 1] != 0x55) return;
  uint8_t x = 0; for (int i = 0; i < n - 2; i++) x ^= b[i];
  if (x != b[n - 2]) return;

  if (!role) {                                           // lecturer box
    if (b[1] == 0x02 && n == 11) {
      uint16_t id = (b[2] << 8) | b[3]; uint8_t node = b[4], code = b[7], seq = b[8];
      if (node < 1 || node > MAX_NODES || code > 4) return;
      heard(node);
      if (nodes[node].lastSeq == seq) return;           // retry already counted
      nodes[node].lastSeq = seq;
      countReaction(id, node, code);
    } else if (b[1] == 0x03 && n >= 7 && n == 7 + b[4]) {
      uint8_t node = b[2], seq = b[3], len = b[4];
      if (node < 1 || node > MAX_NODES || len > ROOM_TXT) return;
      heard(node);
      if (nodes[node].lastSeq == seq) return;
      nodes[node].lastSeq = seq;
      char t[ROOM_TXT + 1]; memcpy(t, b + 5, len); t[len] = 0;
      addEvent(K_TEXT, 0, node, 0, t);
    }
  } else if (b[1] == 0x01 && n == 7 + b[4]) {            // room box: announcement
    uint16_t id = (b[2] << 8) | b[3]; uint8_t len = b[4];
    heard(0);
    bool fresh = id != lastAnnId;
    if (fresh) {
      char t[TXT_LEN + 1]; memcpy(t, b + 5, len); t[len] = 0;
      lastAnnId = id; addEvent(K_ANN, id, 0, 0, t); tally(id, true)->rev = rev;
      lcdShowMessage(t); beep(3);
    }
    bool queued = false;
    for (auto& q : rq) if (q.used && q.id == id && q.code == 0) queued = true;
    if (!queued) {                                       // slotted automatic ACK
      queueReaction(id, 0, role * 100 + random(0, 21));
      if (fresh) countReaction(id, role, 0);
    }
  }
}

// Room: send due ACKs/reactions. Simple listen-before-talk (the LoRa library has no CAD).
void serviceRoomQueue() {
  if (txLen) return;
  uint32_t now = millis();
  for (auto& q : rq) {
    if (!q.used || (int32_t)(now - q.due) < 0) continue;
    if (LoRa.rssi() > -95 && q.tries < 2) { q.tries++; q.due = now + random(100, 400); continue; }
    uint8_t f[11]; uint8_t n = 0; mySeq++;
    f[n++] = 0xAA; f[n++] = 0x02; f[n++] = q.id >> 8; f[n++] = q.id & 0xFF; f[n++] = role;
    f[n++] = 0; f[n++] = 0; f[n++] = q.code; f[n++] = mySeq;
    n = finishFrame(f, n);
    if (!queueFrame(f, n)) q.used = false; else q.due = now + 1000;   // airtime limit: try later
    return;                                              // one frame per loop pass
  }
}

// ---------------- Room: LCD, buzzer, buttons (all non-blocking) ----------------
const uint8_t TEXT_ROWS = LCD_ROWS > 2 ? LCD_ROWS - 1 : LCD_ROWS;
const char* SHORT[5] = {"Received", "Seen", "Understood", "Question", "Please repeat"};
char lcdMsg[TXT_LEN + 1] = "";
uint8_t lcdPage = 0; uint32_t lcdNext = 0, statusUntil = 0; char status[LCD_COLS + 1] = "";
uint8_t beepsLeft = 0; uint32_t beepNext = 0; bool buzzOn = false;
uint8_t btnStable[4], btnRaw[4]; uint32_t btnChanged[4];

void lcdLine(uint8_t row, const char* s, size_t n) {
  char line[LCD_COLS + 1]; size_t k = min(n, (size_t)LCD_COLS);
  memcpy(line, s, k); memset(line + k, ' ', LCD_COLS - k); line[LCD_COLS] = 0;
  lcd.setCursor(0, row); lcd.print(line);
}
void lcdDraw() {
  size_t len = strlen(lcdMsg), per = LCD_COLS * TEXT_ROWS, pages = len ? (len + per - 1) / per : 1;
  if (lcdPage >= pages) lcdPage = 0;
  bool showStatus = statusUntil && (int32_t)(millis() - statusUntil) < 0;
  if (showStatus && LCD_ROWS == 2) { lcdLine(0, "Sent:", 5); lcdLine(1, status, strlen(status)); return; }
  for (uint8_t r = 0; r < TEXT_ROWS; r++) {
    size_t off = lcdPage * per + r * LCD_COLS;
    if (!len && r == 0) { char idle[LCD_COLS + 1]; snprintf(idle, sizeof(idle), "Room %u ready", role); lcdLine(0, idle, strlen(idle)); continue; }
    lcdLine(r, off < len ? lcdMsg + off : "", off < len ? len - off : 0);
  }
  if (LCD_ROWS > 2) {
    const char* last = showStatus ? status : "1Seen 2OK 3? 4Rpt";
    lcdLine(LCD_ROWS - 1, last, strlen(last));
  }
  lcdPage++;
}
void lcdShowMessage(const char* s) { strlcpy(lcdMsg, s, sizeof(lcdMsg)); lcdPage = 0; lcdNext = 0; }
void beep(uint8_t n) { beepsLeft = n * 2; beepNext = 0; }

void roomTick() {
  uint32_t now = millis();
  if ((int32_t)(now - lcdNext) >= 0) { lcdDraw(); lcdNext = now + 3000; }
  if (beepsLeft && (int32_t)(now - beepNext) >= 0) {
    buzzOn = !buzzOn; digitalWrite(BUZZER, buzzOn); beepsLeft--; beepNext = now + 120;
    if (!beepsLeft) { buzzOn = false; digitalWrite(BUZZER, LOW); }
  }
  for (int i = 0; i < 4; i++) {                          // 40 ms debounce, act on press
    uint8_t v = digitalRead(BTN[i]);
    if (v != btnRaw[i]) { btnRaw[i] = v; btnChanged[i] = now; }
    if (v != btnStable[i] && now - btnChanged[i] > 40) {
      btnStable[i] = v;
      if (v == LOW && lastAnnId && queueReaction(lastAnnId, i + 1, random(0, 2001))) {
        countReaction(lastAnnId, role, i + 1);
        snprintf(status, sizeof(status), "%s", SHORT[i + 1]);
        statusUntil = now + 2000; lcdNext = 0; beep(1);
      }
    }
  }
}

// ---------------- Setup and loop ----------------
void setup() {
  Serial.begin(115200);
  prefs.begin("lorabox", false);
  role = prefs.getUChar("role", DEFAULT_ROLE);
  if (role > MAX_NODES) role = 0;
  bootId = (esp_random() & 0x7FFFFFFF) | 1;
  mySeq = esp_random() & 0xFF;                           // so the lecturer never mistakes a reboot for a repeat
  for (auto& nd : nodes) nd.lastSeq = -1;

  char ssid[24];
  if (role) snprintf(ssid, sizeof(ssid), "YABATECH_LoRa_R%u", role); else strcpy(ssid, "YABATECH_LoRa_TX");
  WiFi.mode(WIFI_AP);
  WiFi.softAP(ssid, AP_PASS);
  WiFi.setSleep(false);
  Serial.printf("Role %u (%s), hotspot %s at %s\n", role, role ? "room" : "lecturer", ssid, WiFi.softAPIP().toString().c_str());

  const char* keys[] = {"If-None-Match"};
  server.collectHeaders(keys, 1);
  server.on("/", HTTP_GET, hPage);
  server.on("/state", HTTP_GET, hState);
  server.on("/send", HTTP_POST, hSend);
  server.on("/react", HTTP_POST, hReact);
  server.on("/role", HTTP_POST, hRole);
  server.onNotFound([]() { server.send(404, "text/plain", "Not found"); });   // no redirect: favicon etc. stay tiny
  server.begin();

  if (role) {
    Wire.begin(21, 22);
    lcd.init(); lcd.backlight();
    pinMode(BUZZER, OUTPUT); digitalWrite(BUZZER, LOW);
    for (int i = 0; i < 4; i++) { pinMode(BTN[i], INPUT_PULLUP); btnRaw[i] = btnStable[i] = HIGH; }
  }

  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);
  LoRa.setPins(LORA_NSS, LORA_RST, LORA_DIO0);
  if (LoRa.begin(LORA_FREQ)) {
    LoRa.setSpreadingFactor(LORA_SF); LoRa.setSignalBandwidth(LORA_BW); LoRa.setCodingRate4(LORA_CR);
    LoRa.setPreambleLength(8); LoRa.setSyncWord(SYNC_WORD); LoRa.enableCrc(); LoRa.setTxPower(LORA_TXPOW);
    loraOk = true;
    Serial.println("LoRa ready: 433 MHz, SF7, 125 kHz, CR 4/5");
  } else Serial.println("LoRa init failed. Check wiring. The page still works but cannot send.");
  airWin = millis();
}

void loop() {
  server.handleClient();
  if (loraOk) {
    if (LoRa.parsePacket()) handlePacket();
    if (role) serviceRoomQueue();
    serviceTx();
  }
  if (role) roomTick();
  if (restartAt && (int32_t)(millis() - restartAt) >= 0) ESP.restart();
  if (millis() - heapLog > 60000) {
    heapLog = millis();
    Serial.printf("heap free %lu, lowest %lu, rev %lu\n", (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(), (unsigned long)rev);
  }
}
