#ifndef CAN_SERVICE_H
#define CAN_SERVICE_H

#include "apm32f10x.h"
#include "motor_controller.h"
#include <stdbool.h>

/* Event frames (calibration limit/result) are sent on 0x100 + node ID. */
#define CAN_STD_ID_EVENT_BASE     0x100U

typedef struct
{
    uint8_t base_mode;
    uint8_t sub_mode;
    uint8_t target_id;
    float target_angle;
    int16_t value;
    uint16_t config_pwm;
    uint8_t config_ext_cmd;
    uint8_t config_timeout_s;
    uint8_t config_report_s;
    bool valid;
} CanCommandFrame_t;

void CanServiceInit(void);

/* Start the boot-order timer as early as possible after SystemTickInit().
 * CanServiceInit() also calls this as a fallback for older startup paths. */
void CanServiceBootTickStart(void);

/* Master-driven enumeration is handled inline in CanServicePoll() /
 * CanServiceReceiveCommand(): the slave answers the master's ENUM_POLL /
 * ENUM_OFFER / ENUM_ASSIGN frames with ENUM_ACK(id, uid). No boot-time probe. */

void CanServicePoll(void);
bool CanServiceReceiveCommand(CanCommandFrame_t *cmd);
void CanServiceCheckBusHealth(void);
void CanServiceSendFeedback(const motor_ctrl_t *ctrl, uint8_t baseMode, uint8_t statusCode);
void CanServiceSendCalibrationLimit(uint8_t direction, float angleDeg, uint16_t rawCount);
void CanServiceSendCalibrationResult(uint8_t ok, float reverseRaw, float forwardRaw, float rawSpan);
void CanServiceSendAppVersion(void);

#endif /* CAN_SERVICE_H */
