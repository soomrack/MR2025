#ifndef INCLUDEFILE_H
#define INCLUDEFILE_H

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/delay.h>

#ifndef F_CPU
#define F_CPU 16000000UL
#endif

#define PIN_L_PWM   6
#define PIN_L_FWD   7
#define PIN_L_BACK  8
#define PIN_R_PWM   5
#define PIN_R_FWD   3
#define PIN_R_BACK  4
#define PIN_BUZZER  9
#define PIN_DHT     2
#define PIN_TRIG    10
#define PIN_ECHO    11

#define SPD_MIN   160
#define SPD_MAX   255
#define SPD_DEF   160
#define SPD_TURN  90

#define OFFSET_L  -30
#define OFFSET_R  0

#define TURN_MS      200UL
#define UTURN_DEG    180
#define AUTO_TURN_MS 8000UL
#define TURN_STUCK_MS 2000UL
#define SETTLE_MS    100UL
#define UTURN_COUNT  2


#define TURN_KP              1.5f
#define TURN_KD              0.30f

#define SPD_TURN_MIN         80
#define SPD_TURN_MAX         150

#define TURN_TOL_DEG         2.0f
#define TURN_GYRO_TOL_DPS    10.0f
#define TURN_U_DEADZONE      3.0f

#define TURN_MAX_MS          6000UL

#define HEADING_KP           1.2f
#define HEADING_DEADBAND_DEG 3.0f
#define HEADING_MAX_FRAC     0.40f

#define BLOCK_CM     20
#define UNBLOCK_CM   23

#define POLL_MS         100UL
#define ECHO_TIMEOUT_US 12000
#define SAMPLES         3

#define DHT_MIN_MS   1000UL
#define AUTO_MAX_MS  15000UL

#define FAIL_LIMIT 3
#define LOG_MS     500UL

#define BAUD     115200
#define LINE_MAX 64

#define INPUT  0
#define OUTPUT 1
#define LOW    0
#define HIGH   1

#define CONSTRAIN(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))

typedef enum { DIR_STOP, DIR_FWD, DIR_BACK, DIR_LEFT, DIR_RIGHT } Dir;
typedef enum { S_STARTUP, S_CMD, S_OBSTACLE, S_TURN_DONE, S_AUTO_DONE } StopR;
typedef enum { SNS_TEMP, SNS_RANGE } Sns;
typedef enum { F_TIMEOUT, F_RANGE, F_NOECHO } Fault;
typedef enum { PH_IDLE, PH_FWD, PH_TURN_AROUND, PH_RETURN, PH_TURN_BACK } Phase;
typedef enum { RS_OK, RS_TIMEOUT, RS_BAD_RANGE } RS;

typedef enum {
    CMD_NONE, CMD_MOVE, CMD_COLLECT, CMD_STATUS,
    CMD_BEEP, CMD_PING, CMD_AUTO, CMD_SPEED, CMD_HELP,
    CMD_TURN,
    CMD_UNKNOWN
} Cmd;

typedef struct {
    Cmd  kind;
    Dir  dir;
    int  arg;
    bool cont;
    char token[24];
} Request;

void setup(void);
void loop(void);

uint32_t millis(void);
void     uart_init(uint32_t baud);
void     uart_putc(char c);
void     uart_puts(const char *s);
void     uart_putint(int32_t v);
void     uart_putulong(uint32_t v);
int      uart_available(void);
char     uart_getc(void);

void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t val);
uint8_t digitalRead(uint8_t pin);

void analogWrite(uint8_t pin, uint8_t val);
void pwm_init(void);

void buzzer_tone(uint16_t freq_hz, uint16_t duration_ms);

#endif