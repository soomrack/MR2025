#include "imu.h"
#include "includefile.h"
#include <avr/interrupt.h>
#include <util/delay.h>
#include <math.h>

#define BMI160_ADDR     0x69

#define REG_CHIP_ID     0x00
#define REG_PMU_STATUS  0x03
#define REG_GYR_X_LSB   0x0C
#define REG_GYR_CONF    0x42
#define REG_GYR_RANGE   0x43
#define REG_CMD         0x7E

#define CHIP_ID_BMI160  0xD1

#define IMU_GZ_MAX_DPS  500.0f

#define TWS_START_OK        0x08
#define TWS_RESTART_OK      0x10
#define TWS_MT_SLA_ACK      0x18
#define TWS_MT_DATA_ACK     0x28
#define TWS_MR_SLA_ACK      0x40

#define TWI_TIMEOUT 40000

static void hexbyte(uint8_t v) {
    const char *h = "0123456789ABCDEF";
    uart_putc(h[v >> 4]);
    uart_putc(h[v & 0xF]);
}

static bool twi_wait_twint(void) {
    uint16_t t = 0;
    while (!(TWCR & (1 << TWINT))) {
        if (++t > TWI_TIMEOUT) return false;
    }
    return true;
}

static void twi_init(void) {
    TWSR = 0x00;
    TWBR = 152;
    PORTC |= (1 << PC4) | (1 << PC5);
}

static bool twi_start(void) {
    TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
    if (!twi_wait_twint()) return false;
    uint8_t st = TWSR & 0xF8;
    return (st == TWS_START_OK || st == TWS_RESTART_OK);
}

static void twi_stop(void) {
    TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
    uint16_t t = 0;
    while ((TWCR & (1 << TWSTO)) && t < TWI_TIMEOUT) ++t;
}

static uint8_t twi_write(uint8_t b) {
    TWDR = b;
    TWCR = (1 << TWINT) | (1 << TWEN);
    if (!twi_wait_twint()) return 0xFF;
    return TWSR & 0xF8;
}

static uint8_t twi_read_ack(void) {
    TWCR = (1 << TWINT) | (1 << TWEN) | (1 << TWEA);
    twi_wait_twint();
    return TWDR;
}

static uint8_t twi_read_nack(void) {
    TWCR = (1 << TWINT) | (1 << TWEN);
    twi_wait_twint();
    return TWDR;
}

static bool i2c_probe(uint8_t addr) {
    if (!twi_start()) { twi_stop(); return false; }
    uint8_t st = twi_write(addr << 1);
    twi_stop();
    return (st == TWS_MT_SLA_ACK);
}

static void i2c_scan(void) {
    uart_puts("# i2c scan: ");
    uint8_t found = 0;
    for (uint8_t a = 0x08; a < 0x78; ++a) {
        if (i2c_probe(a)) {
            uart_puts("0x");
            hexbyte(a);
            uart_putc(' ');
            ++found;
        }
    }
    if (!found) uart_puts("(nothing)");
    uart_puts("\n");
}

static bool bmi_write(uint8_t reg, uint8_t val) {
    if (!twi_start())                       { twi_stop(); return false; }
    uint8_t st = twi_write(BMI160_ADDR << 1);
    if (st != TWS_MT_SLA_ACK)               { twi_stop(); return false; }
    st = twi_write(reg);
    if (st != TWS_MT_DATA_ACK)              { twi_stop(); return false; }
    st = twi_write(val);
    if (st != TWS_MT_DATA_ACK)              { twi_stop(); return false; }
    twi_stop();
    return true;
}

static bool bmi_read(uint8_t reg, uint8_t *buf, uint8_t n) {
    if (!twi_start())                       { twi_stop(); return false; }
    uint8_t st = twi_write(BMI160_ADDR << 1);
    if (st != TWS_MT_SLA_ACK)               { twi_stop(); return false; }
    st = twi_write(reg);
    if (st != TWS_MT_DATA_ACK)              { twi_stop(); return false; }
    twi_stop();
    _delay_us(20);

    if (!twi_start())                       return false;
    st = twi_write((BMI160_ADDR << 1) | 1);
    if (st != TWS_MR_SLA_ACK)               { twi_stop(); return false; }
    for (uint8_t i = 0; i < n - 1; ++i) buf[i] = twi_read_ack();
    buf[n - 1] = twi_read_nack();
    twi_stop();
    return true;
}

static bool bmi_read_u8(uint8_t reg, uint8_t *out) {
    return bmi_read(reg, out, 1);
}

static volatile float    g_yaw_deg = 0.0f;
static volatile float    g_gyro_z  = 0.0f;
static volatile int16_t  g_bias_z  = 0;
static volatile uint32_t g_last_ms = 0;
static bool              g_present = false;

bool  imu_is_present(void)   { return g_present; }
float imu_yaw_deg(void)      { return g_yaw_deg; }
float imu_gyro_z_dps(void)   { return g_gyro_z; }

void imu_init(void) {
    twi_init();
    _delay_ms(100);

    i2c_scan();

    if (!i2c_probe(BMI160_ADDR)) {
        uart_puts("# imu: 0x");
        hexbyte(BMI160_ADDR);
        uart_puts(" not on bus\n");
        g_present = false;
        return;
    }

    uint8_t id = 0;
    bool ok = bmi_read_u8(REG_CHIP_ID, &id);
    uart_puts("# imu chip_id=0x");
    hexbyte(id);
    uart_puts(ok ? "" : " (read fail)");
    uart_puts("\n");

    g_present = ok && (id == CHIP_ID_BMI160);
    if (!g_present) {
        uart_puts("# imu: not BMI160 (expected 0xD1), skipping\n");
        return;
    }

    bmi_write(0x41, 0x00);
    bmi_write(0x40, 0x28);
    _delay_ms(10);
    bmi_write(REG_CMD, 0x11);
    _delay_ms(100);

    bmi_write(REG_GYR_RANGE, 0x02);
    bmi_write(REG_GYR_CONF,  0x29);
    _delay_ms(10);
    bmi_write(REG_CMD, 0x15);
    _delay_ms(200);

    uint8_t pmu = 0;
    bmi_read_u8(REG_PMU_STATUS, &pmu);
    uart_puts("# imu pmu_status=0x");
    hexbyte(pmu);
    uart_puts("\n");

    uint8_t chk_range = 0, chk_conf = 0;
    bmi_read_u8(REG_GYR_RANGE, &chk_range);
    bmi_read_u8(REG_GYR_CONF,  &chk_conf);
    uart_puts("# imu gyr_range=0x");
    hexbyte(chk_range);
    uart_puts(" gyr_conf=0x");
    hexbyte(chk_conf);
    uart_puts(" (want 0x02 / 0x29)\n");

    g_last_ms = millis();
}

void imu_calibrate(void) {
    if (!g_present) return;

    _delay_ms(500);

    int32_t acc = 0;
    int used = 0;
    const int N = 200;

    for (int i = 0; i < N; ++i) {
        uint8_t b[6];
        if (bmi_read(REG_GYR_X_LSB, b, 6)) {
            int16_t gz = (int16_t)((uint16_t)b[4] | ((uint16_t)b[5] << 8));
            acc += gz;
            ++used;
        }
        _delay_ms(5);
    }
    g_bias_z = used ? (int16_t)(acc / used) : 0;

    uart_puts("# bias_z=");
    uart_putint(g_bias_z);
    uart_puts(" used=");
    uart_putint(used);
    uart_puts("/200\n");
}

void imu_update(void) {
    if (!g_present) return;

    uint32_t now = millis();
    if ((uint32_t)(now - g_last_ms) < 20) return;
    uint32_t dt_ms = now - g_last_ms;
    g_last_ms = now;

    uint8_t b[6] = {0,0,0,0,0,0};
    if (!bmi_read(REG_GYR_X_LSB, b, 6)) return;

    int16_t gz_raw = (int16_t)((uint16_t)b[4] | ((uint16_t)b[5] << 8));
    int16_t gz = gz_raw - g_bias_z;

    float gz_dps = (float)gz / 65.6f;

    if (fabsf(gz_dps) > IMU_GZ_MAX_DPS) return;

    g_gyro_z = gz_dps;
    if (dt_ms < 500) g_yaw_deg += g_gyro_z * (dt_ms / 1000.0f);
}