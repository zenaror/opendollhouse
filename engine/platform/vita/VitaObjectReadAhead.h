/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/FilePool.h"
#include <memory>

namespace simapp { class LotSession; }

namespace odh::vita {
// During lot loading, keep a bounded set of raw IFF and archive ranges for the normal
// resource loader. The VM never waits for a background task.
class ObjectReadAhead final : public FSO::Files::FileReadAhead {
public:
    explicit ObjectReadAhead(bool warmMagicVisitors = false, bool warmMagicJanitor = false,
                             bool warmVisitorTextures = false, bool warmMagicArrival = false,
                             bool warmVisitorRanges = false, bool warmLoose = false,
                             bool warmIdleWindow = false);
    ~ObjectReadAhead() override;
    void PrepareResidentVisitors(simapp::LotSession& lot);
    void Bind(simapp::LotSession& lot, bool warmMagicStaff = false, bool warmMagicShow = false);
    void PrepareFameResources(simapp::LotSession& lot, bool decodeTextures=false);
    void PreparePetEffects(simapp::LotSession& lot);
    bool CopyIfReady(const std::string& path,int64_t offset,void* dst,size_t length) override;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    bool CopyWholeIfReady(const std::string& path,std::vector<uint8_t>& out) override;
#endif
    void ForgetFile(const std::string& path) override;
    void Clear() override;
private:
    struct Impl;
    std::unique_ptr<Impl> P;
};
}
