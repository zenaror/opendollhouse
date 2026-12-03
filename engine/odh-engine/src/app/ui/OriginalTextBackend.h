/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstdint>
#include <string_view>
namespace odh_host { struct TextOverlayBackend; }
namespace simapp { namespace original {
// Uses the current game's font service where a host shaper is not installed.
void InstallTextBackendIfNeeded();
#ifndef __3DS__
odh_host::TextOverlayBackend GameFontTextBackend();
const odh_host::TextOverlayBackend* TutorialBodyTextBackend(std::string_view,uint8_t language);
const odh_host::TextOverlayBackend* PictureDialogTitleTextBackend(std::string_view,uint8_t language);
const odh_host::TextOverlayBackend* ConfirmationTextBackend(std::string_view,uint8_t language);
#endif
}}
