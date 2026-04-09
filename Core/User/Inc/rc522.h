#ifndef __RC522_H
#define __RC522_H

#include "main.h"
#include <stdbool.h>
#include <stdint.h>

void RC522_Init(void);
bool RC522_ReadCardUid(uint8_t uid[4]);

#endif
