/*
 * The texts of the devices' reasons (hw_reasons.def), a part: a build that
 * does not list hw_error_texts carries none (wasm-rtos-vm decision 37).
 */
#include "hw_internal.h"

static const char* const g_texts[HW_REASON_END - HW_REASON_BASE - 1] = {
#define WM_REASON(name, code, text) text,
#include "../include/hw_reasons.def"
#undef WM_REASON
};

const WmReasonTexts hw_error_texts = { &wm_reason_texts, HW_REASON_BASE + 1, HW_REASON_END - HW_REASON_BASE - 1, g_texts };
