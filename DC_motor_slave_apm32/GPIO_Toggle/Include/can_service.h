#ifndef CAN_SERVICE_H
#define CAN_SERVICE_H

#include "apm32f10x.h"
#include "motor_controller.h"
#include <stdbool.h>

#define CAN_STD_ID_BROADCAST      0x000U
#define CAN_STD_ID_COMMAND_BASE   0x100U
#define CAN_STD_ID_EVENT_BASE     0x100U
#define CAN_STD_ID_FAULT_BASE     0x280U

#define CAN_STATUS_FAULT_OC       (1U << 0)
#define CAN_STATUS_FAULT_STALL    (1U << 1)
#define CAN_STATUS_FAULT_TIMEOUT  (1U << 2)
#define CAN_STATUS_FAULT_HW       (1U << 3)

typedef struct
{
    uint8_t status;
    uint8_t faultBits;
    int16_t speed;
    int16_t position;
    uint16_t currentMa;
    uint16_t angleDeg;
} CanStatusFrame_t;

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
void CanServicePoll(void);
bool CanServiceReceiveCommand(CanCommandFrame_t *cmd);
void CanServiceCheckBusHealth(void);
void CanServiceSendFeedback(const motor_ctrl_t *ctrl, uint8_t baseMode, uint8_t statusCode);
void CanServiceSendStatusFrame(const CanStatusFrame_t *frame);
void CanServiceSendFault(uint8_t faultBits, uint16_t detail);
void CanServiceSendCalibrationLimit(uint8_t direction, float angleDeg, uint16_t rawCount);
void CanServiceSendCalibrationResult(uint8_t ok, float reverseRaw, float forwardRaw, float rawSpan);

#endif /* CAN_SERVICE_H */
