/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "app/ui/UIGraphics.h"
#include <new>

namespace odh::vita {
// First visible controls only, in archive order. The ordinary UI retains
// ownership and resolves the installed art, including missing-file fallbacks.
inline void WarmEditPanel(simapp::UIGraphics& ui) {
    if (!ui.Available()) return;
    static constexpr const char* controls[] = {
        "cpanel/Build/HandIcon.bmp",
        "cpanel/Buttons/Redo.bmp",
        "cpanel/Buttons/ScrollLeft.BMP",
        "cpanel/Buttons/ScrollRight.BMP",
        "cpanel/Buttons/toolBtnDoor.bmp",
        "cpanel/Buttons/toolBtnFireplace.bmp",
        "cpanel/Buttons/toolBtnFloor.bmp",
        "cpanel/Buttons/toolBtnHand.bmp",
        "cpanel/Buttons/toolBtnRoof.bmp",
        "cpanel/Buttons/toolBtnStairs.bmp",
        "cpanel/Buttons/toolBtnTerrain.bmp",
        "cpanel/Buttons/toolBtnTree.bmp",
        "cpanel/Buttons/toolBtnWall.bmp",
        "cpanel/Buttons/toolBtnWallpaper.bmp",
        "cpanel/Buttons/toolBtnWater.bmp",
        "cpanel/Buttons/toolBtnWindow.bmp",
        "cpanel/Buttons/Undo.BMP",
        "cpanel/Catalog/BuyFAppliances.bmp",
        "cpanel/Catalog/BuyFDecorative.bmp",
        "cpanel/Catalog/BuyFElectronics.bmp",
        "cpanel/Catalog/BuyFLighting.bmp",
        "cpanel/Catalog/BuyFMisc.bmp",
        "cpanel/Catalog/BuyFPlumbing.bmp",
        "cpanel/Catalog/BuyFSeating.BMP",
        "cpanel/Catalog/BuyFSurfaces.bmp",
    };
    try {
        for (const auto* control : controls) ui.Image(control);
    } catch (const std::bad_alloc&) {
        // Leave remaining controls to normal on-demand loading.
    }
}
}
