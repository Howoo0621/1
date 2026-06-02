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

/* Boot-time node-id enumeration: broadcast an ENUM_PROBE and listen windowMs
 * for ENUM_REPLY frames, returning the highest node id heard (0 if none).
 * Used by NodeIdInit() before the steady-state loop starts. */
uint8_t CanServiceProbeForMaxId(uint16_t windowMs);

void CanServicePoll(void);
bool CanServiceReceiveCommand(CanCommandFrame_t *cmd);
void CanServiceCheckBusHealth(void);
void CanServiceSendFeedback(const motor_ctrl_t *ctrl, uint8_t baseMode, uint8_t statusCode);
void CanServiceSendCalibrationLimit(uint8_t direction, float angleDeg, uint16_t rawCount);
void CanServiceSendCalibrationResult(uint8_t ok, float reverseRaw, float forwardRaw, float rawSpan);

#endif /* CAN_SERVICE_H */
