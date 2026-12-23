/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "world/PortablePose.h"

namespace odh::vita {

// Produces geometry for the Vita renderer directly from the frozen pose.
// It never reads the VM or draws to a CPU framebuffer.
void BuildAvatarPose(const FSO::LotView::PortablePoseInput& input,
                     FSO::LotView::PortablePoseOutput& output);
void BuildAvatarPosePrepared(const FSO::LotView::PortablePoseInput& input,
                             FSO::LotView::PortablePoseOutput& output);

}
