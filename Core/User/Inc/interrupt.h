#ifndef __INTERRUPT_H
#define __INTERRUPT_H

#include "all.h"

extern uint8_t f_400ms;
extern uint8_t f_300ms;
extern uint8_t warning;
extern uint8_t wireless_send_flag;

void FMQ_CONTROL(void);

#endif
