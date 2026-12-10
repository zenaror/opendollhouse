// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>

namespace odh_host {

enum class CasControl {
    family_name,add,remove,edit,done,cancel,member,name,bio,adult,child,female,male,dark,medium,light,
    body_previous,body_next,head_previous,head_next,trait,zodiac_previous,zodiac_next
};
inline bool cas_control_enabled(CasControl control,bool character,bool family_named,bool sim_named,
                                std::size_t members,bool member_selected){
    if(control==CasControl::add)return family_named&&members<8;
    if(control==CasControl::edit||control==CasControl::remove)return member_selected;
    if(control==CasControl::done)return character?sim_named:family_named&&members>0;
    return true;
}

} // namespace odh_host
