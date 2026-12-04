/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "SessionLog.h"
#include "audio/GameAudio.h"
#include "simantics/utils/VMWorldActivator.h"

namespace odh::console {

inline bool AudioStorageIdle() {
    const auto* mixer = simaudio::GameAudio::Get().Mixer();
    return !mixer || !mixer->HasStreams();
}

inline void NoteLot(SessionLog& log, FSO::SimAntics::LotOpenPhase phase, int house, uint32_t detail) noexcept {
    using FSO::SimAntics::LotOpenPhase;
    using Event = SessionLog::Event;
    switch (phase) {
        case LotOpenPhase::Requested: log.Note(Event::LotRequested, house, detail); break;
        case LotOpenPhase::BeginLoad:
            // The loading screen has been presented and the loader has yet to run.
            if (log.NeedsFirstLoadCheckpoint() && AudioStorageIdle()) log.CheckpointFirstLoad();
            break;
        case LotOpenPhase::SessionReady: log.Note(Event::LotReady, house, detail); break;
        case LotOpenPhase::Failed: log.Note(Event::LotFailed, house, detail); break;
        default: break;
    }
}

inline void NotePlayerSave(SessionLog& log, int house, bool saved, std::string_view error) noexcept {
    using Event = SessionLog::Event;
    log.Note(saved ? Event::Save : Event::SaveFailed, house, 0, error);
    // The game thread has finished its save. With no stream in the mixer,
    // audio can keep mixing PCM without accessing storage during this write.
    if (saved && AudioStorageIdle()) log.Checkpoint(SessionLog::CheckpointStage::PlayerSave);
}

}
