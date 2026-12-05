/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "app/Canvas.h"
namespace simapp {
class LotSession;struct PendingDialog;
namespace original {
void PreparePhonebook(LotSession&, PendingDialog&, bool desktop);
Canvas PhonebookPortrait(uint32_t guid, bool desktop);
}
}
