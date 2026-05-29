#ifndef ANGLE_CALIBRATION_H

#define ANGLE_CALIBRATION_H



#include <stdbool.h>



/** @brief 标定过程通知阶段。 */

typedef enum {

    ANGLE_CAL_NOTIFY_FORWARD_LIMIT = 0,

    ANGLE_CAL_NOTIFY_REVERSE_LIMIT = 1,

    ANGLE_CAL_NOTIFY_DONE = 2,

} angle_cal_notify_phase_t;



/**

 * @brief 标定过程通知回调。

 *

 * @param phase        通知阶段。

 * @param raw_forward  正转极限原始角（度）。

 * @param raw_reverse  反转极限原始角（度）。

 * @param raw_span     两极限原始角行程差（度）；仅 DONE 阶段有效。

 */

typedef void (*angle_cal_notify_fn)(angle_cal_notify_phase_t phase,

                                    float raw_forward,

                                    float raw_reverse,

                                    float raw_span);



void angle_calibration_set_notify(angle_cal_notify_fn fn);



void angle_calibration_storage_init(void);



bool angle_calibration_load_or_run(void);



bool angle_calibration_run(void);



#endif /* ANGLE_CALIBRATION_H */

