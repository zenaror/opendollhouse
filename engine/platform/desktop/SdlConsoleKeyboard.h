/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <SDL.h>
#include <algorithm>
#include <memory>
#include <vector>
#include "app/Input.h"

#ifdef ODH_PLATFORM_SWITCH
#include <switch.h>
#elif defined(ODH_PLATFORM_VITA)
#include <psp2/ime_dialog.h>
#include <iconv.h>
#if defined(__vita__) && !defined(_LIBICONV_VERSION)
#error Vita IME requires the packaged GNU libiconv header
#endif
#endif

namespace odh::desktop {

// The SDL Switch backend reports text without Submit/Cancel, and the Vita
// backend may report text after a Cancel. Keep the system result atomic.
class SdlConsoleKeyboard {
public:
    using Result = simapp::AppInput::ConsoleTextResult;
    const void* Field() const { return field_; }
    const std::optional<Result>& Completed() const { return result_; }

    void Open(const simapp::ConsoleTextField& field) {
        field_ = field.Identity;
#ifdef ODH_PLATFORM_SWITCH
        // The libnx prefill converter handles at most 249 UTF-16 units.
        // Long fields are paged by their owning screens. Cancel any oversized
        // request before handing its initial value to the converter.
        constexpr unsigned prefillUnits = 249;
        result_.emplace();
        if (field.Value.size() > prefillUnits) return;
        const auto maxLength = std::min(field.MaxLength, 1000u); // native result buffer is larger than prefill
        const std::string initial(field.Value);
        SwkbdConfig config{};
        if (R_FAILED(swkbdCreate(&config, 0))) return;
        swkbdConfigMakePresetDefault(&config);
        swkbdConfigSetType(&config, SwkbdType_Normal);
        swkbdConfigSetStringLenMax(&config, maxLength);
        swkbdConfigSetReturnButtonFlag(&config, field.Multiline);
        swkbdConfigSetInitialText(&config, initial.c_str());
        std::vector<char> output(4u * maxLength + 1);
        if (R_SUCCEEDED(swkbdShow(&config, output.data(), output.size())))
            *result_ = {true, output.data()};
        swkbdClose(&config);
#elif defined(ODH_PLATFORM_VITA)
        const auto maxLength = std::min(field.MaxLength, unsigned(SCE_IME_DIALOG_MAX_TEXT_LENGTH));
        initial_.assign(maxLength + 1, 0);
        output_.assign(maxLength + 1, 0);
        if (!field.Value.empty() && !Convert("UTF-16LE", "UTF-8", field.Value.data(),
                field.Value.size(), reinterpret_cast<char*>(initial_.data()),
                maxLength * sizeof(SceWChar16))) {
            result_.emplace();
            return;
        }
        static const SceWChar16 blankTitle[] = {0};
        SceImeDialogParam config{};
        sceImeDialogParamInit(&config);
        config.title = blankTitle;
        config.initialText = initial_.data();
        config.inputTextBuffer = output_.data();
        config.maxTextLength = maxLength;
        config.dialogMode = SCE_IME_DIALOG_DIALOG_MODE_WITH_CANCEL;
        config.option = field.Multiline ? SCE_IME_OPTION_MULTILINE : 0;
        running_ = sceImeDialogInit(&config) >= 0;
        if (!running_) result_.emplace();
#endif
    }

    void Poll() {
#ifdef ODH_PLATFORM_VITA
        // The existing Vita SDL GXM renderer updates common dialogs on Present.
        if (!running_ || sceImeDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED) return;
        SceImeDialogResult result{};
        result_.emplace();
        if (sceImeDialogGetResult(&result) >= 0 && result.result == SCE_COMMON_DIALOG_RESULT_OK &&
            result.button == SCE_IME_DIALOG_BUTTON_ENTER) {
            output_.back() = 0;
            const auto end = std::find(output_.begin(), output_.end(), SceWChar16{});
            const size_t units = end - output_.begin();
            std::string text(units * 3 + 1, '\0');
            if (Convert("UTF-8", "UTF-16LE", reinterpret_cast<const char*>(output_.data()),
                        units * sizeof(SceWChar16), text.data(), text.size() - 1)) {
                text.resize(text.find('\0'));
                *result_ = {true, std::move(text)};
            }
        }
        sceImeDialogTerm();
        running_ = false;
#endif
    }

    void Close() {
#ifdef ODH_PLATFORM_VITA
        if (running_) {
            if (sceImeDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_RUNNING) sceImeDialogAbort();
            sceImeDialogTerm();
            running_ = false;
        }
        initial_.clear();
        output_.clear();
#endif
        field_ = nullptr;
        result_.reset();
    }
    ~SdlConsoleKeyboard() { Close(); }

private:
    const void* field_ = nullptr;
    std::optional<Result> result_;
#ifdef ODH_PLATFORM_VITA
    // Vita SDL forwards iconv to newlib, whose encoding tables may be empty.
    // Use the same GNU converter as the game's text codec in both directions.
    static bool Convert(const char* to, const char* from, const char* input,
                        size_t bytes, char* output, size_t room) {
        if (!bytes) return true;
        auto cd = iconv_open(to, from);
        if (cd == (iconv_t)-1) return false;
        char* cursor = const_cast<char*>(input);
        const auto status = iconv(cd, &cursor, &bytes, &output, &room);
        iconv_close(cd);
        return status != size_t(-1) && !bytes;
    }
    bool running_ = false;
    std::vector<SceWChar16> initial_, output_;
#endif
};

} // namespace odh::desktop
