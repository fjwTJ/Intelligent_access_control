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

typedef enum
{
    AS608_CAPTURE_OK = 0,
    AS608_CAPTURE_NO_FINGER,
    AS608_CAPTURE_IMAGE_FAIL,
    AS608_CAPTURE_FEATURE_FAIL,
    AS608_CAPTURE_COMM_FAIL
} AS608CaptureStatus;

typedef enum
{
    AS608_MODEL_OK = 0,
    AS608_MODEL_MISMATCH,
    AS608_MODEL_STORE_FAIL,
    AS608_MODEL_COMM_FAIL
} AS608ModelStatus;

typedef enum
{
    AS608_DELETE_OK = 0,
    AS608_DELETE_FAIL,
    AS608_DELETE_COMM_FAIL
} AS608DeleteStatus;

void AS608_Init(void);
void AS608_RxCpltCallback(UART_HandleTypeDef *huart);
bool AS608_SearchOnce(AS608MatchResult *result);
AS608SearchStatus AS608_SearchDetailed(AS608MatchResult *result);
AS608CaptureStatus AS608_CaptureFingerprint(uint8_t buffer_id);
AS608ModelStatus AS608_CreateModelAndStore(uint16_t page_id);
AS608DeleteStatus AS608_DeleteModel(uint16_t page_id);
bool AS608_IsReady(void);
uint16_t AS608_GetValidTemplateCount(void);

#endif
