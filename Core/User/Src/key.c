#include "key.h"
#include "stm32f103xb.h"
#include "stm32f1xx_hal_gpio.h"

uint8_t Key_Data = 0;

void KeyScan(void)
{
    static uint8_t temState = 0;
    uint8_t temKeyFlg = 0;

    temKeyFlg = GetKey();

    switch (temState)
    {
        case 0:if(temKeyFlg) temState = 1;
            break;
        case 1:if(temKeyFlg) 
                {
                    Key_Data = temKeyFlg;
                    temState = 2;
                }
                else temState = 0;
            break;
        case 2:if(!temKeyFlg) temState = 0;
            break;
        default:
            break;
    }
}

uint8_t GetKey(void)
{
	uint8_t temp = 0;

	if(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_0) == 0) temp = 1;
	if(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_1) == 0) temp = 2;
    if(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_2) == 0) temp = 3;
	if(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_3) == 0) temp = 4;
    if(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_4) == 0) temp = 5;
	if(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_5) == 0) temp = 6;
    if(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_11) == 0) temp = 7;
	if(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_12) == 0) temp = 8;
    if(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_15) == 0) temp = 9;
	if(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_1) == 0) temp = 10;
    if(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_10) == 0) temp = 11;
	if(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_11) == 0) temp = 12;
	
	return temp;
}