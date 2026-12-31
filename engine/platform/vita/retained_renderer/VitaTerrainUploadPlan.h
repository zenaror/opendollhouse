// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "core/math.h"
#include "world/utils/PortableTerrainWork.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace odh::vita {

struct TerrainUploadPlan {
    static constexpr int Band = 24;
    static constexpr size_t MaxUploads = 8;

    struct Upload {
        st::Rectangle Bounds;
        size_t Repair;
        bool Horizontal;
    };

    std::array<Upload, MaxUploads> Uploads{};
    size_t Count = 0;

    static TerrainUploadPlan Build(int width, int height, st::Point shift,
                                   const std::vector<st::Rectangle>& repairs) {
        using FSO::LotView::PortableTerrainWork::MaxPanStep;
        if (width<=0 || height<=0 || width>960 || height>544 ||
            (!shift.X && !shift.Y) || shift.X < -MaxPanStep || shift.X > MaxPanStep ||
            shift.Y < -MaxPanStep || shift.Y > MaxPanStep ||
            shift.X<=-width || shift.X>=width || shift.Y<=-height || shift.Y>=height ||
            repairs.size()>MaxUploads)
            return {};

        TerrainUploadPlan plan;
        size_t area=0;
        for (size_t repair=0; repair<repairs.size(); ++repair) {
            const auto& rect=repairs[repair];
            if (rect.X<0 || rect.Y<0 || rect.X>=width || rect.Y>=height ||
                rect.Width<=0 || rect.Height<=0 ||
                rect.Width>width-rect.X || rect.Height>height-rect.Y)
                return {};
            area+=size_t(rect.Width)*rect.Height;
            if (area>size_t(width)*height/4) return {};

            // Split along the shorter edge so the original staging dimensions
            // and the number of potentially live texture backings stay bounded.
            const bool horizontal=rect.Height<=rect.Width;
            const int length=horizontal?rect.Height:rect.Width;
            for (int offset=0; offset<length; offset+=Band) {
                if (plan.Count==MaxUploads) return {};
                auto bounds=rect;
                if (horizontal) {
                    bounds.Y+=offset;
                    bounds.Height=std::min(Band,length-offset);
                } else {
                    bounds.X+=offset;
                    bounds.Width=std::min(Band,length-offset);
                }
                plan.Uploads[plan.Count++]={bounds,repair,horizontal};
            }
        }
        return plan;
    }
};

} // namespace odh::vita
