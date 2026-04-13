#include "as608.h"

#include "usart.h"

#include <stdbool.h>
#include <string.h>

#define AS608_HEADER_HIGH 0xEF
#define AS608_HEADER_LOW 0x01
#define AS608_PACKET_CMD 0x01
#define AS608_PACKET_ACK 0x07
#define AS608_BUFFER1 0x01

#define AS608_CMD_GET_IMAGE 0x01
#define AS608_CMD_IMAGE2TZ 0x02
#define AS608_CMD_SEARCH 0x04
#define AS608_CMD_REG_MODEL 0x05
#define AS608_CMD_STORE 0x06
#define AS608_CMD_DELETE 0x0C
#define AS608_CMD_TEMPLATE_COUNT 0x1D

#define AS608_CONFIRM_OK 0x00
#define AS608_CONFIRM_NO_FINGER 0x02
#define AS608_CONFIRM_IMAGE_FAIL 0x03
#define AS608_CONFIRM_FEATURE_FAIL_MINUTIA 0x07
#define AS608_CONFIRM_NOT_MATCH 0x08
#define AS608_CONFIRM_NOT_FOUND 0x09

#define AS608_RX_BUFFER_SIZE 64

static uint8_t as608_rx_byte;
static uint8_t as608_rx_buffer[AS608_RX_BUFFER_SIZE];
static volatile uint16_t as608_rx_index;
static volatile uint16_t as608_expected_size;
static volatile bool as608_frame_ready;
static bool as608_ready;

static void AS608_StartReceiveIT(void)
{
    (void)HAL_UART_Receive_IT(&huart1, &as608_rx_byte, 1);
}

static void AS608_ResetRxState(void)
{
    __disable_irq();
    as608_rx_index = 0U;
    as608_expected_size = 0U;
    as608_frame_ready = false;
    __enable_irq();
    memset(as608_rx_buffer, 0, sizeof(as608_rx_buffer));
}

static void AS608_SendPacket(uint8_t instruction, const uint8_t *payload, uint16_t payload_len)
{
    uint8_t frame[32];
    uint16_t index = 0U;
    uint16_t packet_len = (uint16_t)(payload_len + 3U);
    uint16_t checksum = (uint16_t)(AS608_PACKET_CMD + (packet_len >> 8) + (packet_len & 0xFFU) + instruction);

    frame[index++] = AS608_HEADER_HIGH;
    frame[index++] = AS608_HEADER_LOW;
    frame[index++] = 0xFFU;
    frame[index++] = 0xFFU;
    frame[index++] = 0xFFU;
    frame[index++] = 0xFFU;
    frame[index++] = AS608_PACKET_CMD;
    frame[index++] = (uint8_t)(packet_len >> 8);
    frame[index++] = (uint8_t)packet_len;
    frame[index++] = instruction;

    for (uint16_t i = 0U; i < payload_len; ++i)
    {
        frame[index++] = payload[i];
        checksum = (uint16_t)(checksum + payload[i]);
    }

    frame[index++] = (uint8_t)(checksum >> 8);
    frame[index++] = (uint8_t)checksum;

    (void)HAL_UART_Transmit(&huart1, frame, index, 100);
}

static bool AS608_WaitFrame(uint32_t timeout_ms)
{
    uint32_t start = HAL_GetTick();

    while ((HAL_GetTick() - start) < timeout_ms)
    {
        if (as608_frame_ready)
        {
            return true;
        }
    }

    return false;
}

static bool AS608_SendCommand(uint8_t instruction,
                              const uint8_t *payload,
                              uint16_t payload_len,
                              uint8_t *confirm_code,
                              const uint8_t **ack_data,
                              uint16_t *ack_len,
                              uint32_t timeout_ms)
{
    uint16_t content_len;

    AS608_ResetRxState();
    AS608_SendPacket(instruction, payload, payload_len);

    if (!AS608_WaitFrame(timeout_ms))
    {
        return false;
    }

    if ((as608_rx_index < 12U) || (as608_rx_buffer[0] != AS608_HEADER_HIGH) || (as608_rx_buffer[1] != AS608_HEADER_LOW) ||
        (as608_rx_buffer[6] != AS608_PACKET_ACK))
    {
        return false;
    }

    content_len = (uint16_t)((as608_rx_buffer[7] << 8) | as608_rx_buffer[8]);
    if (content_len < 3U)
    {
        return false;
    }

    *confirm_code = as608_rx_buffer[9];
    if (ack_data != NULL)
    {
        *ack_data = &as608_rx_buffer[10];
    }
    if (ack_len != NULL)
    {
        *ack_len = (uint16_t)(content_len - 3U);
    }

    return true;
}

static bool AS608_GetImage(uint8_t *confirm_code)
{
    return AS608_SendCommand(AS608_CMD_GET_IMAGE, NULL, 0U, confirm_code, NULL, NULL, 800U);
}

static bool AS608_GenChar(uint8_t buffer_id, uint8_t *confirm_code)
{
    return AS608_SendCommand(AS608_CMD_IMAGE2TZ, &buffer_id, 1U, confirm_code, NULL, NULL, 800U);
}

static bool AS608_HighSpeedSearch(AS608MatchResult *result, uint8_t *confirm_code)
{
    uint8_t payload[5] = {AS608_BUFFER1, 0x00U, 0x00U, 0x00U, 0xA3U};
    const uint8_t *ack_data = NULL;
    uint16_t ack_len = 0U;

    if (!AS608_SendCommand(AS608_CMD_SEARCH, payload, sizeof(payload), confirm_code, &ack_data, &ack_len, 1000U))
    {
        return false;
    }

    if ((*confirm_code == AS608_CONFIRM_OK) && (ack_len >= 4U))
    {
        result->page_id = (uint16_t)((ack_data[0] << 8) | ack_data[1]);
        result->match_score = (uint16_t)((ack_data[2] << 8) | ack_data[3]);
    }

    return true;
}

static bool AS608_RegModel(uint8_t *confirm_code)
{
    return AS608_SendCommand(AS608_CMD_REG_MODEL, NULL, 0U, confirm_code, NULL, NULL, 1000U);
}

static bool AS608_StoreChar(uint8_t buffer_id, uint16_t page_id, uint8_t *confirm_code)
{
    uint8_t payload[3] = {buffer_id, (uint8_t)(page_id >> 8), (uint8_t)page_id};

    return AS608_SendCommand(AS608_CMD_STORE, payload, sizeof(payload), confirm_code, NULL, NULL, 1000U);
}

static bool AS608_DeleteChar(uint16_t page_id, uint16_t count, uint8_t *confirm_code)
{
    uint8_t payload[4] = {(uint8_t)(page_id >> 8), (uint8_t)page_id, (uint8_t)(count >> 8), (uint8_t)count};

    return AS608_SendCommand(AS608_CMD_DELETE, payload, sizeof(payload), confirm_code, NULL, NULL, 1000U);
}

void AS608_Init(void)
{
    as608_ready = true;
    AS608_ResetRxState();
    AS608_StartReceiveIT();
}

void AS608_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance != USART1)
    {
        return;
    }

    if (as608_rx_index < AS608_RX_BUFFER_SIZE)
    {
        as608_rx_buffer[as608_rx_index++] = as608_rx_byte;

        if ((as608_rx_index >= 9U) && (as608_expected_size == 0U))
        {
            as608_expected_size = (uint16_t)(9U + ((as608_rx_buffer[7] << 8) | as608_rx_buffer[8]));
            if (as608_expected_size > AS608_RX_BUFFER_SIZE)
            {
                as608_expected_size = AS608_RX_BUFFER_SIZE;
            }
        }

        if ((as608_expected_size != 0U) && (as608_rx_index >= as608_expected_size))
        {
            as608_frame_ready = true;
        }
    }
    else
    {
        as608_frame_ready = true;
    }

    AS608_StartReceiveIT();
}

bool AS608_SearchOnce(AS608MatchResult *result)
{
    return AS608_SearchDetailed(result) == AS608_SEARCH_OK;
}

AS608SearchStatus AS608_SearchDetailed(AS608MatchResult *result)
{
    uint8_t confirm_code = 0xFFU;

    if (!as608_ready)
    {
        return AS608_SEARCH_COMM_FAIL;
    }

    if (!AS608_GetImage(&confirm_code))
    {
        return AS608_SEARCH_COMM_FAIL;
    }

    if (confirm_code == AS608_CONFIRM_NO_FINGER)
    {
        return AS608_SEARCH_NO_FINGER;
    }
    if (confirm_code == AS608_CONFIRM_IMAGE_FAIL)
    {
        return AS608_SEARCH_IMAGE_FAIL;
    }
    if (confirm_code != AS608_CONFIRM_OK)
    {
        return AS608_SEARCH_COMM_FAIL;
    }

    if (!AS608_GenChar(AS608_BUFFER1, &confirm_code) || (confirm_code != AS608_CONFIRM_OK))
    {
        if (confirm_code == AS608_CONFIRM_FEATURE_FAIL_MINUTIA)
        {
            return AS608_SEARCH_FEATURE_FAIL;
        }
        return AS608_SEARCH_COMM_FAIL;
    }

    if (!AS608_HighSpeedSearch(result, &confirm_code))
    {
        return AS608_SEARCH_COMM_FAIL;
    }

    if (confirm_code == AS608_CONFIRM_OK)
    {
        return AS608_SEARCH_OK;
    }
    if (confirm_code == AS608_CONFIRM_NOT_FOUND)
    {
        return AS608_SEARCH_NOT_FOUND;
    }

    return AS608_SEARCH_COMM_FAIL;
}

AS608CaptureStatus AS608_CaptureFingerprint(uint8_t buffer_id)
{
    uint8_t confirm_code = 0xFFU;

    if (!as608_ready)
    {
        return AS608_CAPTURE_COMM_FAIL;
    }

    if (!AS608_GetImage(&confirm_code))
    {
        return AS608_CAPTURE_COMM_FAIL;
    }

    if (confirm_code == AS608_CONFIRM_NO_FINGER)
    {
        return AS608_CAPTURE_NO_FINGER;
    }
    if (confirm_code == AS608_CONFIRM_IMAGE_FAIL)
    {
        return AS608_CAPTURE_IMAGE_FAIL;
    }
    if (confirm_code != AS608_CONFIRM_OK)
    {
        return AS608_CAPTURE_COMM_FAIL;
    }

    if (!AS608_GenChar(buffer_id, &confirm_code))
    {
        return AS608_CAPTURE_COMM_FAIL;
    }
    if (confirm_code == AS608_CONFIRM_FEATURE_FAIL_MINUTIA)
    {
        return AS608_CAPTURE_FEATURE_FAIL;
    }

    return confirm_code == AS608_CONFIRM_OK ? AS608_CAPTURE_OK : AS608_CAPTURE_COMM_FAIL;
}

AS608ModelStatus AS608_CreateModelAndStore(uint16_t page_id)
{
    uint8_t confirm_code = 0xFFU;

    if (!AS608_RegModel(&confirm_code))
    {
        return AS608_MODEL_COMM_FAIL;
    }
    if (confirm_code == AS608_CONFIRM_NOT_MATCH)
    {
        return AS608_MODEL_MISMATCH;
    }
    if (confirm_code != AS608_CONFIRM_OK)
    {
        return AS608_MODEL_COMM_FAIL;
    }

    if (!AS608_StoreChar(0x02U, page_id, &confirm_code))
    {
        return AS608_MODEL_COMM_FAIL;
    }

    return confirm_code == AS608_CONFIRM_OK ? AS608_MODEL_OK : AS608_MODEL_STORE_FAIL;
}

AS608DeleteStatus AS608_DeleteModel(uint16_t page_id)
{
    uint8_t confirm_code = 0xFFU;

    if (!as608_ready)
    {
        return AS608_DELETE_COMM_FAIL;
    }

    if (!AS608_DeleteChar(page_id, 1U, &confirm_code))
    {
        return AS608_DELETE_COMM_FAIL;
    }

    return confirm_code == AS608_CONFIRM_OK ? AS608_DELETE_OK : AS608_DELETE_FAIL;
}

bool AS608_IsReady(void)
{
    return as608_ready;
}

uint16_t AS608_GetValidTemplateCount(void)
{
    uint8_t confirm_code = 0xFFU;
    const uint8_t *ack_data = NULL;
    uint16_t ack_len = 0U;

    if (!AS608_SendCommand(AS608_CMD_TEMPLATE_COUNT, NULL, 0U, &confirm_code, &ack_data, &ack_len, 800U))
    {
        return 0U;
    }

    if ((confirm_code != AS608_CONFIRM_OK) || (ack_len < 2U))
    {
        return 0U;
    }

    return (uint16_t)((ack_data[0] << 8) | ack_data[1]);
}
