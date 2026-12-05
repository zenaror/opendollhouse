/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "SessionLog.h"
#include "audio/GameAudio.h"
#include "simantics/utils/VMWorldActivator.h"

namespace odh::console {

// Call from the host loop after a whole frame and any audio Pump have
// returned, outside the synchronous asset readers and save producers. Queued
// SDL audio mixes in Pump. Continuous audio reserves storage, so its
// callback can mix buffered PCM but cannot enter an asset reader.
inline void RecoverAfterFrame(SessionLog& log, uint64_t monotonicMs) noexcept {
    log.ServiceRecovery(monotonicMs, [](auto publish) noexcept {
        auto& audio = simaudio::GameAudio::Get();
        auto* mixer = audio.Mixer();
        const auto* backend = audio.Backend();
        if (!mixer || (backend && backend->MixesOnGameThread())) return publish();
        return mixer->WithExclusiveStorage(publish);
    });
}

inline void NoteLot(SessionLog& log, FSO::SimAntics::LotOpenPhase phase, int house, uint32_t detail) noexcept {
    using FSO::SimAntics::LotOpenPhase;
    using Event = SessionLog::Event;
    switch (phase) {
        case LotOpenPhase::Requested:
            log.Note(Event::LotRequested, house, detail);
            // App presents the first loading frame separately from the loader.
            log.RequestFirstLoadCheckpoint();
            break;
        case LotOpenPhase::SessionReady: log.Note(Event::LotReady, house, detail); break;
        case LotOpenPhase::Failed: log.Note(Event::LotFailed, house, detail); break;
        default: break;
    }
}

inline void NotePlayerSave(SessionLog& log, int house, bool saved, std::string_view error) noexcept {
    using Event = SessionLog::Event;
    log.Note(saved ? Event::Save : Event::SaveFailed, house, 0, error);
    if (saved) log.RequestCheckpoint(SessionLog::CheckpointStage::PlayerSave);
}

}
