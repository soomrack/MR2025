#include <Arduino.h>
#include <DHT.h>

#define PIN_L_PWM   6
#define PIN_L_FWD   7
#define PIN_L_BACK  8
#define PIN_R_PWM   5
#define PIN_R_FWD   4
#define PIN_R_BACK  3
#define PIN_BUZZER  9
#define PIN_DHT     2
#define PIN_TRIG   10
#define PIN_ECHO   11

const uint8_t  SPD_MIN  = 160;
const uint8_t  SPD_MAX  = 255;
const uint8_t  SPD_DEF  = 160;
const uint8_t  SPD_TURN = 140;

const int8_t OFFSET_L = 0;
const int8_t OFFSET_R = 0;

const unsigned long TURN_MS     = 200;
const unsigned long SETTLE_MS   = 100;
const uint8_t       UTURN_COUNT = 2;

const int BLOCK_CM   = 20;
const int UNBLOCK_CM = 23;

const unsigned long POLL_MS         = 100;
const unsigned long ECHO_TIMEOUT_US = 12000;
const uint8_t       SAMPLES         = 3;

const unsigned long DHT_MIN_MS   = 1000;
const unsigned long AUTO_MAX_MS  = 15000;
const unsigned long AUTO_TURN_MS = 2 * (TURN_MS + SETTLE_MS) + 1000;

const uint8_t       FAIL_LIMIT = 3;
const unsigned long LOG_MS     = 500;

const unsigned long BAUD     = 9600;
const uint8_t       LINE_MAX = 64;

enum Dir   : uint8_t { DIR_STOP, DIR_FWD, DIR_BACK, DIR_LEFT, DIR_RIGHT };
enum StopR : uint8_t { S_STARTUP, S_CMD, S_OBSTACLE, S_TURN_DONE, S_AUTO_DONE };
enum Sns   : uint8_t { SNS_TEMP, SNS_RANGE };
enum Fault : uint8_t { F_TIMEOUT, F_RANGE, F_NOECHO };
enum Phase : uint8_t { PH_IDLE, PH_FWD, PH_TURN_AROUND, PH_RETURN, PH_TURN_BACK };

#ifdef __AVR__
using FS = const __FlashStringHelper*;
#else
using FS = const char*;
#endif

template <typename T> void kv(FS k, T v) {
  Serial.print(' '); Serial.print(k); Serial.print('='); Serial.print(v);
}

FS nameOf(Dir d) {
  switch (d) {
    case DIR_STOP:  return F("stop");
    case DIR_FWD:   return F("fwd");
    case DIR_BACK:  return F("back");
    case DIR_LEFT:  return F("left");
    case DIR_RIGHT: return F("right");
  }
  return F("?");
}
FS nameOf(StopR r) {
  switch (r) {
    case S_STARTUP:   return F("startup");
    case S_CMD:       return F("command");
    case S_OBSTACLE:  return F("obstacle");
    case S_TURN_DONE: return F("turn_done");
    case S_AUTO_DONE: return F("auto_done");
  }
  return F("?");
}
FS nameOf(Sns s) { return s == SNS_TEMP ? F("temp") : F("range"); }
FS nameOf(Fault f) {
  switch (f) {
    case F_TIMEOUT: return F("timeout");
    case F_RANGE:   return F("out_of_range");
    case F_NOECHO:  return F("no_echo");
  }
  return F("?");
}

void evtBlocked(int d, int lim) {
  Serial.print(F("EVT blocked")); kv(F("d"), d); kv(F("lim"), lim); Serial.println();
}
void evtUnblocked(int d, int lim) {
  Serial.print(F("EVT unblocked")); kv(F("d"), d); kv(F("lim"), lim); Serial.println();
}
void evtMove(Dir d, int s) {
  Serial.print(F("EVT move")); kv(F("m"), nameOf(d)); kv(F("s"), s); Serial.println();
}
void evtStop(StopR r) {
  Serial.print(F("EVT stop")); kv(F("why"), nameOf(r)); Serial.println();
}
void evtSensorDown(Sns s, Fault f) {
  Serial.print(F("EVT sensor_down"));
  kv(F("which"), nameOf(s)); kv(F("why"), nameOf(f));
  Serial.println();
}
void evtSensorUp(Sns s) {
  Serial.print(F("EVT sensor_up")); kv(F("which"), nameOf(s)); Serial.println();
}
void evtAutoStep(FS step) {
  Serial.print(F("EVT auto")); kv(F("step"), step); Serial.println();
}
void evtAutoDone() { Serial.println(F("EVT auto done")); }
void note(FS msg)  { Serial.print(F("# ")); Serial.println(msg); }

void rpData(int t, int h, int d, bool b, Dir m) {
  Serial.print(F("DATA"));
  kv(F("t"), t); kv(F("h"), h); kv(F("d"), d);
  kv(F("b"), (int)b); kv(F("m"), nameOf(m));
  Serial.println();
}
void rpState(Dir m, Dir r, int s, int d, bool b, int t, int h, unsigned long up) {
  Serial.print(F("STATE"));
  kv(F("m"), nameOf(m)); kv(F("r"), nameOf(r));
  kv(F("s"), s); kv(F("d"), d); kv(F("b"), (int)b);
  kv(F("t"), t); kv(F("h"), h); kv(F("up"), up);
  Serial.println();
}

// Моторы и текущее движение
uint8_t g_base         = SPD_DEF;
uint8_t g_speed        = 0;
Dir     g_dir          = DIR_STOP;
Dir     g_req          = DIR_STOP;
bool    g_blocked      = true;
bool    g_block_changed = false;
StopR   g_stop_reason  = S_STARTUP;
unsigned long g_turn_deadline = 0;
bool    g_turn_done    = false;

// Дальномер
int     g_dist_cm      = 0;
bool    g_dist_changed = false;
bool    g_range_down   = false;
uint8_t g_range_fails  = 0;
unsigned long g_range_last = 0;

// DHT11
int     g_temp = 0, g_hum = 0;
bool    g_temp_has = false, g_temp_down = false;
uint8_t g_temp_fails = 0;
unsigned long g_temp_last = 0;
Fault   g_temp_fault = F_TIMEOUT;

// Автоосмотр
Phase   g_phase = PH_IDLE;
unsigned long g_phase_start = 0;
unsigned long g_fwd_ms = 0, g_ret_ms = 0, g_ret_last = 0;
uint8_t g_uturn_done = 0;
bool    g_uturn_in_flight = false;

// Порт
char    g_line[LINE_MAX];
uint8_t g_line_len = 0;

// Лог дистанции
unsigned long g_log_last = 0;

DHT g_dht(PIN_DHT, DHT11);

inline bool ieq(const char* a, const char* b) {
  if (!a || !b) return false;
  while (*a && *b) {
    char ca = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a;
    char cb = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
    if (ca != cb) return false;
    ++a; ++b;
  }
  return !*a && !*b;
}

inline char* trim(char* s) {
  if (!s) return s;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
  char* e = s + strlen(s);
  while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
  *e = 0;
  return s;
}

inline bool toInt(const char* s, int& out) {
  if (!s) return false;
  while (*s == ' ') ++s;
  bool neg = (*s == '-');
  if (*s == '-' || *s == '+') ++s;
  if (*s < '0' || *s > '9') return false;
  long v = 0;
  while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); if (v > 32000) return false; ++s; }
  out = neg ? int(-v) : int(v);
  return true;
}

inline char* splitFirst(char* s) {
  char* sp = strchr(s, ' ');
  if (!sp) return s + strlen(s);
  *sp = 0;
  char* rest = sp + 1;
  while (*rest == ' ') ++rest;
  return rest;
}

inline uint8_t clampSpd(int s) { return (uint8_t)constrain(s, SPD_MIN, SPD_MAX); }

void motorOne(uint8_t pwm, uint8_t fwd, uint8_t back, int s) {
  digitalWrite(fwd,  s > 0);
  digitalWrite(back, s < 0);
  analogWrite(pwm, (uint8_t)abs(s));
}

void motorLR(int l, int r) {
  motorOne(PIN_L_PWM, PIN_L_FWD, PIN_L_BACK, l);
  motorOne(PIN_R_PWM, PIN_R_FWD, PIN_R_BACK, r);
}

void applyDir(Dir d, uint8_t speed) {
  uint8_t tgt = speed ? speed
              : (d == DIR_LEFT || d == DIR_RIGHT) ? SPD_TURN : g_base;
  tgt = clampSpd(tgt);
  int L = tgt + OFFSET_L;
  int R = tgt + OFFSET_R;

  switch (d) {
    case DIR_STOP:  motorLR(0, 0);   g_speed = 0;   break;
    case DIR_FWD:   motorLR( L,  R); g_speed = tgt; break;
    case DIR_BACK:  motorLR(-L, -R); g_speed = tgt; break;
    case DIR_LEFT:  motorLR(-L,  R); g_speed = tgt; break;
    case DIR_RIGHT: motorLR( L, -R); g_speed = tgt; break;
  }
  g_dir = d;
}

enum class RS : uint8_t { Ok, Timeout, BadRange };

RS readTempRaw(int& t, int& h) {
  if (!g_dht.read(true)) return RS::Timeout;
  float tf = g_dht.readTemperature();
  float hf = g_dht.readHumidity();
  if (isnan(tf) || isnan(hf)) return RS::Timeout;

  int ti = (int)(tf + (tf < 0 ? -0.5f : 0.5f));
  int hi = (int)(hf + 0.5f);
  if (ti < -40 || ti > 50 || hi > 100) { t = ti; return RS::BadRange; }
  t = ti; h = hi;
  return RS::Ok;
}

bool readTemp(int& t, int& h) {
  unsigned long now = millis();
  if (g_temp_has && now - g_temp_last < DHT_MIN_MS) {
    t = g_temp; h = g_hum; return true;
  }
  g_temp_last = now;

  int ti = 0, hi = 0;
  RS st = readTempRaw(ti, hi);

  if (st == RS::Ok) {
    g_temp_fails = 0;
    if (g_temp_down) { g_temp_down = false; evtSensorUp(SNS_TEMP); }
    g_temp = g_temp_has ? g_temp : ti;
    g_temp = ti; g_hum = hi; g_temp_has = true;
    t = ti; h = hi;
    return true;
  }

  if (st == RS::Timeout) {
    g_temp_fault = F_TIMEOUT;
    Serial.print(F("ERR sensor")); kv(F("which"), nameOf(SNS_TEMP));
    kv(F("why"), nameOf(F_TIMEOUT)); Serial.println();
  } else {
    g_temp_fault = F_RANGE;
    Serial.print(F("ERR sensor")); kv(F("which"), nameOf(SNS_TEMP));
    kv(F("why"), nameOf(F_RANGE)); kv(F("v"), ti); Serial.println();
  }

  if (g_temp_down) return false;
  if (++g_temp_fails < FAIL_LIMIT) return false;
  g_temp_down = true;
  evtSensorDown(SNS_TEMP, g_temp_fault);
  note(F("temp: no response"));
  return false;
}

int readOnceCm() {
  digitalWrite(PIN_TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, ECHO_TIMEOUT_US);
  if (us == 0) return -1;
  int cm = (int)(us / 58UL);
  return (cm >= 2 && cm <= 400) ? cm : -1;
}

int readMedianCm() {
  int s[SAMPLES]; uint8_t n = 0;
  for (uint8_t i = 0; i < SAMPLES; ++i) {
    int cm = readOnceCm();
    if (cm > 0) s[n++] = cm;
    delayMicroseconds(600);
  }
  if (n == 0) return -1;
  if (n == 1) return s[0];
  if (n == 2) return (s[0] + s[1]) / 2;
  if (s[0] > s[1]) { int t = s[0]; s[0] = s[1]; s[1] = t; }
  if (s[1] > s[2]) s[1] = s[2];
  if (s[0] > s[1]) s[1] = s[0];
  return s[1];
}

void updateRange(unsigned long now) {
  if (now - g_range_last < POLL_MS) return;
  g_range_last = now;

  int cm = readMedianCm();
  if (cm > 0) {
    g_range_fails = 0;
    if (g_range_down) { g_range_down = false; evtSensorUp(SNS_RANGE); }
    if (cm != g_dist_cm) { g_dist_cm = cm; g_dist_changed = true; }
    return;
  }
  if (g_dist_cm != 0) { g_dist_cm = 0; g_dist_changed = true; }
  if (g_range_down) return;
  if (++g_range_fails < FAIL_LIMIT) return;
  g_range_down = true;
  evtSensorDown(SNS_RANGE, F_NOECHO);
  note(F("range: no response"));
}

void motionApply() {
  Dir target = g_req;
  if (target == DIR_FWD && g_blocked) {
    target = DIR_STOP;
    if (g_dir != DIR_STOP) g_stop_reason = S_OBSTACLE;
  }
  if (target == g_dir) return;

  applyDir(target, 0);
  if (target == DIR_STOP) evtStop(g_stop_reason);
  else                    evtMove(target, g_speed);
}

void motionStop(StopR why) {
  g_stop_reason = why;
  g_req = DIR_STOP;
  g_turn_deadline = 0;
  motionApply();
}

void updateBlockState(int cm) {
  bool now_blocked = g_blocked ? (cm < UNBLOCK_CM) : (cm <= BLOCK_CM);
  if (now_blocked == g_blocked) return;
  g_blocked = now_blocked;
  g_block_changed = true;

  if (g_blocked) {
    evtBlocked(cm, BLOCK_CM);
    if (cm <= 0) note(F("blocked: no range data"));
    else { Serial.print(F("# blocked: ")); Serial.print(cm);
           Serial.print(F(" cm <= ")); Serial.print(BLOCK_CM);
           Serial.println(F(" cm")); }
  } else {
    evtUnblocked(cm, BLOCK_CM);
    Serial.print(F("# unblocked: ")); Serial.print(cm);
    Serial.println(F(" cm"));
    if (g_req == DIR_FWD) {
      g_req = DIR_STOP;
      note(F("resend 'move fwd' to continue"));
    }
  }
}

bool motionRequest(Dir d, unsigned long now) {
  if (d == DIR_FWD && g_blocked) {
    g_req = DIR_FWD;
    Serial.print(F("ERR move")); kv(F("why"), F("obstacle"));
    kv(F("d"), g_dist_cm); Serial.println();
    return false;
  }
  if (d == DIR_STOP) g_stop_reason = S_CMD;

  bool same = (d == g_req && d == g_dir);
  g_req = d;
  if (!same) {
    bool turning = (d == DIR_LEFT || d == DIR_RIGHT);
    g_turn_deadline = turning ? now + TURN_MS : 0;
  }
  return true;
}

void motionUpdate(unsigned long now, int cm) {
  updateBlockState(cm);
  if (g_turn_deadline && now >= g_turn_deadline) {
    g_turn_done = true;
    motionStop(S_TURN_DONE);
  }
  motionApply();
}

void surveyFinish() {
  g_phase = PH_IDLE;
  motionStop(S_AUTO_DONE);
  evtAutoDone();
}

void surveyEnter(Phase next, unsigned long now) {
  g_phase = next;
  g_phase_start = now;
  g_uturn_done = 0;
  g_uturn_in_flight = false;
  g_ret_ms = 0;
  g_ret_last = now;

  switch (next) {
    case PH_FWD:
      evtAutoStep(F("forward"));
      motionRequest(DIR_FWD, now);
      break;
    case PH_TURN_AROUND: evtAutoStep(F("turn_around")); break;
    case PH_RETURN:      evtAutoStep(F("return"));      break;
    case PH_TURN_BACK:   evtAutoStep(F("turn_back"));   break;
    case PH_IDLE:        surveyFinish();                break;
  }
}

bool surveyStart(unsigned long now) {
  if (g_phase != PH_IDLE) return false;
  surveyEnter(PH_FWD, now);
  return true;
}

void surveyAbort() {
  if (g_phase == PH_IDLE) return;
  g_phase = PH_IDLE;
  evtAutoStep(F("aborted"));
  surveyFinish();
}

void surveyUpdate(unsigned long now, int cm) {
  if (g_phase == PH_IDLE) return;
  unsigned long elapsed = now - g_phase_start;

  switch (g_phase) {
    case PH_FWD:
      if ((cm > 0 && cm <= BLOCK_CM) || elapsed >= AUTO_MAX_MS) {
        g_fwd_ms = elapsed;
        surveyEnter(PH_TURN_AROUND, now);
      }
      break;

    case PH_TURN_AROUND:
    case PH_TURN_BACK:
      if (g_turn_done) { g_turn_done = false; g_uturn_in_flight = false; ++g_uturn_done; }
      if (!g_uturn_in_flight && g_uturn_done < UTURN_COUNT) {
        motionRequest(DIR_LEFT, now);
        g_uturn_in_flight = true;
      }
      if (g_uturn_done >= UTURN_COUNT || elapsed >= AUTO_TURN_MS) {
        surveyEnter(g_phase == PH_TURN_AROUND ? PH_RETURN : PH_IDLE, now);
      }
      break;

    case PH_RETURN:
      if (g_blocked) { g_ret_last = now; break; }
      if (g_dir != DIR_FWD) {
        motionRequest(DIR_FWD, now);
        g_ret_last = now;
        break;
      }
      g_ret_ms += now - g_ret_last;
      g_ret_last = now;
      if (g_ret_ms >= g_fwd_ms) surveyEnter(PH_TURN_BACK, now);
      break;

    case PH_IDLE: break;
  }
}

enum class Cmd : uint8_t {
  NONE, MOVE, COLLECT, STATUS, BEEP, PING, AUTO, SPEED, HELP, UNKNOWN
};

struct Request {
  Cmd kind = Cmd::NONE;
  Dir dir  = DIR_STOP;
  int arg  = 0;
  char token[24] = {0};
};

bool parseDir(const char* s, Dir& out) {
  if (ieq(s, "stop"))                       { out = DIR_STOP;  return true; }
  if (ieq(s, "fwd") || ieq(s, "forward"))   { out = DIR_FWD;   return true; }
  if (ieq(s, "back") || ieq(s, "backward")) { out = DIR_BACK;  return true; }
  if (ieq(s, "left"))                       { out = DIR_LEFT;  return true; }
  if (ieq(s, "right"))                      { out = DIR_RIGHT; return true; }
  return false;
}

void copyStr(char* dst, uint8_t sz, const char* src) {
  if (!sz) return;
  uint8_t i = 0;
  while (src[i] && i < sz - 1) { dst[i] = src[i]; ++i; }
  dst[i] = 0;
}

bool isOwn(const char* t) {
  return t[0] == '#' || !strcmp(t, "OK") || !strcmp(t, "ERR") ||
         !strcmp(t, "DATA") || !strcmp(t, "STATE") || !strcmp(t, "EVT");
}

bool parseCmd(const char* line, Request& out) {
  out.kind = Cmd::UNKNOWN;
  out.dir  = DIR_STOP;
  out.arg  = 0;
  out.token[0] = 0;
  if (!line) return false;

  char buf[LINE_MAX];
  copyStr(buf, sizeof(buf), line);
  char* txt = trim(buf);
  if (!txt[0]) { out.kind = Cmd::NONE; return false; }

  char* args = splitFirst(txt);
  copyStr(out.token, sizeof(out.token), txt);
  if (isOwn(txt)) { out.kind = Cmd::NONE; return false; }

  if (ieq(txt, "move")) {
    char* rest = splitFirst(args);
    if (!parseDir(args, out.dir)) return false;
    int sp = 0;
    if (rest[0] && toInt(rest, sp)) out.arg = constrain(sp, SPD_MIN, SPD_MAX);
    out.kind = Cmd::MOVE;
    return true;
  }
  if (ieq(txt, "collect") || ieq(txt, "data"))  { out.kind = Cmd::COLLECT; return true; }
  if (ieq(txt, "status")  || ieq(txt, "state")) { out.kind = Cmd::STATUS;  return true; }
  if (ieq(txt, "beep"))                         { out.kind = Cmd::BEEP;    return true; }
  if (ieq(txt, "ping"))                         { out.kind = Cmd::PING;    return true; }
  if (ieq(txt, "help"))                         { out.kind = Cmd::HELP;    return true; }
  if (ieq(txt, "speed")) {
    int sp = 0;
    if (!toInt(args, sp)) return false;
    out.arg  = constrain(sp, SPD_MIN, SPD_MAX);
    out.kind = Cmd::SPEED;
    return true;
  }
  if (ieq(txt, "auto") || ieq(txt, "survey")) {
    if (ieq(args, "done")) { out.kind = Cmd::NONE; return false; }
    out.kind = Cmd::AUTO;
    return true;
  }

  out.kind = Cmd::UNKNOWN;
  return false;
}

void sendState() {
  rpState(g_dir, g_req, g_speed, g_dist_cm, g_blocked, g_temp, g_hum, millis());
}

void sendData() {
  int t = 0, h = 0;
  if (!readTemp(t, h)) { Serial.println(F("ERR collect why=sensor")); return; }
  rpData(t, h, g_dist_cm, g_blocked, g_dir);
}

void printHelp() {
  note(F("move <fwd|back|left|right|stop> [speed]"));
  note(F("speed <60..255>"));
  note(F("collect | status | beep | ping | auto | help"));
}

void handleLine(const char* line) {
  Request r;
  parseCmd(line, r);
  if (r.kind == Cmd::NONE) return;
  if (r.kind == Cmd::MOVE) surveyAbort();

  switch (r.kind) {
    case Cmd::NONE: break;

    case Cmd::MOVE: {
      if (r.arg > 0) g_base = (uint8_t)r.arg;
      if (motionRequest(r.dir, millis())) {
        Serial.print(F("OK move"));
        kv(F("m"), nameOf(r.dir));
        kv(F("s"), g_speed ? g_speed : g_base);
        Serial.println();
      }
      break;
    }
    case Cmd::COLLECT: sendData(); break;
    case Cmd::STATUS:  sendState(); break;

    case Cmd::BEEP:
      tone(PIN_BUZZER, 2000, 500);
      Serial.println(F("OK beep"));
      break;

    case Cmd::PING:
      Serial.println(F("OK ping"));
      break;

    case Cmd::SPEED:
      g_base = (uint8_t)r.arg;
      Serial.print(F("OK speed")); kv(F("s"), g_base); Serial.println();
      break;

    case Cmd::HELP:
      printHelp();
      Serial.println(F("OK help"));
      break;

    case Cmd::AUTO:
      if (surveyStart(millis())) Serial.println(F("OK auto"));
      else { Serial.print(F("ERR auto")); kv(F("why"), F("busy")); Serial.println(); }
      break;

    default:
      Serial.print(F("ERR unknown")); kv(F("token"), r.token); Serial.println();
      break;
  }
}

void pumpSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      g_line[g_line_len] = 0;
      g_line_len = 0;
      handleLine(g_line);
      continue;
    }
    if (g_line_len < LINE_MAX - 1) g_line[g_line_len++] = c;
  }
}

void reportRange(unsigned long now) {
  if (g_block_changed) { g_block_changed = false; return; }
  if (now - g_log_last < LOG_MS) return;
  g_log_last = now;

  if (g_dist_cm <= 0) note(F("no range data"));
  else if (g_blocked) {
    Serial.print(F("# blocked: ")); Serial.print(g_dist_cm);
    Serial.print(F(" cm <= ")); Serial.print(BLOCK_CM);
    Serial.println(F(" cm"));
  } else {
    Serial.print(F("# free: ")); Serial.print(g_dist_cm);
    Serial.println(F(" cm"));
  }
}

void setup() {
  Serial.begin(BAUD);
  pinMode(PIN_BUZZER, OUTPUT);

  pinMode(PIN_L_PWM, OUTPUT); pinMode(PIN_L_FWD, OUTPUT); pinMode(PIN_L_BACK, OUTPUT);
  pinMode(PIN_R_PWM, OUTPUT); pinMode(PIN_R_FWD, OUTPUT); pinMode(PIN_R_BACK, OUTPUT);
  motorLR(0, 0);

  g_dht.begin();

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  digitalWrite(PIN_TRIG, LOW);
  g_range_last = millis();

  Serial.print(F("# car firmware, build 7, "));
  Serial.print(BAUD);
  Serial.println(F(" baud"));
  printHelp();
  sendState();
}

void loop() {
  unsigned long now = millis();

  pumpSerial();
  updateRange(now);
  surveyUpdate(now, g_dist_cm);
  motionUpdate(now, g_dist_cm);

  if (g_dist_changed) {
    g_dist_changed = false;
    reportRange(now);
  }
}