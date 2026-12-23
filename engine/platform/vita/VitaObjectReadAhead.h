/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/FilePool.h"
#include <memory>

namespace simapp { class LotSession; }

namespace odh::vita {
// Cold OP42 resources are read by an independent I/O owner. The VM resumes
// the existing primitive once the bytes are ready; parsing stays in the base.
class ObjectReadAhead final : public FSO::Files::FileReadAhead {
public:
    ObjectReadAhead();
    ~ObjectReadAhead() override;
    bool Available() const;
    void Bind(simapp::LotSession& lot);
    bool CopyIfReady(const std::string& path,int64_t offset,void* dst,size_t length) override;
    void ForgetFile(const std::string& path) override;
    void Clear() override;
private:
    struct Impl;
    std::shared_ptr<Impl> P;
};
}
