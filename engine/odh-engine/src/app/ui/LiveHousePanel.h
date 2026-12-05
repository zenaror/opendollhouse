/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "live_panel_fields.hpp"
namespace simapp { class LotSession; namespace original {
// No alternate VM. Absence means the active session is not the family's home.
std::optional<odh_host::LiveHouseInfo> LiveHouseSnapshot(LotSession&);
}}
