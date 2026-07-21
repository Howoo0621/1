/*
 * test_shell.c — UART1 command shell for HIL testing.
 *
 * Wire protocol: ASCII, line-terminated by '\n' (CR is ignored).
 * Every reply line is prefixed "[TS] " so the host parser can ignore
 * the regular debug stream that shares USART1.
 *
 *   PING                            -> [TS] PONG
 *   HELP                            -> [TS] commands: PING|STATUS|MOVE...
 *   STATUS                          -> one K=V line, see status_print()
 *   HALL                            -> active Hall calibration details
 *   MOVE <angle_x100>               -> dispatch CAN CONTROL frame to motor
 *   MOVE_SPEED <angle_x100> <spd>   -> as MOVE but with custom speed/PWM
 *   STOP                            -> emergency stop
 *   CALIB                           -> start calibration sweep
 *   FAULT_CLR                       -> clear protection latches
 *   CAN_QUERY                       -> simulate CAN query frame
 *   CAN_ESTOP                       -> simulate CAN emergency-stop frame
 *   CAN_CTRL <angle_x100> <value>   -> simulate CAN control frame
 *   CAN_CFG <ext_hex> <pwm> <to_s> <rep_s>
 *                                   -> simulate CAN config frame
 *   ID                              -> return current APM32 node id
 *
 *   Angle units in shell commands are degrees * 100 (integer) to avoid
 *   floating point on the wire. e.g. 4500 -> 45.00 deg.
 */

//#define TEST_BUILD

#ifdef TEST_BUILD

#include "test_shell.h"
#include "app_config.h"
#include "adc_service.h"
#include "board_config.h"
#include "can_service.h"
#include "motor_controller.h"
#include "control_protection.h"
#include "sensor_mt6701.h"
#include "system_state.h"
#include "node_id.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_usart.h"
#include "apm32f10x.h"

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define TS_LINE_MAX 96U

#ifdef SENSOR_KTH5502
#define TS_SENSOR_RAW_FULL_SCALE BOARD_KTH5502_FULL_SCALE
#elif defined(MT6701)
#define TS_SENSOR_RAW_FULL_SCALE 16384U
#endif

static motor_ctrl_t *s_motor = NULL;
static char         s_line[TS_LINE_MAX];
static uint8_t      s_line_len = 0U;
static uint16_t     s_gpio_pulse_ms = 0U;
static uint16_t     s_gpio_pulse_pin = 0U;

/* Interrupt-driven RX ring buffer. The control loop calls TestShellPoll() only
 * once per ~10 ms tick, far slower than USART1's single-byte RX register can be
 * refilled at 115200 baud (~87 us/byte), so polling alone drops bytes from a
 * burst. The ISR captures every byte; TestShellPoll() drains the ring. */
#define TS_RX_RING 256U
static volatile uint8_t  s_rx_ring[TS_RX_RING];
static volatile uint16_t s_rx_head = 0U;   /* producer: USART1_IRQHandler */
static volatile uint16_t s_rx_tail = 0U;   /* consumer: TestShellPoll     */

void USART1_IRQHandler(void)
{
    if (USART_ReadIntFlag(USART1, USART_INT_RXBNE) != RESET)
    {
        /* Reading the data register clears RXBNE (and any overrun flag). */
        uint8_t b = (uint8_t)(USART_RxData(USART1) & 0xFFU);
        uint16_t next = (uint16_t)((s_rx_head + 1U) % TS_RX_RING);
        if (next != s_rx_tail)   /* drop on full rather than corrupt the ring */
        {
            s_rx_ring[s_rx_head] = b;
            s_rx_head = next;
        }
    }
}

/* ---------------------- UART helpers (local copies) -------------------- */

static void ts_putc(char ch)
{
    while (USART_ReadStatusFlag(USART1, USART_FLAG_TXBE) == RESET) { }
    USART_TxData(USART1, (uint16_t)ch);
}

static void ts_puts(const char *s)
{
    if (s == NULL) { return; }
    while (*s != '\0') { ts_putc(*s++); }
}

static void ts_put_u32(uint32_t v)
{
    char buf[11];
    uint8_t n = 0U;
    if (v == 0U) { ts_putc('0'); return; }
    while (v > 0U && n < sizeof(buf)) { buf[n++] = (char)('0' + (v % 10U)); v /= 10U; }
    while (n > 0U) { ts_putc(buf[--n]); }
}

static void ts_put_hex32(uint32_t v)
{
    const char *hex = "0123456789abcdef";
    for (int i = 7; i >= 0; --i) {
        ts_putc(hex[(v >> (i * 4)) & 0xF]);
    }
}

static void ts_put_i32(int32_t v)
{
    if (v < 0) { ts_putc('-'); ts_put_u32((uint32_t)(-v)); }
    else       { ts_put_u32((uint32_t)v); }
}

static void ts_put_kv_u(const char *k, uint32_t v)
{
    ts_putc(' '); ts_puts(k); ts_putc('='); ts_put_u32(v);
}

static void ts_put_kv_i(const char *k, int32_t v)
{
    ts_putc(' '); ts_puts(k); ts_putc('='); ts_put_i32(v);
}

#ifdef MT6701
static uint32_t ts_raw_deg_to_count(float raw_deg)
{
    uint32_t raw;

    while (raw_deg >= 360.0f)
    {
        raw_deg -= 360.0f;
    }
    while (raw_deg < 0.0f)
    {
        raw_deg += 360.0f;
    }

    raw = (uint32_t)((raw_deg * (float)TS_SENSOR_RAW_FULL_SCALE / 360.0f) + 0.5f);
    if (raw >= (uint32_t)TS_SENSOR_RAW_FULL_SCALE)
    {
        raw = 0U;
    }
    return raw;
}
#endif

static void ts_reply_begin(void) { ts_puts("[TS] "); }
static void ts_reply_end(void)   { ts_puts("\r\n"); }

static void ts_ok(const char *msg)
{
    ts_reply_begin(); ts_puts("OK ");
    if (msg != NULL) { ts_puts(msg); }
    ts_reply_end();
}

static void ts_err(const char *msg)
{
    ts_reply_begin(); ts_puts("ERR ");
    if (msg != NULL) { ts_puts(msg); }
    ts_reply_end();
}

/* ---------------------- tokenisation ----------------------------------- */

/* Parse signed decimal at *pp, advance *pp past it. Returns 1 on success. */
static uint8_t ts_parse_int(char **pp, int32_t *out)
{
    char *p = *pp;
    int32_t sign = 1, val = 0;
    uint8_t any = 0U;

    while (*p == ' ' || *p == '\t') { p++; }
    if (*p == '-') { sign = -1; p++; }
    else if (*p == '+') { p++; }
    while (*p >= '0' && *p <= '9') { val = val * 10 + (*p - '0'); p++; any = 1U; }
    if (any == 0U) { return 0U; }
    *out = sign * val;
    *pp = p;
    return 1U;
}

/* Parse hex (with or without 0x prefix). Returns 1 on success. */
static uint8_t ts_parse_hex(char **pp, uint32_t *out)
{
    char *p = *pp;
    uint32_t val = 0U;
    uint8_t any = 0U;

    while (*p == ' ' || *p == '\t') { p++; }
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; }
    while (1)
    {
        uint8_t d;
        if (*p >= '0' && *p <= '9') { d = (uint8_t)(*p - '0'); }
        else if (*p >= 'a' && *p <= 'f') { d = (uint8_t)(*p - 'a' + 10); }
        else if (*p >= 'A' && *p <= 'F') { d = (uint8_t)(*p - 'A' + 10); }
        else { break; }
        val = (val << 4) | d;
        p++;
        any = 1U;
    }
    if (any == 0U) { return 0U; }
    *out = val;
    *pp = p;
    return 1U;
}

/* Strip CR, lowercase letters → upper. */
static void ts_normalise(char *p)
{
    while (*p != '\0')
    {
        if (*p == '\r') { *p = '\0'; break; }
        if (*p >= 'a' && *p <= 'z') { *p = (char)(*p - 'a' + 'A'); }
        p++;
    }
}

/* ---------------------- command implementations ------------------------ */

static void cmd_status(void)
{
    float angle = 0.0f;
    uint16_t raw = Mt6701GetLastRawCount();
    uint16_t ipropi_raw = AdcServiceReadIpropiRaw();
    (void)Mt6701ReadAngleDeg(&angle);
    raw = Mt6701GetLastRawCount();

    ts_reply_begin();
    ts_puts("STATUS");
    ts_put_kv_u("status",      s_motor != NULL ? s_motor->status_code : 0U);
    ts_put_kv_i("pwm",         s_motor != NULL ? s_motor->actual_pwm  : 0);
    ts_put_kv_i("angle_x100",  (int32_t)(angle * 100.0f));
    ts_put_kv_i("target_x100", s_motor != NULL ? (int32_t)(s_motor->target_angle * 100.0f) : 0);
    ts_put_kv_u("fault",       s_motor != NULL ? s_motor->fault_reason : 0U);
    ts_put_kv_u("over",        ControlProtectionIsOverCurrent());
    ts_put_kv_u("stall",       ControlProtectionIsStall());
    ts_put_kv_u("timeout",     ControlProtectionIsCommandTimeout());
    ts_put_kv_u("state",       (uint32_t)SystemStateGet());
    ts_put_kv_u("uptime_ms",   SystemStateGetUptimeMs());
    ts_put_kv_u("raw",         (uint32_t)raw);
    ts_put_kv_u("calib_ok",    Mt6701AngleMapIsValid());
    ts_put_kv_u("calib_busy",  CalibrationIsRunning());
    ts_put_kv_u("calib_result", CalibrationGetResult());
    ts_put_kv_u("cal_mode",    Mt6701GetAngleMode());
    ts_put_kv_u("zero_raw",    Mt6701GetZeroRawCount());
    ts_put_kv_i("raw_direction", Mt6701GetRawDirection());
    ts_put_kv_i("delta_raw",   Mt6701GetZeroDeltaCount());
    ts_put_kv_u("sensor_err",  Mt6701GetErrorCount());
    ts_put_kv_u("i2c_ok",      Mt6701GetLastReadOk());
    ts_put_kv_u("crc",         Mt6701GetLastCrcOk());
    ts_put_kv_u("sensor_status", Mt6701GetLastStatus());
    /* M12 current sampling: report both the raw IPROPI ADC count and the
     * firmware's milliamp conversion so the host can compare against a
     * bench multimeter and re-derive the scaling if needed. */
    ts_put_kv_u("ipropi_raw",  (uint32_t)ipropi_raw);
    ts_put_kv_u("current_ma",  AdcServiceReadMotorCurrentMilliAmp());
    /* M11 calibration persistence: expose the stored MT6701 limit map (raw
     * endpoint angles + span, centi-degrees) so the host can confirm the map
     * survives a power cycle with identical values (i.e. the CRC-checked Flash
     * record reloaded). cal_span_x100 == 0 when no valid map is loaded. */
    ts_put_kv_i("cal_min_x100",  (int32_t)(Mt6701GetRawAtMinDeg() * 100.0f));
    ts_put_kv_i("cal_max_x100",  (int32_t)(Mt6701GetRawAtMaxDeg() * 100.0f));
    ts_put_kv_i("cal_span_x100", (int32_t)(Mt6701GetRawSpanDeg() * 100.0f));
    ts_reply_end();
}

static void cmd_hall(void)
{
    uint8_t calib_ok = Mt6701AngleMapIsValid();
#ifdef SENSOR_KTH5502
    float angle = 0.0f;

    (void)Mt6701ReadAngleDeg(&angle);
    ts_reply_begin();
    ts_puts("HALL");
    ts_put_kv_u("calib_ok", calib_ok);
    ts_put_kv_u("mode", Mt6701GetAngleMode());
    ts_put_kv_u("zero_raw", calib_ok ? Mt6701GetZeroRawCount() : 0U);
    ts_put_kv_i("direction", calib_ok ? Mt6701GetRawDirection() : 0);
    ts_put_kv_u("current_raw", Mt6701GetLastRawCount());
    ts_put_kv_i("delta_raw", calib_ok ? Mt6701GetZeroDeltaCount() : 0);
    ts_put_kv_i("angle_x100", (int32_t)(angle * 100.0f));
    ts_reply_end();
#elif defined(MT6701)
    float raw_at_lower_deg = Mt6701GetRawAtMinDeg();
    float raw_at_upper_deg = Mt6701GetRawAtMaxDeg();

    ts_reply_begin();
    ts_puts("HALL");
    ts_put_kv_u("calib_ok", calib_ok);
    ts_put_kv_u("raw_at_lower", calib_ok ? ts_raw_deg_to_count(raw_at_lower_deg) : 0U);
    ts_put_kv_u("raw_at_upper", calib_ok ? ts_raw_deg_to_count(raw_at_upper_deg) : 0U);
    ts_put_kv_i("lower_raw_deg_x100", calib_ok ? (int32_t)(raw_at_lower_deg * 100.0f) : 0);
    ts_put_kv_i("upper_raw_deg_x100", calib_ok ? (int32_t)(raw_at_upper_deg * 100.0f) : 0);
    ts_put_kv_i("span_raw_deg_x100", calib_ok ? (int32_t)(Mt6701GetRawSpanDeg() * 100.0f) : 0);
    ts_put_kv_u("current_raw", Mt6701GetLastRawCount());
    ts_reply_end();
#endif
}

static void make_command(CanCommandFrame_t *c)
{
    c->base_mode       = 0U;
    c->sub_mode        = SUB_MODE_POSITION;
    c->target_id       = NodeIdGet();
    c->target_angle    = 0.0f;
    c->value           = 0;
    c->config_pwm      = 0U;
    c->config_ext_cmd  = 0U;
    c->config_timeout_s= 0U;
    c->config_report_s = 0U;
    c->valid           = true;
}

static void cmd_move(char *args, int16_t default_speed)
{
    int32_t angle_x100 = 0;
    int32_t speed      = default_speed;

    if (!ts_parse_int(&args, &angle_x100)) { ts_err("MOVE needs angle_x100"); return; }
    (void)ts_parse_int(&args, &speed);    /* optional */
    if (Mt6701AngleMapIsValid() == 0U) { ts_err("calibration required"); return; }

    CanCommandFrame_t c;
    make_command(&c);
    c.base_mode    = CAN_CMD_CONTROL;
    c.sub_mode     = SUB_MODE_POSITION;
    c.target_angle = (float)angle_x100 / 100.0f;
    c.value        = (int16_t)speed;

    ProcessCanCommand(&c);
    ts_ok("MOVE dispatched");
}

static void cmd_stop(void)
{
    CanCommandFrame_t c;
    make_command(&c);
    c.base_mode = CAN_CMD_ESTOP;
    ProcessCanCommand(&c);
    ts_ok("STOP dispatched");
}

static void cmd_calib(void)
{
    CalibrationStart();
    ts_ok("CALIB started");
}

static void cmd_fault_clr(void)
{
    ControlProtectionClear();
    if (s_motor != NULL)
    {
        s_motor->fault_latched = false;
        s_motor->fault_reason  = MOTOR_FAULT_NONE;
        s_motor->status_code   = MOTOR_STATUS_IDLE;
        motor_ctrl_set_speed(s_motor, 0);
    }
    SystemStateSet(SYSTEM_STATE_IDLE);
    ts_ok("FAULT cleared");
}

static void cmd_can_query(void)
{
    CanCommandFrame_t c; make_command(&c); c.base_mode = CAN_CMD_QUERY;
    ProcessCanCommand(&c); ts_ok("CAN_QUERY");
}

static void cmd_can_estop(void) { cmd_stop(); }

static void cmd_id(void)
{
    uint8_t id = NodeIdGet();
    ts_reply_begin();
    ts_puts("ID ");
    if (id == NODE_ID_UNSET)
    {
        ts_puts("UNSET");
    }
    else
    {
        ts_put_u32((uint32_t)id);
        ts_putc(' ');
        ts_put_hex32(NodeIdGetUid());
    }
    ts_reply_end();
}

static void cmd_reset(void)
{
    volatile uint32_t drain;

    ts_ok("RESET");
    for (drain = 0U; drain < 400000U; drain++) { }
    NVIC_SystemReset();
    for (;;) { }
}

static void cmd_can_ctrl(char *args)
{
    int32_t angle_x100 = 0, value = 0;
    if (!ts_parse_int(&args, &angle_x100) || !ts_parse_int(&args, &value))
    { ts_err("CAN_CTRL needs angle_x100 value"); return; }

    CanCommandFrame_t c;
    make_command(&c);
    c.base_mode    = CAN_CMD_CONTROL;
    c.sub_mode     = SUB_MODE_POSITION;
    c.target_angle = (float)angle_x100 / 100.0f;
    c.value        = (int16_t)value;
    ProcessCanCommand(&c);
    ts_ok("CAN_CTRL dispatched");
}

static void cmd_can_cfg(char *args)
{
    uint32_t ext = 0U;
    int32_t pwm = 0, to_s = 0, rep_s = 0;

    if (!ts_parse_hex(&args, &ext))     { ts_err("CAN_CFG needs ext_hex pwm to_s rep_s"); return; }
    if (!ts_parse_int(&args, &pwm))     { ts_err("CAN_CFG needs ext_hex pwm to_s rep_s"); return; }
    if (!ts_parse_int(&args, &to_s))    { ts_err("CAN_CFG needs ext_hex pwm to_s rep_s"); return; }
    if (!ts_parse_int(&args, &rep_s))   { ts_err("CAN_CFG needs ext_hex pwm to_s rep_s"); return; }

    CanCommandFrame_t c;
    make_command(&c);
    c.base_mode        = CAN_CMD_CONFIG;
    c.config_ext_cmd   = (uint8_t)ext;
    c.config_pwm       = (uint16_t)pwm;
    c.config_timeout_s = (uint8_t)to_s;
    c.config_report_s  = (uint8_t)rep_s;
    ProcessCanCommand(&c);
    ts_ok("CAN_CFG dispatched");
}

static void cmd_gpio_high(uint16_t pin, const char *name)
{
    GPIO_Config_T gpio;

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = pin;
    gpio.mode  = GPIO_MODE_OUT_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);
    GPIO_SetBit(GPIOB, pin);

    ts_ok(name);
}

static void cmd_gpio_pulse_low(uint16_t pin, const char *name)
{
    GPIO_Config_T gpio;

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = pin;
    gpio.mode  = GPIO_MODE_OUT_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);
    GPIO_ResetBit(GPIOB, pin);

    s_gpio_pulse_pin = pin;
    s_gpio_pulse_ms = 1000U;

    ts_ok(name);
}

static void cmd_help(void)
{
    ts_reply_begin();
    ts_puts("commands: PING STATUS HALL MOVE MOVE_SPEED STOP CALIB FAULT_CLR "
            "CAN_QUERY CAN_ESTOP CAN_CTRL CAN_CFG ID RESET HIGHT1 HIGHT2 HIGHT3 HELP");
    ts_reply_end();
}

static void dispatch(char *line)
{
    char *p = line;
    while (*p == ' ' || *p == '\t') { p++; }
    if (*p == '\0') { return; }  /* blank line */

    /* Extract verb */
    char *verb = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') { p++; }
    if (*p != '\0') { *p++ = '\0'; }

    if      (strcmp(verb, "PING")       == 0) { ts_reply_begin(); ts_puts("PONG"); ts_reply_end(); }
    else if (strcmp(verb, "HELP")       == 0) { cmd_help(); }
    else if (strcmp(verb, "STATUS")     == 0) { cmd_status(); }
    else if (strcmp(verb, "HALL")       == 0) { cmd_hall(); }
    else if (strcmp(verb, "MOVE")       == 0) { cmd_move(p, 0); }
    else if (strcmp(verb, "MOVE_SPEED") == 0) { cmd_move(p, 0); }  /* speed parsed inside */
    else if (strcmp(verb, "STOP")       == 0) { cmd_stop(); }
    else if (strcmp(verb, "CALIB")      == 0) { cmd_calib(); }
    else if (strcmp(verb, "FAULT_CLR")  == 0) { cmd_fault_clr(); }
    else if (strcmp(verb, "CAN_QUERY")  == 0) { cmd_can_query(); }
    else if (strcmp(verb, "CAN_ESTOP")  == 0) { cmd_can_estop(); }
    else if (strcmp(verb, "CAN_CTRL")   == 0) { cmd_can_ctrl(p); }
    else if (strcmp(verb, "CAN_CFG")    == 0) { cmd_can_cfg(p); }
    else if (strcmp(verb, "ID")          == 0) { cmd_id(); }
    else if (strcmp(verb, "RESET")       == 0) { cmd_reset(); }
    else if (strcmp(verb, "HIGHT1")     == 0) { cmd_gpio_high(BOARD_PWM_PH_PIN, "PB0 high"); }
    else if (strcmp(verb, "HIGHT2")     == 0) { cmd_gpio_high(BOARD_PWM_EN_PIN, "PB1 high"); }
    else if (strcmp(verb, "HIGHT3")     == 0) { cmd_gpio_pulse_low(BOARD_LED_PIN, "PB2 low 1s"); }
    else                                       { ts_err("unknown verb"); }
}

/* ---------------------- public entry points --------------------------- */

void TestShellInit(motor_ctrl_t *motor)
{
    s_motor    = motor;
    s_line_len = 0U;
    s_rx_head  = 0U;
    s_rx_tail  = 0U;
    USART_EnableInterrupt(USART1, USART_INT_RXBNE);
    NVIC_EnableIRQ(USART1_IRQn);
    ts_reply_begin();
    ts_puts("test_shell ready build=" __DATE__ " " __TIME__);
    ts_reply_end();
}

void TestShellPoll(void)
{
    if (s_gpio_pulse_ms > 0U)
    {
        if (s_gpio_pulse_ms > CONTROL_LOOP_MS)
        {
            s_gpio_pulse_ms = (uint16_t)(s_gpio_pulse_ms - CONTROL_LOOP_MS);
        }
        else
        {
            GPIO_SetBit(GPIOB, s_gpio_pulse_pin);
            s_gpio_pulse_ms = 0U;
            s_gpio_pulse_pin = 0U;
        }
    }

    /* Drain whatever bytes the RX ISR has queued. Non-blocking. */
    while (s_rx_tail != s_rx_head)
    {
        char ch = (char)s_rx_ring[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1U) % TS_RX_RING);

        if (ch == '\n')
        {
            s_line[s_line_len] = '\0';
            ts_normalise(s_line);
            dispatch(s_line);
            s_line_len = 0U;
        }
        else if (s_line_len + 1U < TS_LINE_MAX)
        {
            s_line[s_line_len++] = ch;
        }
        else
        {
            /* Overrun — reset and report. */
            s_line_len = 0U;
            ts_err("line too long");
        }
    }
}

#endif /* TEST_BUILD */
