// SPDX-License-Identifier: MPL-2.0
// Test double used only by the Linux keyboard contract.
#pragma once
#include <cstdint>
using SceWChar16 = uint16_t;
constexpr int SCE_IME_DIALOG_MAX_TEXT_LENGTH=2048, SCE_IME_DIALOG_BUTTON_ENTER=2,
    SCE_COMMON_DIALOG_RESULT_OK=0, SCE_COMMON_DIALOG_STATUS_FINISHED=2,
    SCE_COMMON_DIALOG_STATUS_RUNNING=1, SCE_IME_DIALOG_DIALOG_MODE_WITH_CANCEL=1,
    SCE_IME_OPTION_MULTILINE=1;
struct SceImeDialogParam {
    const SceWChar16 *title, *initialText;
    SceWChar16* inputTextBuffer;
    unsigned maxTextLength, dialogMode, option;
};
struct SceImeDialogResult { int result, button; };
inline SceImeDialogParam ime;
inline SceImeDialogResult reply;
inline int status;
inline void sceImeDialogParamInit(SceImeDialogParam*) {}
inline int sceImeDialogInit(SceImeDialogParam* p) { ime=*p; status=SCE_COMMON_DIALOG_STATUS_RUNNING; return 0; }
inline int sceImeDialogGetStatus() { return status; }
inline int sceImeDialogGetResult(SceImeDialogResult* out) { *out=reply; return 0; }
inline void sceImeDialogTerm() { status=0; }
inline void sceImeDialogAbort() { status=0; }
