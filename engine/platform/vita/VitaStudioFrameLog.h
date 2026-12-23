/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace odh::vita {

// The ordinary Vita session log is a small rolling ring. Keep the opt-in
// per-frame ledger separately, and write batches only between completed frames.
class VitaStudioFrameLog {
public:
    bool Start(std::string path) noexcept {
        try {
            path_=std::move(path);
            pending_.reserve(Capacity);
            return true;
        } catch (...) {
            return false;
        }
    }

    bool Append(const char* row,std::size_t length) noexcept {
        if(length>Capacity-pending_.size()) {
            ++dropped_;
            return false;
        }
        try {
            pending_.append(row,length);
            return true;
        } catch (...) {
            ++dropped_;
            return false;
        }
    }
    void DropRow() noexcept { ++dropped_; }
    bool Due() const { return pending_.size()>=FlushThreshold; }
    std::size_t Pending() const { return pending_.size(); }
    unsigned Dropped() const { return dropped_; }
    unsigned FailedWrites() const { return failedWrites_; }
    const std::string& Path() const { return path_; }

    // Called with exclusive storage, after the SDL/audio work for the frame.
    bool Flush() noexcept {
        if(pending_.empty())return true;
        FILE* file=std::fopen(path_.c_str(),"ab");
        if(!file){++failedWrites_;return false;}
        if(std::setvbuf(file,nullptr,_IONBF,0)!=0) {
            std::fclose(file);
            ++failedWrites_;
            return false;
        }
        const auto expected=pending_.size();
        const auto written=std::fwrite(pending_.data(),1,expected,file);
        const bool closed=std::fclose(file)==0;
        pending_.erase(0,written);
        if(written!=expected || !closed){++failedWrites_;return false;}
        return true;
    }
private:
    static constexpr std::size_t Capacity=128*1024,FlushThreshold=48*1024;
    std::string path_,pending_;
    unsigned dropped_=0,failedWrites_=0;
};

}
