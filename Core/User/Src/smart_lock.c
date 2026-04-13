#include "smart_lock.h"

#include "as608.h"
#include "key.h"
#include "oled.h"
#include "oled_use.h"
#include "rc522.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define PASSWORD_MAX_LEN 9U
#define UNLOCK_HOLD_MS 5000UL
#define BEEP_SHORT_MS 80UL
#define BEEP_ALARM_MS 5000UL
#define FAIL_ALARM_THRESHOLD 3U
#define RFID_POLL_MS 200UL
#define FINGER_POLL_MS 700UL
#define FINGER_SCORE_THRESHOLD 80U
#define FINGER_STATUS_HOLD_MS 1500UL
#define FINGER_TOUCH_ACTIVE_LEVEL GPIO_PIN_SET
#define ENROLL_TIMEOUT_MS 10000UL
#define STAR_LONG_PRESS_MS 1500UL

typedef enum
{
    LOCKED_STATE = 0,
    UNLOCKED_STATE
} LockState;

static LockState g_lock_state = LOCKED_STATE;
static volatile uint32_t g_ms_tick;
static uint32_t g_unlock_deadline;
static uint32_t g_beep_deadline;
static uint32_t g_next_rfid_poll;
static uint32_t g_next_finger_poll;
static uint32_t g_last_key_tick;
static uint32_t g_last_rfid_ok_tick;
static uint32_t g_last_finger_status_tick;
static uint32_t g_star_press_tick;
static uint8_t g_last_rfid_uid[4];
static uint8_t g_fail_count;
static bool g_finger_present;
static bool g_enroll_mode;
static bool g_star_long_handled;
static char g_password_input[PASSWORD_MAX_LEN + 1U];
static uint8_t g_password_len;
static char g_status_line1[21] = "System booting";
static char g_status_line2[21] = "Please wait";
static char g_last_status_line1[21];
static char g_last_status_line2[21];
static char g_last_pwd_line[21];
static char g_last_state_line[21];

static const char g_open_password[] = "123456789";
static const uint8_t g_authorized_cards[][4] = {
    {0x14, 0xAD, 0x12, 0x06},
    {0xDA, 0xB3, 0x0A, 0x07},
};

static void SmartLock_Lock(void);

static void SmartLock_SetBuzzer(bool on)
{
    HAL_GPIO_WritePin(BEEP_GPIO_Port, BEEP_Pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static void SmartLock_SetStatus(const char *line1, const char *line2)
{
    snprintf(g_status_line1, sizeof(g_status_line1), "%-20.20s", line1);
    snprintf(g_status_line2, sizeof(g_status_line2), "%-20.20s", line2);
}

static void SmartLock_UpdateIndicators(void)
{
    HAL_GPIO_WritePin(LED_RED_GPIO_Port, LED_RED_Pin, g_lock_state == LOCKED_STATE ? GPIO_PIN_RESET : GPIO_PIN_SET);
    HAL_GPIO_WritePin(LED_GREEN_GPIO_Port, LED_GREEN_Pin, g_lock_state == UNLOCKED_STATE ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static void SmartLock_Beep(uint32_t duration_ms)
{
    SmartLock_SetBuzzer(true);
    g_beep_deadline = g_ms_tick + duration_ms;
}

static void SmartLock_ResetFailCount(void)
{
    g_fail_count = 0U;
}

static void SmartLock_RegisterFailure(const char *reason)
{
    ++g_fail_count;
    SmartLock_Lock();

    if (g_fail_count >= FAIL_ALARM_THRESHOLD)
    {
        SmartLock_Beep(BEEP_ALARM_MS);
        SmartLock_SetStatus("Alarm triggered", reason);
        g_fail_count = 0U;
    }
    else
    {
        SmartLock_Beep(BEEP_SHORT_MS);
        SmartLock_SetStatus("Access denied", reason);
    }
}

static void SmartLock_FormatUid(const uint8_t uid[4], char *buffer, size_t buffer_size)
{
    snprintf(buffer, buffer_size, "%02X-%02X-%02X-%02X", uid[0], uid[1], uid[2], uid[3]);
}

static void SmartLock_Lock(void)
{
    g_lock_state = LOCKED_STATE;
    g_unlock_deadline = 0U;
    SmartLock_UpdateIndicators();
}

static void SmartLock_Unlock(const char *reason)
{
    SmartLock_ResetFailCount();
    g_lock_state = UNLOCKED_STATE;
    g_unlock_deadline = g_ms_tick + UNLOCK_HOLD_MS;
    SmartLock_UpdateIndicators();
    SmartLock_Beep(BEEP_SHORT_MS);
    SmartLock_SetStatus("Door unlocked", reason);
}

static void SmartLock_Deny(const char *reason)
{
    SmartLock_RegisterFailure(reason);
}

static void SmartLock_DrawLine(uint8_t page, const char *text, char *last_text)
{
    if (strncmp(last_text, text, 20) != 0)
    {
        OLED_ShowStr(0, page, (unsigned char *)text, 1);
        strncpy(last_text, text, 20);
        last_text[20] = '\0';
    }
}

static void SmartLock_RefreshDisplay(void)
{
    char pwd_line[21];
    char mask[PASSWORD_MAX_LEN + 1U];
    char state_line[21];

    memset(mask, '*', g_password_len);
    mask[g_password_len] = '\0';
    snprintf(pwd_line, sizeof(pwd_line), "PWD:%-16.16s", mask);
    snprintf(state_line, sizeof(state_line), "%-20.20s", g_lock_state == LOCKED_STATE ? "State: LOCKED" : "State: OPEN");

    SmartLock_DrawLine(2, g_status_line1, g_last_status_line1);
    SmartLock_DrawLine(3, g_status_line2, g_last_status_line2);
    SmartLock_DrawLine(5, pwd_line, g_last_pwd_line);
    SmartLock_DrawLine(7, state_line, g_last_state_line);
}

static bool SmartLock_IsAuthorizedCard(const uint8_t uid[4])
{
    for (uint32_t i = 0U; i < (sizeof(g_authorized_cards) / sizeof(g_authorized_cards[0])); ++i)
    {
        if (memcmp(uid, g_authorized_cards[i], 4) == 0)
        {
            return true;
        }
    }

    return false;
}

static bool SmartLock_IsFingerPresent(void)
{
    return HAL_GPIO_ReadPin(AS608_TOUCH_GPIO_Port, AS608_TOUCH_Pin) == FINGER_TOUCH_ACTIVE_LEVEL;
}

static void SmartLock_EnterEnrollMode(void);
static void SmartLock_HandleLongPress(void);
static void SmartLock_DeleteLastFingerprint(void);
static void SmartLock_HandlePasswordKey(uint8_t key);

static bool SmartLock_WaitFingerState(bool present, uint32_t timeout_ms)
{
    uint32_t start = g_ms_tick;

    while ((g_ms_tick - start) < timeout_ms)
    {
        if (SmartLock_IsFingerPresent() == present)
        {
            return true;
        }
        HAL_Delay(20);
    }

    return false;
}

static void SmartLock_ShowEnrollStatus(const char *line1, const char *line2)
{
    SmartLock_SetStatus(line1, line2);
    SmartLock_RefreshDisplay();
}

static void SmartLock_DeleteLastFingerprint(void)
{
    uint16_t count;
    uint16_t page_id;
    AS608DeleteStatus delete_status;
    char line2[21];

    if (g_enroll_mode || (g_lock_state != UNLOCKED_STATE) || (g_password_len != 0U))
    {
        return;
    }

    count = AS608_GetValidTemplateCount();
    if (count == 0U)
    {
        SmartLock_SetStatus("Delete finger", "Database empty");
        return;
    }

    page_id = (uint16_t)(count - 1U);
    delete_status = AS608_DeleteModel(page_id);
    if (delete_status == AS608_DELETE_OK)
    {
        snprintf(line2, sizeof(line2), "Deleted ID:%u", page_id);
        SmartLock_Beep(200UL);
        SmartLock_ResetFailCount();
        SmartLock_SetStatus("Delete success", line2);
        g_unlock_deadline = g_ms_tick + UNLOCK_HOLD_MS;
    }
    else
    {
        SmartLock_SetStatus("Delete failed", delete_status == AS608_DELETE_FAIL ? "Module rejected" : "Sensor comm fail");
    }
}

static void SmartLock_HandleLongPress(void)
{
    uint8_t raw_key = GetKey();

    if (raw_key == 10U)
    {
        if (g_star_press_tick == 0U)
        {
            g_star_press_tick = g_ms_tick;
            g_star_long_handled = false;
        }
        else if (!g_star_long_handled && ((g_ms_tick - g_star_press_tick) >= STAR_LONG_PRESS_MS))
        {
            g_star_long_handled = true;
            g_last_key_tick = g_ms_tick;
            SmartLock_DeleteLastFingerprint();
        }
    }
    else
    {
        g_star_press_tick = 0U;
        g_star_long_handled = false;
    }
}

static void SmartLock_HandlePasswordKey(uint8_t key)
{
    if ((key >= 1U) && (key <= 9U))
    {
        if (g_password_len < PASSWORD_MAX_LEN)
        {
            g_password_input[g_password_len++] = (char)('0' + key);
            g_password_input[g_password_len] = '\0';
            g_last_key_tick = g_ms_tick;
            SmartLock_SetStatus("Password input", "Press # to confirm");
        }
        return;
    }

    if (key == 11U)
    {
        if (g_password_len < PASSWORD_MAX_LEN)
        {
            g_password_input[g_password_len++] = '0';
            g_password_input[g_password_len] = '\0';
            g_last_key_tick = g_ms_tick;
            SmartLock_SetStatus("Password input", "Press # to confirm");
        }
        return;
    }

    if (key == 10U)
    {
        g_last_key_tick = g_ms_tick;
        g_password_len = 0U;
        g_password_input[0] = '\0';
        SmartLock_SetStatus("Password cleared", "Re-enter password");
        return;
    }

    if (key == 12U)
    {
        g_last_key_tick = g_ms_tick;
        if ((g_lock_state == UNLOCKED_STATE) && (g_password_len == 0U))
        {
            SmartLock_EnterEnrollMode();
            return;
        }
        if (strcmp(g_password_input, g_open_password) == 0)
        {
            SmartLock_Unlock("By password");
        }
        else
        {
            SmartLock_Deny("Wrong password");
        }

        g_password_len = 0U;
        g_password_input[0] = '\0';
    }
}

static void SmartLock_EnterEnrollMode(void)
{
    uint16_t page_id;
    AS608CaptureStatus capture_status;
    AS608ModelStatus model_status;
    char line2[21];

    if (g_enroll_mode)
    {
        return;
    }

    g_enroll_mode = true;
    g_unlock_deadline = g_ms_tick + 30000UL;
    page_id = AS608_GetValidTemplateCount();

    snprintf(line2, sizeof(line2), "ID:%u", page_id);
    SmartLock_ShowEnrollStatus("Enroll finger", line2);

    if (!SmartLock_WaitFingerState(true, ENROLL_TIMEOUT_MS))
    {
        SmartLock_ShowEnrollStatus("Enroll timeout", "No finger");
        g_enroll_mode = false;
        return;
    }

    SmartLock_ShowEnrollStatus("Reading step 1", "Keep finger");
    HAL_Delay(200);
    capture_status = AS608_CaptureFingerprint(0x01U);
    if (capture_status != AS608_CAPTURE_OK)
    {
        SmartLock_ShowEnrollStatus("Enroll failed",
                                   capture_status == AS608_CAPTURE_IMAGE_FAIL ? "Image quality low" :
                                   capture_status == AS608_CAPTURE_FEATURE_FAIL ? "Feature fail" :
                                   capture_status == AS608_CAPTURE_NO_FINGER ? "No finger" : "Sensor comm fail");
        g_enroll_mode = false;
        return;
    }

    SmartLock_ShowEnrollStatus("Remove finger", "Step 1 saved");
    if (!SmartLock_WaitFingerState(false, ENROLL_TIMEOUT_MS))
    {
        SmartLock_ShowEnrollStatus("Enroll failed", "Release timeout");
        g_enroll_mode = false;
        return;
    }

    SmartLock_ShowEnrollStatus("Place same finger", "Step 2");
    if (!SmartLock_WaitFingerState(true, ENROLL_TIMEOUT_MS))
    {
        SmartLock_ShowEnrollStatus("Enroll timeout", "No second touch");
        g_enroll_mode = false;
        return;
    }

    SmartLock_ShowEnrollStatus("Reading step 2", "Keep finger");
    HAL_Delay(200);
    capture_status = AS608_CaptureFingerprint(0x02U);
    if (capture_status != AS608_CAPTURE_OK)
    {
        SmartLock_ShowEnrollStatus("Enroll failed",
                                   capture_status == AS608_CAPTURE_IMAGE_FAIL ? "Image quality low" :
                                   capture_status == AS608_CAPTURE_FEATURE_FAIL ? "Feature fail" :
                                   capture_status == AS608_CAPTURE_NO_FINGER ? "No finger" : "Sensor comm fail");
        g_enroll_mode = false;
        return;
    }

    model_status = AS608_CreateModelAndStore(page_id);
    if (model_status == AS608_MODEL_OK)
    {
        snprintf(line2, sizeof(line2), "Saved ID:%u", page_id);
        SmartLock_Beep(200UL);
        SmartLock_ResetFailCount();
        SmartLock_ShowEnrollStatus("Enroll success", line2);
    }
    else
    {
        SmartLock_ShowEnrollStatus("Enroll failed",
                                   model_status == AS608_MODEL_MISMATCH ? "Finger mismatch" :
                                   model_status == AS608_MODEL_STORE_FAIL ? "Store failed" : "Sensor comm fail");
    }

    HAL_Delay(1200);
    SmartLock_SetStatus("Door unlocked", "Enroll complete");
    g_finger_present = SmartLock_IsFingerPresent();
    g_enroll_mode = false;
}

static void SmartLock_HandleKeys(void)
{
    SmartLock_HandleLongPress();

    if (Key_Data != 0U)
    {
        uint8_t key = Key_Data;
        Key_Data = 0U;
        if ((key == 10U) && g_star_long_handled)
        {
            return;
        }
        SmartLock_HandlePasswordKey(key);
    }
}

static void SmartLock_PollRfid(void)
{
    uint8_t uid[4];
    char uid_text[21];

    if (g_ms_tick < g_next_rfid_poll)
    {
        return;
    }
    g_next_rfid_poll = g_ms_tick + RFID_POLL_MS;

    if (!RC522_ReadCardUid(uid))
    {
        return;
    }

    if ((memcmp(uid, g_last_rfid_uid, sizeof(uid)) == 0) && ((g_ms_tick - g_last_rfid_ok_tick) < 1000UL))
    {
        return;
    }

    memcpy(g_last_rfid_uid, uid, sizeof(uid));
    g_last_rfid_ok_tick = g_ms_tick;
    SmartLock_FormatUid(uid, uid_text, sizeof(uid_text));

    if (SmartLock_IsAuthorizedCard(uid))
    {
        SmartLock_ResetFailCount();
        g_lock_state = UNLOCKED_STATE;
        g_unlock_deadline = g_ms_tick + UNLOCK_HOLD_MS;
        SmartLock_UpdateIndicators();
        SmartLock_Beep(BEEP_SHORT_MS);
        SmartLock_SetStatus("RFID accepted", uid_text);
    }
    else
    {
        SmartLock_Lock();
        SmartLock_Beep(BEEP_SHORT_MS);
        SmartLock_SetStatus("RFID denied", uid_text);
    }
}

static void SmartLock_PollFingerprint(void)
{
    AS608MatchResult result;
    AS608SearchStatus status;
    bool finger_present;

    if (g_ms_tick < g_next_finger_poll)
    {
        return;
    }
    g_next_finger_poll = g_ms_tick + FINGER_POLL_MS;

    if (!AS608_IsReady())
    {
        return;
    }

    if (g_enroll_mode)
    {
        return;
    }

    finger_present = SmartLock_IsFingerPresent();
    if (!finger_present)
    {
        g_finger_present = false;
        return;
    }

    if (g_finger_present)
    {
        return;
    }

    /* Avoid blocking password entry with UART fingerprint transactions. */
    if ((g_password_len != 0U) || ((g_ms_tick - g_last_key_tick) < 1500UL))
    {
        return;
    }

    g_finger_present = true;
    status = AS608_SearchDetailed(&result);
    if (status == AS608_SEARCH_OK)
    {
        if (result.match_score >= FINGER_SCORE_THRESHOLD)
        {
            SmartLock_Unlock("By fingerprint");
        }
        else
        {
            SmartLock_Deny("Fingerprint weak");
        }
        g_last_finger_status_tick = g_ms_tick;
    }
    else if (status == AS608_SEARCH_NOT_FOUND)
    {
        if ((g_ms_tick - g_last_finger_status_tick) >= FINGER_STATUS_HOLD_MS)
        {
            SmartLock_Deny("Fingerprint miss");
            g_last_finger_status_tick = g_ms_tick;
        }
    }
    else if (status == AS608_SEARCH_IMAGE_FAIL)
    {
        if ((g_ms_tick - g_last_finger_status_tick) >= FINGER_STATUS_HOLD_MS)
        {
            SmartLock_SetStatus("Finger detected", "Image quality low");
            g_last_finger_status_tick = g_ms_tick;
        }
    }
    else if (status == AS608_SEARCH_FEATURE_FAIL)
    {
        if ((g_ms_tick - g_last_finger_status_tick) >= FINGER_STATUS_HOLD_MS)
        {
            SmartLock_SetStatus("Finger detected", "Try again");
            g_last_finger_status_tick = g_ms_tick;
        }
    }
    else if (status == AS608_SEARCH_COMM_FAIL)
    {
        if ((g_ms_tick - g_last_finger_status_tick) >= FINGER_STATUS_HOLD_MS)
        {
            SmartLock_SetStatus("Fingerprint error", "Check module");
            g_last_finger_status_tick = g_ms_tick;
        }
    }
}

void SmartLock_Init(void)
{
    char init_line[21];

    HAL_GPIO_WritePin(BEEP_GPIO_Port, BEEP_Pin, GPIO_PIN_RESET);
    OLED_INITSHOW();
    OLED_CLS();
    OLED_ShowStr(0, 0, (unsigned char *)"Smart Door Lock", 1);
    RC522_Init();
    AS608_Init();
    SmartLock_Lock();
    g_finger_present = SmartLock_IsFingerPresent();
    snprintf(init_line, sizeof(init_line), "Finger DB:%u", AS608_GetValidTemplateCount());
    SmartLock_SetStatus("Ready", init_line);
    SmartLock_RefreshDisplay();
}

void SmartLock_Task(void)
{
    SmartLock_HandleKeys();
    SmartLock_PollRfid();
    SmartLock_PollFingerprint();

    if ((g_lock_state == UNLOCKED_STATE) && (g_unlock_deadline != 0U) && (g_ms_tick >= g_unlock_deadline))
    {
        SmartLock_Lock();
        SmartLock_SetStatus("Door locked", "Waiting access");
    }

    SmartLock_RefreshDisplay();
}

void SmartLock_Tick1ms(void)
{
    ++g_ms_tick;

    if ((g_beep_deadline != 0U) && (g_ms_tick >= g_beep_deadline))
    {
        SmartLock_SetBuzzer(false);
        g_beep_deadline = 0U;
    }
}
