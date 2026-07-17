/*
 * test_shell.h — UART1 command shell for hardware-in-the-loop testing.
 *
 * Compiled into the binary only when TEST_BUILD is defined (set by the
 * CMake option BUILD_TEST_FIRMWARE=ON). In production builds the module
 * is not linked and main.c does not poll it.
 *
 * All responses are prefixed "[TS] " so a host-side parser can filter
 * them out of the regular debug stream that shares USART1.
 */

#ifndef TEST_SHELL_H
#define TEST_SHELL_H

#ifdef TEST_BUILD

#include "motor_controller.h"

/* Called once during boot, after DebugUartInit + motor_ctrl_init.        */
void TestShellInit(motor_ctrl_t *motor);

/* Called every control-loop iteration. Non-blocking: reads any pending
 * UART1 RX bytes, executes complete lines, returns immediately.         */
void TestShellPoll(void);

/* Hook exposed by main.c so the shell can drive the real CAN dispatch
 * without duplicating the switch statement. Only declared under
 * TEST_BUILD; in production builds ProcessCanCommand stays static.      */
#include "can_service.h"
void ProcessCanCommand(const CanCommandFrame_t *cmd);
void CalibrationStart(void);
uint8_t CalibrationIsRunning(void);
uint8_t CalibrationGetResult(void);

#endif /* TEST_BUILD */
#endif /* TEST_SHELL_H */
