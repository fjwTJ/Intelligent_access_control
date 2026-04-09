#ifndef __AS608_HAL_H
#define __AS608_HAL_H

#include "main.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    uint16_t page_id;
    uint16_t match_score;
} AS608MatchResult;

typedef enum
{
    AS608_SEARCH_OK = 0,
    AS608_SEARCH_NO_FINGER,
    AS608_SEARCH_NOT_FOUND,
    AS608_SEARCH_IMAGE_FAIL,
    AS608_SEARCH_FEATURE_FAIL,
    AS608_SEARCH_COMM_FAIL
} AS608SearchStatus;

void AS608_Init(void);
void AS608_RxCpltCallback(UART_HandleTypeDef *huart);
bool AS608_SearchOnce(AS608MatchResult *result);
AS608SearchStatus AS608_SearchDetailed(AS608MatchResult *result);
bool AS608_IsReady(void);
uint16_t AS608_GetValidTemplateCount(void);

#endif
