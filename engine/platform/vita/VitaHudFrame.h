/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "odh/hud_packet.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace odh::vita {
// Immutable raster cells form a native HUD packet. Different states and
// texture slots retain the same cell object until its exact pixels change.
// Empty cells carry no allocation, and can clear an old occupied cell.
using HudCell=odh::HudCell;
struct HudFrame {
    static constexpr int CellWidth=64, CellHeight=32;
    int Width=0, Height=0;
    std::vector<std::shared_ptr<const HudCell>> Cells;
    int Columns() const { return (Width+CellWidth-1)/CellWidth; }
    int Rows() const { return (Height+CellHeight-1)/CellHeight; }
    int WidthAt(int x) const { return std::min(CellWidth,Width-x*CellWidth); }
    int HeightAt(int y) const { return std::min(CellHeight,Height-y*CellHeight); }
    const std::shared_ptr<const HudCell>& At(int x,int y) const { return Cells[size_t(y)*Columns()+x]; }

    void CopySpan(int row,int first,int end,std::vector<uint32_t>& output) const {
        const int width=std::min(Width,end*CellWidth)-first*CellWidth;
        const int height=HeightAt(row);
        output.assign(size_t(width)*height,0);
        for(int x=first;x<end;++x) {
            const auto& cell=At(x,row);
            if (!cell) continue;
            const auto cellWidth=WidthAt(x);
            for(int y=0;y<height;++y)
                std::memcpy(output.data()+size_t(y)*width+(x-first)*CellWidth,
                    cell->Pixels.data()+size_t(y)*cellWidth,size_t(cellWidth)*sizeof(uint32_t));
        }
    }
    void Rasterize(std::vector<uint32_t>& output) const {
        output.assign(size_t(Width)*Height,0);
        for(int y=0;y<Rows();++y) for(int x=0;x<Columns();++x) {
            const auto& cell=At(x,y);
            if(!cell) continue;
            const int width=WidthAt(x),height=HeightAt(y);
            for(int row=0;row<height;++row)
                std::memcpy(output.data()+size_t(y*CellHeight+row)*Width+x*CellWidth,
                    cell->Pixels.data()+size_t(row)*width,size_t(width)*sizeof(uint32_t));
        }
    }
};

class HudFrameCache {
    std::shared_ptr<const HudFrame> Previous;
    // Full raster cells only. Partial cells still use the bounded scalar path.
    // Test equality and transparency in one pass without reading past a row.
    static void CompareFull(const uint32_t* source, int stride, const HudCell* old,
                            bool& equal, bool& empty) {
        using Words = uint32_t __attribute__((vector_size(16)));
        Words changed{}, occupied{};
        constexpr int width = HudFrame::CellWidth;
        static_assert(width % 4 == 0);
        for (int y=0; y<HudFrame::CellHeight; ++y) {
            const auto row = source + size_t(y)*stride;
            const auto ref = old ? old->Pixels.data() + y*width : nullptr;
            for (int x=0; x<width; x+=4) {
                Words now, prior{};
                std::memcpy(&now, row+x, sizeof now);
                if (ref) std::memcpy(&prior, ref+x, sizeof prior);
                occupied |= now;
                changed |= now ^ prior;
            }
        }
        empty = !(occupied[0]|occupied[1]|occupied[2]|occupied[3]);
        equal = !(changed[0]|changed[1]|changed[2]|changed[3]);
    }
public:
    bool CompareBlocks=false;
    unsigned HintedLast=0,ScannedLast=0;
    void Reset() { Previous.reset();HintedLast=ScannedLast=0; }
    std::shared_ptr<const HudFrame> Capture(const std::vector<uint32_t>& pixels,int width,int height,
                                           const std::vector<uint8_t>* coverage=nullptr,
                                           const std::vector<odh::HudCellHint>* hints=nullptr) {
        HintedLast=ScannedLast=0;
        if(width<=0 || height<=0 || pixels.size()!=size_t(width)*height)
            throw std::invalid_argument("invalid HUD canvas");
        const auto* old=Previous && Previous->Width==width && Previous->Height==height ? Previous.get() : nullptr;
        auto next=std::make_shared<HudFrame>();
        next->Width=width;next->Height=height;
        next->Cells.reserve(size_t(next->Columns())*next->Rows());
        if(coverage && coverage->size()!=size_t(next->Columns())*next->Rows())coverage=nullptr;
        if(hints && hints->size()!=size_t(next->Columns())*next->Rows())hints=nullptr;
        alignas(16) const uint32_t zeros[HudFrame::CellWidth]{};
        bool unchanged=old!=nullptr;
        for(int y=0;y<next->Rows();++y) for(int x=0;x<next->Columns();++x) {
            const int cw=next->WidthAt(x),ch=next->HeightAt(y);
            const auto source=pixels.data()+size_t(y*HudFrame::CellHeight)*width+x*HudFrame::CellWidth;
            const auto oldCell=old ? old->At(x,y) : nullptr;
            const auto index=size_t(y)*next->Columns()+x;
            if(hints && (*hints)[index].Known) {
                const auto& cell=(*hints)[index].Cell;
                if(cell!=oldCell)unchanged=false;
                next->Cells.push_back(cell);
                ++HintedLast;
                continue;
            }
            // The transparent canvas was cleared before drawing. An untouched
            // cell is known empty, including cells occupied in the old frame.
            if(coverage && !(*coverage)[size_t(y)*next->Columns()+x]) {
                if(oldCell)unchanged=false;
                next->Cells.push_back(nullptr);
                continue;
            }
            ++ScannedLast;
            bool equal=true,empty=true;
            if (CompareBlocks && cw==HudFrame::CellWidth && ch==HudFrame::CellHeight) {
                CompareFull(source,width,oldCell.get(),equal,empty);
            } else {
                for(int row=0;row<ch && equal;++row) {
                    const auto compare=oldCell ? oldCell->Pixels.data()+size_t(row)*cw : zeros;
                    equal=std::memcmp(source+size_t(row)*width,compare,size_t(cw)*sizeof(uint32_t))==0;
                }
                if(!equal) for(int row=0;row<ch && empty;++row)
                    empty=std::memcmp(source+size_t(row)*width,zeros,size_t(cw)*sizeof(uint32_t))==0;
            }
            if(equal) {next->Cells.push_back(oldCell);continue;}
            unchanged=false;
            if(empty) {next->Cells.push_back(nullptr);continue;}
            auto cell=std::make_shared<HudCell>();
            cell->Pixels.resize(size_t(cw)*ch);
            for(int row=0;row<ch;++row)
                std::memcpy(cell->Pixels.data()+size_t(row)*cw,source+size_t(row)*width,size_t(cw)*sizeof(uint32_t));
            next->Cells.push_back(std::move(cell));
        }
        if(unchanged) return Previous;
        Previous=std::move(next);
        return Previous;
    }
};
}
