#include "rc522.h"

#include "spi.h"

#include <stdbool.h>

#define MFRC_MAXRLEN 18

#define RC522_REG_COMMAND 0x01
#define RC522_REG_COM_I_EN 0x02
#define RC522_REG_COM_IRQ 0x04
#define RC522_REG_DIV_IRQ 0x05
#define RC522_REG_ERROR 0x06
#define RC522_REG_STATUS2 0x08
#define RC522_REG_FIFO_DATA 0x09
#define RC522_REG_FIFO_LEVEL 0x0A
#define RC522_REG_CONTROL 0x0C
#define RC522_REG_BIT_FRAMING 0x0D
#define RC522_REG_COLL 0x0E
#define RC522_REG_MODE 0x11
#define RC522_REG_TX_CONTROL 0x14
#define RC522_REG_TX_AUTO 0x15
#define RC522_REG_T_MODE 0x2A
#define RC522_REG_T_PRESCALER 0x2B
#define RC522_REG_T_RELOAD_H 0x2C
#define RC522_REG_T_RELOAD_L 0x2D
#define RC522_REG_CRC_RESULT_M 0x21
#define RC522_REG_CRC_RESULT_L 0x22

#define RC522_CMD_IDLE 0x00
#define RC522_CMD_CALC_CRC 0x03
#define RC522_CMD_TRANSCEIVE 0x0C
#define RC522_CMD_AUTHENT 0x0E
#define RC522_CMD_RESET 0x0F

#define PICC_ANTICOLL1 0x93

#define PCD_OK ((char)0)
#define PCD_NOTAGERR ((char)-1)
#define PCD_ERR ((char)-2)

static uint8_t RC522_TransferByte(uint8_t data)
{
    uint8_t rx = 0;
    (void)HAL_SPI_TransmitReceive(&hspi1, &data, &rx, 1, HAL_MAX_DELAY);
    return rx;
}

static void RC522_Select(bool selected)
{
    HAL_GPIO_WritePin(RC522_CS_GPIO_Port, RC522_CS_Pin, selected ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static void RC522_WriteReg(uint8_t addr, uint8_t data)
{
    RC522_Select(true);
    RC522_TransferByte((uint8_t)((addr << 1U) & 0x7EU));
    RC522_TransferByte(data);
    RC522_Select(false);
}

static uint8_t RC522_ReadReg(uint8_t addr)
{
    uint8_t value;

    RC522_Select(true);
    RC522_TransferByte((uint8_t)(((addr << 1U) & 0x7EU) | 0x80U));
    value = RC522_TransferByte(0x00U);
    RC522_Select(false);

    return value;
}

static void RC522_SetBitMask(uint8_t addr, uint8_t mask)
{
    RC522_WriteReg(addr, (uint8_t)(RC522_ReadReg(addr) | mask));
}

static void RC522_ClearBitMask(uint8_t addr, uint8_t mask)
{
    RC522_WriteReg(addr, (uint8_t)(RC522_ReadReg(addr) & (uint8_t)(~mask)));
}

static void RC522_Reset(void)
{
    HAL_GPIO_WritePin(RC522_RST_GPIO_Port, RC522_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(2);
    HAL_GPIO_WritePin(RC522_RST_GPIO_Port, RC522_RST_Pin, GPIO_PIN_RESET);
    HAL_Delay(2);
    HAL_GPIO_WritePin(RC522_RST_GPIO_Port, RC522_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(2);

    RC522_WriteReg(RC522_REG_COMMAND, RC522_CMD_RESET);
    HAL_Delay(2);
    RC522_WriteReg(RC522_REG_MODE, 0x3D);
    RC522_WriteReg(RC522_REG_T_RELOAD_L, 30);
    RC522_WriteReg(RC522_REG_T_RELOAD_H, 0);
    RC522_WriteReg(RC522_REG_T_MODE, 0x8D);
    RC522_WriteReg(RC522_REG_T_PRESCALER, 0x3E);
    RC522_WriteReg(RC522_REG_TX_AUTO, 0x40);
}

static void RC522_AntennaOn(void)
{
    uint8_t value = RC522_ReadReg(RC522_REG_TX_CONTROL);

    if ((value & 0x03U) == 0U)
    {
        RC522_SetBitMask(RC522_REG_TX_CONTROL, 0x03U);
    }
}

static char RC522_Command(uint8_t command, const uint8_t *input, uint8_t input_len, uint8_t *output, uint16_t *output_bits)
{
    uint8_t irq_en = 0U;
    uint8_t wait_for = 0U;
    uint8_t irq = 0U;
    uint32_t timeout = 300000U;
    char status = PCD_ERR;

    if (command == RC522_CMD_AUTHENT)
    {
        irq_en = 0x12U;
        wait_for = 0x10U;
    }
    else if (command == RC522_CMD_TRANSCEIVE)
    {
        irq_en = 0x77U;
        wait_for = 0x30U;
    }

    RC522_WriteReg(RC522_REG_COM_I_EN, (uint8_t)(irq_en | 0x80U));
    RC522_ClearBitMask(RC522_REG_COM_IRQ, 0x80U);
    RC522_WriteReg(RC522_REG_COMMAND, RC522_CMD_IDLE);
    RC522_SetBitMask(RC522_REG_FIFO_LEVEL, 0x80U);

    for (uint8_t i = 0; i < input_len; ++i)
    {
        RC522_WriteReg(RC522_REG_FIFO_DATA, input[i]);
    }

    RC522_WriteReg(RC522_REG_COMMAND, command);
    if (command == RC522_CMD_TRANSCEIVE)
    {
        RC522_SetBitMask(RC522_REG_BIT_FRAMING, 0x80U);
    }

    do
    {
        irq = RC522_ReadReg(RC522_REG_COM_IRQ);
    } while ((timeout-- > 0U) && ((irq & 0x01U) == 0U) && ((irq & wait_for) == 0U));

    RC522_ClearBitMask(RC522_REG_BIT_FRAMING, 0x80U);

    if (timeout > 0U)
    {
        if ((RC522_ReadReg(RC522_REG_ERROR) & 0x1BU) == 0U)
        {
            status = PCD_OK;

            if ((irq & irq_en & 0x01U) != 0U)
            {
                status = PCD_NOTAGERR;
            }

            if (command == RC522_CMD_TRANSCEIVE)
            {
                uint8_t fifo_level = RC522_ReadReg(RC522_REG_FIFO_LEVEL);
                uint8_t last_bits = (uint8_t)(RC522_ReadReg(RC522_REG_CONTROL) & 0x07U);

                *output_bits = (last_bits != 0U) ? (uint16_t)(((fifo_level - 1U) * 8U) + last_bits)
                                                 : (uint16_t)(fifo_level * 8U);

                if (fifo_level == 0U)
                {
                    fifo_level = 1U;
                }
                if (fifo_level > MFRC_MAXRLEN)
                {
                    fifo_level = MFRC_MAXRLEN;
                }

                for (uint8_t i = 0; i < fifo_level; ++i)
                {
                    output[i] = RC522_ReadReg(RC522_REG_FIFO_DATA);
                }
            }
        }
    }

    RC522_SetBitMask(RC522_REG_CONTROL, 0x80U);
    RC522_WriteReg(RC522_REG_COMMAND, RC522_CMD_IDLE);
    return status;
}

static void RC522_CalculateCRC(const uint8_t *input, uint8_t len, uint8_t output[2])
{
    uint32_t timeout = 100000U;

    RC522_ClearBitMask(RC522_REG_DIV_IRQ, 0x04U);
    RC522_WriteReg(RC522_REG_COMMAND, RC522_CMD_IDLE);
    RC522_SetBitMask(RC522_REG_FIFO_LEVEL, 0x80U);

    for (uint8_t i = 0; i < len; ++i)
    {
        RC522_WriteReg(RC522_REG_FIFO_DATA, input[i]);
    }

    RC522_WriteReg(RC522_REG_COMMAND, RC522_CMD_CALC_CRC);

    while ((timeout-- > 0U) && ((RC522_ReadReg(RC522_REG_DIV_IRQ) & 0x04U) == 0U))
    {
    }

    output[0] = RC522_ReadReg(RC522_REG_CRC_RESULT_L);
    output[1] = RC522_ReadReg(RC522_REG_CRC_RESULT_M);
}

static char RC522_Request(uint8_t request_mode, uint8_t card_type[2])
{
    uint16_t bit_count = 0U;
    uint8_t buffer[MFRC_MAXRLEN];
    char status;

    RC522_ClearBitMask(RC522_REG_STATUS2, 0x08U);
    RC522_WriteReg(RC522_REG_BIT_FRAMING, 0x07U);
    RC522_SetBitMask(RC522_REG_TX_CONTROL, 0x03U);
    buffer[0] = request_mode;

    status = RC522_Command(RC522_CMD_TRANSCEIVE, buffer, 1, buffer, &bit_count);
    if ((status == PCD_OK) && (bit_count == 0x10U))
    {
        card_type[0] = buffer[0];
        card_type[1] = buffer[1];
        return PCD_OK;
    }

    return PCD_ERR;
}

static char RC522_Anticoll(uint8_t uid[4])
{
    uint16_t bit_count = 0U;
    uint8_t buffer[MFRC_MAXRLEN];
    uint8_t check = 0U;
    char status;

    RC522_ClearBitMask(RC522_REG_STATUS2, 0x08U);
    RC522_WriteReg(RC522_REG_BIT_FRAMING, 0x00U);
    RC522_ClearBitMask(RC522_REG_COLL, 0x80U);

    buffer[0] = PICC_ANTICOLL1;
    buffer[1] = 0x20U;

    status = RC522_Command(RC522_CMD_TRANSCEIVE, buffer, 2, buffer, &bit_count);
    if (status != PCD_OK)
    {
        return status;
    }

    for (uint8_t i = 0; i < 4; ++i)
    {
        uid[i] = buffer[i];
        check ^= buffer[i];
    }

    if (check != buffer[4])
    {
        return PCD_ERR;
    }

    return PCD_OK;
}

void RC522_Init(void)
{
    HAL_GPIO_WritePin(RC522_CS_GPIO_Port, RC522_CS_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(RC522_RST_GPIO_Port, RC522_RST_Pin, GPIO_PIN_SET);
    RC522_Reset();
    RC522_AntennaOn();
}

bool RC522_ReadCardUid(uint8_t uid[4])
{
    uint8_t card_type[2];

    if (RC522_Request(0x52U, card_type) != PCD_OK)
    {
        return false;
    }

    return RC522_Anticoll(uid) == PCD_OK;
}
