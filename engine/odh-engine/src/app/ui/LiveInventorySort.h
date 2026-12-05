// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>

namespace simapp::original {
// Original PC 6e598c executable,0051e3b5: buttons4112/4113/4114
// select token types{0,4,5}/{7}/{8}. These are not OBJD categories.
enum class DesktopInventorySort { gifts,magic,other };
inline bool DesktopInventoryIncludes(DesktopInventorySort sort,std::int32_t type) noexcept {
    switch(sort){
    case DesktopInventorySort::gifts:return type==0||type==4||type==5;
    case DesktopInventorySort::magic:return type==7;
    case DesktopInventorySort::other:return type==8;
    }
    return false;
}
}
