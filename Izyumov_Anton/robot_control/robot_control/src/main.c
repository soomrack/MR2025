#include "includefile.h"
#include "imu.h"
#include <math.h>

uint8_t  g_base          = SPD_DEF;
uint8_t  g_speed         = 0;
Dir      g_dir           = DIR_STOP;
Dir      g_req           = DIR_STOP;
bool     g_blocked       = true;
bool     g_block_changed = false;
StopR    g_stop_reason   = S_STARTUP;
uint32_t g_turn_deadline = 0;
bool     g_turn_done     = false;

float    g_turn_target_deg   = 0.0f;
float    g_turn_start_deg    = 0.0f;
uint32_t g_turn_start_ms     = 0;
bool     g_turn_angle_active = false;

float    g_heading_target_deg = 0.0f;
bool     g_heading_active     = false;

int      g_dist_cm       = 0;
bool     g_dist_changed  = false;
bool     g_range_down    = false;
uint8_t  g_range_fails   = 0;
uint32_t g_range_last    = 0;

int      g_temp = 0, g_hum = 0;
bool     g_temp_has = false, g_temp_down = false;
uint8_t  g_temp_fails = 0;
uint32_t g_temp_last = 0;
Fault    g_temp_fault = F_TIMEOUT;

Phase    g_phase = PH_IDLE;
uint32_t g_phase_start = 0;
uint32_t g_fwd_ms = 0, g_ret_ms = 0;
uint32_t g_fwd_last = 0, g_ret_last = 0;
uint8_t  g_uturn_done = 0;
bool     g_uturn_in_flight = false;

bool     g_mission_lock = false;

char     g_line[LINE_MAX];
uint8_t  g_line_len = 0;

uint32_t g_log_last = 0;

#define UBRR_VAL ((F_CPU / (8UL * BAUD)) - 1)

#define RX_BUF_SIZE 128
static volatile uint8_t rx_buf[RX_BUF_SIZE];
static volatile uint8_t rx_head = 0;
static volatile uint8_t rx_tail = 0;

ISR(USART_RX_vect) {
    uint8_t c  = UDR0;
    uint8_t nh = (uint8_t)((rx_head + 1) & (RX_BUF_SIZE - 1));
    if (nh != rx_tail) {
        rx_buf[rx_head] = c;
        rx_head = nh;
    }
}

void uart_init(uint32_t baud) {
    (void)baud;
    UCSR0A = (1 << U2X0);
    UBRR0H = (uint8_t)(UBRR_VAL >> 8);
    UBRR0L = (uint8_t)(UBRR_VAL & 0xFF);
    UCSR0B = (1 << TXEN0) | (1 << RXEN0) | (1 << RXCIE0);
    UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);
}

void uart_putc(char c) {
    while (!(UCSR0A & (1 << UDRE0))) { }
    UDR0 = (uint8_t)c;
}

void uart_puts(const char *s) {
    while (*s) uart_putc(*s++);
}

void uart_putint(int32_t v) {
    char buf[12];
    uint8_t i = 0;
    bool neg = (v < 0);
    uint32_t u = neg ? (uint32_t)(-v) : (uint32_t)v;
    if (u == 0) { uart_putc('0'); return; }
    while (u) { buf[i++] = (char)('0' + (u % 10)); u /= 10; }
    if (neg) uart_putc('-');
    while (i) uart_putc(buf[--i]);
}

void uart_putulong(uint32_t u) {
    char buf[11];
    uint8_t i = 0;
    if (u == 0) { uart_putc('0'); return; }
    while (u) { buf[i++] = (char)('0' + (u % 10)); u /= 10; }
    while (i) uart_putc(buf[--i]);
}

int uart_available(void) {
    return rx_head != rx_tail;
}

char uart_getc(void) {
    while (rx_head == rx_tail) { }
    char c = (char)rx_buf[rx_tail];
    rx_tail = (uint8_t)((rx_tail + 1) & (RX_BUF_SIZE - 1));
    return c;
}

volatile uint32_t g_millis = 0;
static volatile uint16_t g_ms_acc = 0;

ISR(TIMER0_OVF_vect) {
    g_ms_acc += 1024;
    if (g_ms_acc >= 1000) {
        g_ms_acc -= 1000;
        g_millis++;
    }
}

uint32_t millis(void) {
    uint32_t m;
    uint8_t sreg = SREG;
    cli();
    m = g_millis;
    SREG = sreg;
    return m;
}

void pinMode(uint8_t pin, uint8_t mode) {
    volatile uint8_t *ddr = NULL;
    uint8_t bit = 0;
    switch (pin) {
        case 2:  ddr = &DDRD; bit = PD2; break;
        case 3:  ddr = &DDRD; bit = PD3; break;
        case 4:  ddr = &DDRD; bit = PD4; break;
        case 5:  ddr = &DDRD; bit = PD5; break;
        case 6:  ddr = &DDRD; bit = PD6; break;
        case 7:  ddr = &DDRD; bit = PD7; break;
        case 8:  ddr = &DDRB; bit = PB0; break;
        case 9:  ddr = &DDRB; bit = PB1; break;
        case 10: ddr = &DDRB; bit = PB2; break;
        case 11: ddr = &DDRB; bit = PB3; break;
        default: return;
    }
    if (mode == OUTPUT) *ddr |= (1 << bit);
    else                *ddr &= (uint8_t)~(1 << bit);
}

void digitalWrite(uint8_t pin, uint8_t val) {
    volatile uint8_t *port = NULL;
    uint8_t bit = 0;
    switch (pin) {
        case 2:  port = &PORTD; bit = PD2; break;
        case 3:  port = &PORTD; bit = PD3; break;
        case 4:  port = &PORTD; bit = PD4; break;
        case 5:  port = &PORTD; bit = PD5; break;
        case 6:  port = &PORTD; bit = PD6; break;
        case 7:  port = &PORTD; bit = PD7; break;
        case 8:  port = &PORTB; bit = PB0; break;
        case 9:  port = &PORTB; bit = PB1; break;
        case 10: port = &PORTB; bit = PB2; break;
        case 11: port = &PORTB; bit = PB3; break;
        default: return;
    }
    if (val) *port |= (1 << bit);
    else     *port &= (uint8_t)~(1 << bit);
}

uint8_t digitalRead(uint8_t pin) {
    switch (pin) {
        case 2:  return (PIND >> PD2) & 1;
        case 3:  return (PIND >> PD3) & 1;
        case 4:  return (PIND >> PD4) & 1;
        case 5:  return (PIND >> PD5) & 1;
        case 6:  return (PIND >> PD6) & 1;
        case 7:  return (PIND >> PD7) & 1;
        case 8:  return (PINB >> PB0) & 1;
        case 9:  return (PINB >> PB1) & 1;
        case 10: return (PINB >> PB2) & 1;
        case 11: return (PINB >> PB3) & 1;
    }
    return 0;
}

void pwm_init(void) {
    DDRD |= (1 << PD5) | (1 << PD6);
    TCCR0A = (1 << COM0A1) | (1 << COM0B1) | (1 << WGM01) | (1 << WGM00);
    TCCR0B = (1 << CS01) | (1 << CS00);
    TIMSK0 = (1 << TOIE0);
}

void analogWrite(uint8_t pin, uint8_t val) {
    if (pin == 5)      OCR0B = val;
    else if (pin == 6) OCR0A = val;
}

static void timer1_init(void) {
    TCCR1A = 0;
    TCCR1B = (1 << CS11);
}

static inline uint16_t timer1_read(void) {
    uint8_t lo = TCNT1L;
    uint8_t hi = TCNT1H;
    return ((uint16_t)hi << 8) | lo;
}

volatile uint16_t g_buzzer_ticks = 0;

ISR(TIMER2_COMPA_vect) {
    if (g_buzzer_ticks == 0) {
        TCCR2B = 0;
        TIMSK2 = 0;
        PORTB &= (uint8_t)~(1 << PB1);
        return;
    }
    PORTB ^= (1 << PB1);
    g_buzzer_ticks--;
}

void buzzer_tone(uint16_t freq_hz, uint16_t duration_ms) {
    if (freq_hz == 0) return;
    uint32_t ocr = F_CPU / (2UL * 32UL * freq_hz);
    if (ocr == 0) ocr = 1;
    if (ocr > 256) ocr = 256;
    OCR2A = (uint8_t)(ocr - 1);

    uint32_t toggles = (uint32_t)2 * freq_hz * duration_ms / 1000UL;
    if (toggles > 0xFFFF) toggles = 0xFFFF;
    g_buzzer_ticks = (uint16_t)toggles;

    TCCR2A = (1 << WGM21);
    TCCR2B = (1 << CS21) | (1 << CS20);
    TIMSK2 = (1 << OCIE2A);
}

static int dht_read_raw(int *temp, int *hum) {
    uint8_t data[5] = {0};

    DDRD  |= (1 << PD2);
    PORTD &= (uint8_t)~(1 << PD2);
    _delay_ms(20);
    PORTD |= (1 << PD2);
    DDRD  &= (uint8_t)~(1 << PD2);

    uint16_t t;
    t = 0; while (PIND & (1 << PD2)) { if (++t > 200) return -1; _delay_us(1); }
    t = 0; while (!(PIND & (1 << PD2))) { if (++t > 200) return -1; _delay_us(1); }
    t = 0; while (PIND & (1 << PD2)) { if (++t > 200) return -1; _delay_us(1); }

    for (uint8_t i = 0; i < 40; ++i) {
        t = 0; while (PIND & (1 << PD2)) { if (++t > 100) return -1; _delay_us(1); }
        t = 0; while (!(PIND & (1 << PD2))) { if (++t > 100) return -1; _delay_us(1); }
        uint16_t hi = 0;
        while (PIND & (1 << PD2)) {
            hi++;
            _delay_us(1);
            if (hi > 100) break;
        }
        data[i >> 3] <<= 1;
        if (hi > 40) data[i >> 3] |= 1;
    }

    uint8_t sum = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
    if (sum != data[4]) return -2;

    *hum  = data[0];
    *temp = data[2];
    return 0;
}

static uint16_t pulse_in_pb3(uint16_t timeout_us) {
    uint16_t timeout_ticks = timeout_us * 2;
    uint16_t start;

    start = timer1_read();
    while (!(PINB & (1 << PB3))) {
        if ((uint16_t)(timer1_read() - start) > timeout_ticks) return 0;
    }
    uint16_t t1 = timer1_read();
    while (PINB & (1 << PB3)) {
        if ((uint16_t)(timer1_read() - t1) > timeout_ticks) return 0;
    }
    return (uint16_t)(timer1_read() - t1);
}

static int read_once_cm(void) {
    PORTB &= (uint8_t)~(1 << PB2);
    _delay_us(2);
    PORTB |= (1 << PB2);
    _delay_us(10);
    PORTB &= (uint8_t)~(1 << PB2);

    uint16_t ticks = pulse_in_pb3(ECHO_TIMEOUT_US);
    if (ticks == 0) return -1;
    int cm = (int)(ticks / 116);
    return (cm >= 2 && cm <= 400) ? cm : -1;
}

static int read_median_cm(void) {
    int s[SAMPLES];
    uint8_t n = 0;
    for (uint8_t i = 0; i < SAMPLES; ++i) {
        int cm = read_once_cm();
        if (cm > 0) s[n++] = cm;
        _delay_us(600);
    }
    if (n == 0) return -1;
    if (n == 1) return s[0];
    if (n == 2) return (s[0] + s[1]) / 2;
    if (s[0] > s[1]) { int t = s[0]; s[0] = s[1]; s[1] = t; }
    if (s[1] > s[2]) s[1] = s[2];
    if (s[0] > s[1]) s[1] = s[0];
    return s[1];
}

static inline uint8_t clamp_spd(int s) {
    return (uint8_t)CONSTRAIN(s, SPD_MIN, SPD_MAX);
}

static void motor_one(uint8_t pwm, uint8_t fwd, uint8_t back, int s) {
    digitalWrite(fwd,  s > 0);
    digitalWrite(back, s < 0);
    int a = (s < 0) ? -s : s;
    analogWrite(pwm, (uint8_t)a);
}

static void motor_lr(int l, int r) {
    motor_one(PIN_L_PWM, PIN_L_FWD, PIN_L_BACK, l);
    motor_one(PIN_R_PWM, PIN_R_FWD, PIN_R_BACK, r);
}

static void apply_dir(Dir d, uint8_t speed) {
    uint8_t tgt = speed ? speed
                : (d == DIR_LEFT || d == DIR_RIGHT) ? SPD_TURN : g_base;
    tgt = clamp_spd(tgt);
    int L = tgt + OFFSET_L;
    int R = tgt + OFFSET_R;

    switch (d) {
        case DIR_STOP:  motor_lr(0, 0);   g_speed = 0;   break;
        case DIR_FWD:   motor_lr( L,  R); g_speed = tgt; break;
        case DIR_BACK:  motor_lr(-L, -R); g_speed = tgt; break;
        case DIR_LEFT:  motor_lr(-L,  R); g_speed = tgt; break;
        case DIR_RIGHT: motor_lr( L, -R); g_speed = tgt; break;
    }
    g_dir = d;
}

static const char *name_of_dir(Dir d) {
    switch (d) {
        case DIR_STOP:  return "stop";
        case DIR_FWD:   return "fwd";
        case DIR_BACK:  return "back";
        case DIR_LEFT:  return "left";
        case DIR_RIGHT: return "right";
    }
    return "?";
}
static const char *name_of_stopr(StopR r) {
    switch (r) {
        case S_STARTUP:   return "startup";
        case S_CMD:       return "command";
        case S_OBSTACLE:  return "obstacle";
        case S_TURN_DONE: return "turn_done";
        case S_AUTO_DONE: return "auto_done";
    }
    return "?";
}
static const char *name_of_sns(Sns s) {
    return (s == SNS_TEMP) ? "temp" : "range";
}
static const char *name_of_fault(Fault f) {
    switch (f) {
        case F_TIMEOUT: return "timeout";
        case F_RANGE:   return "out_of_range";
        case F_NOECHO:  return "no_echo";
    }
    return "?";
}

#define KV_INT(key, val)  do { uart_putc(' '); uart_puts(key); uart_putc('='); uart_putint((int32_t)(val)); } while (0)
#define KV_UL(key, val)   do { uart_putc(' '); uart_puts(key); uart_putc('='); uart_putulong((uint32_t)(val)); } while (0)
#define KV_STR(key, val)  do { uart_putc(' '); uart_puts(key); uart_putc('='); uart_puts(val); } while (0)

static void evt_blocked(int d, int lim) {
    uart_puts("EVT blocked"); KV_INT("d", d); KV_INT("lim", lim); uart_puts("\n");
}
static void evt_unblocked(int d, int lim) {
    uart_puts("EVT unblocked"); KV_INT("d", d); KV_INT("lim", lim); uart_puts("\n");
}
static void evt_move(Dir d, int s) {
    uart_puts("EVT move"); KV_STR("m", name_of_dir(d)); KV_INT("s", s); uart_puts("\n");
}
static void evt_stop(StopR r) {
    uart_puts("EVT stop"); KV_STR("why", name_of_stopr(r)); uart_puts("\n");
}
static void evt_sensor_down(Sns s, Fault f) {
    uart_puts("EVT sensor_down");
    KV_STR("which", name_of_sns(s));
    KV_STR("why",   name_of_fault(f));
    uart_puts("\n");
}
static void evt_sensor_up(Sns s) {
    uart_puts("EVT sensor_up"); KV_STR("which", name_of_sns(s)); uart_puts("\n");
}
static void evt_auto_step(const char *step) {
    uart_puts("EVT auto"); KV_STR("step", step); uart_puts("\n");
}
static void evt_auto_done(void) { uart_puts("EVT auto done\n"); }
static void note(const char *msg) {
    uart_puts("# "); uart_puts(msg); uart_puts("\n");
}

static void rp_data(int t, int h, int d, bool b, Dir m) {
    uart_puts("DATA");
    KV_INT("t", t); KV_INT("h", h); KV_INT("d", d);
    KV_INT("b", (int)b); KV_STR("m", name_of_dir(m));
    uart_puts("\n");
}

static void rp_state(Dir m, Dir r, int s, int d, bool b, int t, int h, uint32_t up) {
    uart_puts("STATE");
    KV_STR("m", name_of_dir(m));
    KV_STR("r", name_of_dir(r));
    KV_INT("s", s); KV_INT("d", d);
    KV_INT("b", (int)b);
    KV_INT("t", t); KV_INT("h", h);
    KV_UL ("up", up);
    KV_INT("yaw", (int)(imu_yaw_deg()    * 10.0f));
    KV_INT("gz",  (int)(imu_gyro_z_dps() * 10.0f));
    uart_puts("\n");
}

static bool read_temp(int *t, int *h) {
    uint32_t now = millis();
    if (g_temp_has && (now - g_temp_last) < DHT_MIN_MS) {
        *t = g_temp; *h = g_hum;
        return true;
    }
    g_temp_last = now;

    int ti = 0, hi = 0;
    int rc = dht_read_raw(&ti, &hi);

    if (rc == 0) {
        if (ti < -40 || ti > 50 || hi > 100) {
            g_temp_fault = F_RANGE;
            uart_puts("ERR sensor");
            KV_STR("which", name_of_sns(SNS_TEMP));
            KV_STR("why",   name_of_fault(F_RANGE));
            KV_INT("v", ti);
            uart_puts("\n");
            if (g_temp_down) return false;
            if (++g_temp_fails < FAIL_LIMIT) return false;
            g_temp_down = true;
            evt_sensor_down(SNS_TEMP, F_RANGE);
            note("temp: bad range");
            return false;
        }
        g_temp_fails = 0;
        if (g_temp_down) { g_temp_down = false; evt_sensor_up(SNS_TEMP); }
        g_temp = ti; g_hum = hi; g_temp_has = true;
        *t = ti; *h = hi;
        return true;
    }

    g_temp_fault = F_TIMEOUT;
    uart_puts("ERR sensor");
    KV_STR("which", name_of_sns(SNS_TEMP));
    KV_STR("why",   name_of_fault(F_TIMEOUT));
    uart_puts("\n");

    if (g_temp_down) return false;
    if (++g_temp_fails < FAIL_LIMIT) return false;
    g_temp_down = true;
    evt_sensor_down(SNS_TEMP, g_temp_fault);
    note("temp: no response");
    return false;
}

static void update_range(uint32_t now) {
    if ((now - g_range_last) < POLL_MS) return;
    g_range_last = now;

    int cm = read_median_cm();
    if (cm > 0) {
        g_range_fails = 0;
        if (g_range_down) { g_range_down = false; evt_sensor_up(SNS_RANGE); }
        if (cm != g_dist_cm) { g_dist_cm = cm; g_dist_changed = true; }
        return;
    }
    if (g_dist_cm != 0) { g_dist_cm = 0; g_dist_changed = true; }
    if (g_range_down) return;
    if (++g_range_fails < FAIL_LIMIT) return;
    g_range_down = true;
    evt_sensor_down(SNS_RANGE, F_NOECHO);
    note("range: no response");
}

static void motion_apply(void) {
    Dir target = g_req;
    if (target == DIR_FWD && g_blocked) {
        target = DIR_STOP;
        if (g_dir != DIR_STOP) g_stop_reason = S_OBSTACLE;
    }
    if (target == g_dir) return;

    if (target == DIR_FWD) {
        g_heading_target_deg = imu_yaw_deg();
        g_heading_active     = true;
    }
    if (target != DIR_FWD) {
        g_heading_active = false;
    }

    apply_dir(target, 0);
    if (target == DIR_STOP) evt_stop(g_stop_reason);
    else                    evt_move(target, g_speed);
}

static void motion_stop(StopR why) {
    g_stop_reason = why;
    g_req = DIR_STOP;
    g_turn_deadline = 0;
    g_heading_active = false;
    motion_apply();
}

static void update_block_state(int cm) {
    if (cm <= 0) return;
    
    bool now_blocked = g_blocked ? (cm < UNBLOCK_CM) : (cm <= BLOCK_CM);
    if (now_blocked == g_blocked) return;
    g_blocked = now_blocked;
    g_block_changed = true;

    if (g_blocked) {
        evt_blocked(cm, BLOCK_CM);
        if (cm <= 0) note("blocked: no range data");
        else {
            uart_puts("# blocked: ");
            uart_putint(cm);
            uart_puts(" cm <= ");
            uart_putint(BLOCK_CM);
            uart_puts(" cm\n");
        }
    } else {
        evt_unblocked(cm, BLOCK_CM);
        uart_puts("# unblocked: "); uart_putint(cm); uart_puts(" cm\n");
        if (g_req == DIR_FWD && g_phase == PH_IDLE) {
            g_req = DIR_STOP;
            note("resend 'move fwd' to continue");
        }
    }
}

static bool motion_request(Dir d, uint32_t now, bool cont) {
    if (d == DIR_FWD && g_blocked) {
        g_req = DIR_FWD;
        uart_puts("ERR move");
        KV_STR("why", "obstacle");
        KV_INT("d", g_dist_cm);
        uart_puts("\n");
        return false;
    }
    if (d == DIR_STOP) g_stop_reason = S_CMD;

    bool same = (d == g_req && d == g_dir);
    g_req = d;

    if (cont) {
        g_turn_deadline = 0;
    } else if (!same) {
        bool turning = (d == DIR_LEFT || d == DIR_RIGHT);
        g_turn_deadline = turning ? (now + TURN_MS) : 0;
    }
    return true;
}

static void motion_update(uint32_t now, int cm) {
    update_block_state(cm);
    if (g_turn_deadline && now >= g_turn_deadline) {
        g_turn_done = true;
        motion_stop(S_TURN_DONE);
    }
    if (g_turn_angle_active) return;
    motion_apply();
}

static void update_angle_turn(void) {
    if (!g_turn_angle_active) return;

    if ((uint32_t)(millis() - g_turn_start_ms) > TURN_MAX_MS) {
        g_turn_angle_active = false;
        g_turn_done = true;
        motion_stop(S_TURN_DONE);
        uart_puts("EVT turn_timeout\n");
        return;
    }

    float delta = imu_yaw_deg() - g_turn_start_deg;
    float error = g_turn_target_deg - delta;
    while (error >  180.0f) error -= 360.0f;
    while (error < -180.0f) error += 360.0f;

    float gyro = imu_gyro_z_dps();

    float u = TURN_KP * error - TURN_KD * gyro;

    float abs_err  = fabsf(error);
    float abs_gyro = fabsf(gyro);

    if (abs_err <= TURN_TOL_DEG && abs_gyro <= TURN_GYRO_TOL_DPS) {
        g_turn_angle_active = false;
        g_turn_done = true;
        motion_stop(S_TURN_DONE);
        uart_puts("EVT turn_done");
        float shown = delta;
        while (shown >  180.0f) shown -= 360.0f;
        while (shown < -180.0f) shown += 360.0f;
        KV_INT("actual", (int)(shown * 10.0f));
        KV_INT("target", (int)(g_turn_target_deg * 10.0f));
        uart_puts("\n");
        return;
    }

    if (fabsf(u) < TURN_U_DEADZONE) {
        motor_lr(0, 0);
        g_speed = 0;
        return;
    }

    float abs_u = fabsf(u);
    if (abs_u < (float)SPD_TURN_MIN) abs_u = (float)SPD_TURN_MIN;
    if (abs_u > (float)SPD_TURN_MAX) abs_u = (float)SPD_TURN_MAX;

    Dir d = (u > 0.0f) ? DIR_LEFT : DIR_RIGHT;
    int spd = (int)abs_u;

    int L = 0, R = 0;
    if (d == DIR_LEFT)  { L = -spd; R =  spd; }
    else                { L =  spd; R = -spd; }

    motor_lr(L + OFFSET_L, R + OFFSET_R);
    g_speed = spd;
    g_dir   = d;
    g_req   = d;
}

static void update_heading_hold(void) {
    if (!g_heading_active) return;
    if (g_dir != DIR_FWD)  return;
    if (g_turn_angle_active) return;

    float yaw = imu_yaw_deg();
    float err = g_heading_target_deg - yaw;
    while (err >  180.0f) err -= 360.0f;
    while (err < -180.0f) err += 360.0f;

    if (fabsf(err) < HEADING_DEADBAND_DEG) return;

    int corr = (int)(HEADING_KP * err);

    int max_corr = (int)(g_base * HEADING_MAX_FRAC);
    if (max_corr < 5) max_corr = 5;
    if (corr >  max_corr) corr =  max_corr;
    if (corr < -max_corr) corr = -max_corr;

    if (corr > -3 && corr < 3) return;

    int L = g_base + OFFSET_L - corr;
    int R = g_base + OFFSET_R + corr;

    const int PWM_FLOOR = 60;
    if (L < PWM_FLOOR) L = PWM_FLOOR;
    if (R < PWM_FLOOR) R = PWM_FLOOR;
    if (L > SPD_MAX)   L = SPD_MAX;
    if (R > SPD_MAX)   R = SPD_MAX;

    motor_lr(L, R);
}

static bool survey_start_imu_turn(int deg) {
    if (!imu_is_present()) return false;
    g_heading_active    = false;
    g_turn_deadline     = 0;
    g_turn_target_deg   = (float)deg;
    g_turn_start_deg    = imu_yaw_deg();
    g_turn_start_ms     = millis();
    g_turn_done         = false;
    g_turn_angle_active = true;
    return true;
}

static void survey_finish(void) {
    g_phase             = PH_IDLE;
    g_mission_lock      = false;
    g_turn_angle_active = false;
    g_heading_active    = false;
    g_uturn_in_flight   = false;
    g_turn_done         = false;
    motion_stop(S_AUTO_DONE);
    evt_auto_done();
}

static void survey_enter(Phase next, uint32_t now) {
    g_phase           = next;
    g_phase_start     = now;
    g_uturn_done      = 0;
    g_uturn_in_flight = false;
    g_turn_done       = false;

    switch (next) {
        case PH_FWD:
            evt_auto_step("forward");
            g_fwd_ms   = 0;
            g_fwd_last = now;
            break;

        case PH_TURN_AROUND:
            evt_auto_step("turn_around");
            break;

        case PH_RETURN:
            evt_auto_step("return");
            g_ret_ms   = 0;
            g_ret_last = now;
            break;

        case PH_TURN_BACK:
            evt_auto_step("turn_back");
            break;

        case PH_IDLE:
            survey_finish();
            break;
    }
}

static bool survey_start(uint32_t now) {
    if (g_phase != PH_IDLE) return false;
    g_mission_lock = true;
    survey_enter(PH_FWD, now);
    return true;
}

static void survey_abort(void) {
    if (g_phase == PH_IDLE) return;
    g_turn_angle_active = false;
    g_heading_active    = false;
    g_phase             = PH_IDLE;
    g_mission_lock      = false;
    evt_auto_step("aborted");
    survey_finish();
}

static void survey_update(uint32_t now, int cm) {
    if (g_phase == PH_IDLE) return;
    uint32_t elapsed = now - g_phase_start;

    switch (g_phase) {

        case PH_FWD: {
            if (cm > 0 && cm <= BLOCK_CM && g_fwd_ms > 150) {
                survey_enter(PH_TURN_AROUND, now);
                break;
            }
            if (elapsed >= AUTO_MAX_MS) {
                survey_enter(PH_TURN_AROUND, now);
                break;
            }
            if (g_blocked) { g_fwd_last = now; break; }
            if (g_dir != DIR_FWD) {
                motion_request(DIR_FWD, now, false);
                g_fwd_last = now;
                break;
            }
            g_fwd_ms  += now - g_fwd_last;
            g_fwd_last = now;
            break;
        }

        case PH_TURN_AROUND:
        case PH_TURN_BACK: {
            if (g_turn_done) {
                g_turn_done = false;
                ++g_uturn_done;
                g_uturn_in_flight = false;

                const uint8_t need = imu_is_present() ? 1 : UTURN_COUNT;
                if (g_uturn_done >= need) {
                    survey_enter(g_phase == PH_TURN_AROUND ? PH_RETURN : PH_IDLE,
                                 now);
                    break;
                }
            }

            if (!g_uturn_in_flight) {
                if (imu_is_present()) {
                    survey_start_imu_turn(UTURN_DEG);
                } else {
                    motion_request(DIR_LEFT, now, false);
                }
                g_uturn_in_flight = true;
            }

            if (elapsed >= TURN_STUCK_MS && g_turn_angle_active) {
                g_turn_angle_active = false;
                g_uturn_in_flight   = false;
                g_turn_done         = false;
                motion_stop(S_TURN_DONE);
                uart_puts("EVT auto turn_stuck\n");
                survey_enter(g_phase == PH_TURN_AROUND ? PH_RETURN : PH_IDLE,
                             now);
            }
            break;
        }

        case PH_RETURN: {
            if (elapsed >= AUTO_MAX_MS + 5000UL) {
                note("return: timeout, aborting");
                survey_enter(PH_TURN_BACK, now);
                break;
            }
            if (g_blocked) {
                g_ret_last = now;
                if (g_dir != DIR_STOP) motion_stop(S_OBSTACLE);
                break;
            }
            if (g_dir != DIR_FWD) {
                motion_request(DIR_FWD, now, false);
                g_ret_last = now;
                break;
            }
            g_ret_ms  += now - g_ret_last;
            g_ret_last = now;
            if (g_ret_ms >= g_fwd_ms) survey_enter(PH_TURN_BACK, now);
            break;
        }

        case PH_IDLE:
            break;
    }
}

static bool ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return !*a && !*b;
}

static char *trim(char *s) {
    if (!s) return s;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *e = 0;
    return s;
}

static bool to_int(const char *s, int *out) {
    if (!s) return false;
    while (*s == ' ') ++s;
    bool neg = (*s == '-');
    if (*s == '-' || *s == '+') ++s;
    if (*s < '0' || *s > '9') return false;
    long v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        if (v > 32000) return false;
        ++s;
    }
    *out = neg ? (int)(-v) : (int)v;
    return true;
}

static char *split_first(char *s) {
    char *sp = strchr(s, ' ');
    if (!sp) return s + strlen(s);
    *sp = 0;
    char *rest = sp + 1;
    while (*rest == ' ') ++rest;
    return rest;
}

static void copy_str(char *dst, uint8_t sz, const char *src) {
    if (!sz) return;
    uint8_t i = 0;
    while (src[i] && i < (uint8_t)(sz - 1)) { dst[i] = src[i]; ++i; }
    dst[i] = 0;
}

static bool is_own(const char *t) {
    return t[0] == '#' ||
           !strcmp(t, "OK")    || !strcmp(t, "ERR") ||
           !strcmp(t, "DATA")  || !strcmp(t, "STATE") ||
           !strcmp(t, "EVT")   || !strcmp(t, "YAW");
}

static bool parse_dir(const char *s, Dir *out) {
    if (ieq(s, "stop"))                       { *out = DIR_STOP;  return true; }
    if (ieq(s, "fwd") || ieq(s, "forward"))   { *out = DIR_FWD;   return true; }
    if (ieq(s, "back") || ieq(s, "backward")) { *out = DIR_BACK;  return true; }
    if (ieq(s, "left"))                       { *out = DIR_LEFT;  return true; }
    if (ieq(s, "right"))                      { *out = DIR_RIGHT; return true; }
    return false;
}

static bool parse_cmd(const char *line, Request *out) {
    out->kind = CMD_UNKNOWN;
    out->dir  = DIR_STOP;
    out->arg  = 0;
    out->cont = false;
    out->token[0] = 0;
    if (!line) return false;

    char buf[LINE_MAX];
    copy_str(buf, sizeof(buf), line);
    char *txt = trim(buf);
    if (!txt[0]) { out->kind = CMD_NONE; return false; }

    char *args = split_first(txt);
    copy_str(out->token, sizeof(out->token), txt);
    if (is_own(txt)) { out->kind = CMD_NONE; return false; }

    if (ieq(txt, "move")) {
        bool isCont = false;
        {
            const char *p = args;
            char fw[8];
            uint8_t n = 0;
            while (*p && *p != ' ' && n < (uint8_t)(sizeof(fw) - 1))
                fw[n++] = *p++;
            fw[n] = 0;
            if (ieq(fw, "cont")) {
                isCont = true;
                while (*p == ' ') ++p;
                args = (char *)p;
            }
        }

        char *rest = split_first(args);
        if (!parse_dir(args, &out->dir)) return false;
        int sp = 0;
        if (rest[0] && to_int(rest, &sp))
            out->arg = CONSTRAIN(sp, SPD_MIN, SPD_MAX);
        out->cont = isCont;
        out->kind = CMD_MOVE;
        return true;
    }
    if (ieq(txt, "turn")) {
        int deg = 0;
        if (!to_int(args, &deg)) return false;
        if (deg < -360 || deg > 360) return false;
        out->arg  = deg;
        out->kind = CMD_TURN;
        return true;
    }
    if (ieq(txt, "collect") || ieq(txt, "data"))  { out->kind = CMD_COLLECT; return true; }
    if (ieq(txt, "status")  || ieq(txt, "state")) { out->kind = CMD_STATUS;  return true; }
    if (ieq(txt, "beep"))                         { out->kind = CMD_BEEP;    return true; }
    if (ieq(txt, "ping"))                         { out->kind = CMD_PING;    return true; }
    if (ieq(txt, "help"))                         { out->kind = CMD_HELP;    return true; }
    if (ieq(txt, "speed")) {
        int sp = 0;
        if (!to_int(args, &sp)) return false;
        out->arg  = CONSTRAIN(sp, SPD_MIN, SPD_MAX);
        out->kind = CMD_SPEED;
        return true;
    }
    if (ieq(txt, "auto") || ieq(txt, "survey")) {
        if (ieq(args, "done")) { out->kind = CMD_NONE; return false; }
        out->kind = CMD_AUTO;
        return true;
    }

    out->kind = CMD_UNKNOWN;
    return false;
}

static void send_state(void) {
    rp_state(g_dir, g_req, g_speed, g_dist_cm, g_blocked, g_temp, g_hum, millis());
}

static void send_data(void) {
    int t = 0, h = 0;
    if (!read_temp(&t, &h)) {
        uart_puts("ERR collect why=sensor\n");
        return;
    }
    rp_data(t, h, g_dist_cm, g_blocked, g_dir);
}

static void print_help(void) {
    note("move <fwd|back|left|right|stop> [speed]");
    note("move cont <fwd|back|left|right> [speed]");
    note("turn <deg>       (PD-доворот по гироскопу, -360..360)");
    note("speed <60..255>");
    note("collect | status | beep | ping | auto | help");
}

static void handle_line(const char *line) {
    Request r;
    parse_cmd(line, &r);
    if (r.kind == CMD_NONE) return;
    if (g_mission_lock) {
        if (r.kind == CMD_MOVE && r.dir == DIR_STOP) {
            survey_abort();
        } else if (r.kind == CMD_MOVE || r.kind == CMD_TURN) {
            uart_puts("ERR ");
            KV_STR("what", r.kind == CMD_MOVE ? "move" : "turn");
            KV_STR("why",  "mission_active");
            uart_puts("\n");
            return;
        }
    }
    if (r.kind == CMD_MOVE) survey_abort();
    if (r.kind == CMD_TURN) survey_abort();

    switch (r.kind) {
        case CMD_NONE: break;

        case CMD_MOVE: {
            if (r.arg > 0) g_base = (uint8_t)r.arg;
            if (motion_request(r.dir, millis(), r.cont)) {
                uart_puts("OK move");
                KV_STR("m", name_of_dir(r.dir));
                KV_INT("s", g_speed ? g_speed : g_base);
                uart_puts("\n");
            }
            break;
        }

        case CMD_TURN: {
            if (r.arg == 0) {
                uart_puts("ERR turn why=zero\n");
                break;
            }
            if (!imu_is_present()) {
                uart_puts("ERR turn why=no_imu\n");
                break;
            }
            g_heading_active = false;
            g_turn_deadline  = 0;

            g_turn_target_deg   = (float)r.arg;
            g_turn_start_deg    = imu_yaw_deg();
            g_turn_start_ms     = millis();
            g_turn_angle_active = true;

            uart_puts("OK turn");
            KV_INT("deg", r.arg);
            uart_puts("\n");
            break;
        }

        case CMD_COLLECT: send_data();  break;
        case CMD_STATUS:  send_state(); break;

        case CMD_BEEP:
            buzzer_tone(2000, 500);
            uart_puts("OK beep\n");
            break;

        case CMD_PING:
            uart_puts("OK ping\n");
            break;

        case CMD_SPEED:
            g_base = (uint8_t)r.arg;
            uart_puts("OK speed"); KV_INT("s", g_base); uart_puts("\n");
            break;

        case CMD_HELP:
            print_help();
            uart_puts("OK help\n");
            break;

        case CMD_AUTO:
            if (survey_start(millis())) uart_puts("OK auto\n");
            else {
                uart_puts("ERR auto"); KV_STR("why", "busy"); uart_puts("\n");
            }
            break;

        default:
            uart_puts("ERR unknown"); KV_STR("token", r.token); uart_puts("\n");
            break;
    }
}

static void pump_serial(void) {
    while (uart_available()) {
        char c = uart_getc();
        if (c == '\r') continue;
        if (c == '\n') {
            g_line[g_line_len] = 0;
            g_line_len = 0;
            handle_line(g_line);
            continue;
        }
        if (g_line_len < LINE_MAX - 1) g_line[g_line_len++] = c;
    }
}

static void report_range(uint32_t now) {
    if (g_block_changed) { g_block_changed = false; return; }
    if ((now - g_log_last) < LOG_MS) return;
    g_log_last = now;

    if (g_dist_cm <= 0) note("no range data");
    else if (g_blocked) {
        uart_puts("# blocked: "); uart_putint(g_dist_cm);
        uart_puts(" cm <= "); uart_putint(BLOCK_CM); uart_puts(" cm\n");
    } else {
        uart_puts("# free: "); uart_putint(g_dist_cm); uart_puts(" cm\n");
    }
}

void setup(void) {
    uart_init(BAUD);

    pinMode(PIN_BUZZER, OUTPUT);
    pinMode(PIN_L_FWD,  OUTPUT);
    pinMode(PIN_L_BACK, OUTPUT);
    pinMode(PIN_R_FWD,  OUTPUT);
    pinMode(PIN_R_BACK, OUTPUT);
    pinMode(PIN_L_PWM,  OUTPUT);
    pinMode(PIN_R_PWM,  OUTPUT);
    pinMode(PIN_TRIG,   OUTPUT);
    pinMode(PIN_ECHO,   INPUT);

    motor_lr(0, 0);

    pwm_init();
    timer1_init();
    sei();

    digitalWrite(PIN_TRIG, LOW);
    g_range_last = millis();

    uart_puts("# car firmware (pure C), build 14, ");
    uart_putulong(BAUD);
    uart_puts(" baud\n");

    imu_init();
    if (imu_is_present()) {
        note("IMU calibration: hold still ~1s");
        imu_calibrate();
        note("IMU ready");
    } else {
        note("IMU not found (check I2C 0x68/0x69, pull-ups, CS->VCC)");
    }

    print_help();
    send_state();
}

void loop(void) {
    uint32_t now = millis();

    imu_update();
    update_angle_turn();
    update_heading_hold();
    pump_serial();
    update_range(now);
    survey_update(now, g_dist_cm);
    motion_update(now, g_dist_cm);

    if (g_dist_changed) {
        g_dist_changed = false;
        report_range(now);
    }

    static uint32_t yaw_tx_last = 0;
    if (now - yaw_tx_last >= 100) {
        yaw_tx_last = now;
        uart_puts("YAW ");
        uart_putint((int32_t)(imu_yaw_deg() * 10.0f));
        uart_puts("\n");
    }

    static uint32_t gyro_log_last = 0;
    if (now - gyro_log_last >= 1000) {
        gyro_log_last = now;
        uart_puts("# gyro gz=");
        uart_putint((int32_t)(imu_gyro_z_dps() * 10));
        uart_puts(" yaw=");
        uart_putint((int32_t)(imu_yaw_deg() * 10));
        uart_puts("\n");
    }
}

int main(void) {
    setup();
    for (;;) loop();
    return 0;
}