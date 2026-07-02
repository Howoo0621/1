#ifndef ENUM_DIAG_H
#define ENUM_DIAG_H

#include <stdint.h>

#ifdef ENUM_DIAG
void EnumDiagLogPoll(uint8_t myId);
void EnumDiagLogOffer(uint8_t offeredId, uint8_t myId, uint8_t action);
void EnumDiagLogAssign(uint8_t newId, uint32_t targetUid, uint8_t matched);
void EnumDiagLogAckSent(uint8_t id);
// void EnumDiagLogCanStatus(uint32_t tec, uint32_t rec, uint32_t rxCount);
void EnumDiagLogCanError(uint32_t tec, uint32_t rec);
void EnumDiagLogFifoOverrun(void);
#endif /* ENUM_DIAG */



#endif /* ENUM_DIAG_H */
