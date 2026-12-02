/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// Translated from FreeSims SimsVille/HIT/FSCPlayer.cs
#include "hit/FSCPlayer.h"
#include <algorithm>
#include <cmath>
#include "audio/AudioMixer.h"
#include "content/Audio.h"
#include "files/XA/XAFile.h"
#include "hit/HITVM.h"

namespace FSO { namespace HIT {

FSCPlayer::FSCPlayer(std::shared_ptr<FSO::Files::HIT::FSC> fsc, const std::string& basedir)
{
    this->fsc = fsc;
    this->BaseDir = basedir;

    BeatLength = (fsc->Tempo > 0) ? 60.0f / fsc->Tempo : 0.5f;
}

void FSCPlayer::SetManualTempo(int tempo)
{
    (void)tempo;
    BeatLength = (fsc->Tempo > 0) ? 60.0f / fsc->Tempo : 0.5f; // (sic) the C# ignores the argument
}

void FSCPlayer::SetVolume(float volume)
{
    Volume = volume;
}

void FSCPlayer::Tick(float time)
{
    auto mixer = HITVM::Get() ? HITVM::Get()->Mixer : nullptr;
    for (size_t i = 0; i < SoundEffects.size(); i++) //dispose and remove sound effect instances that are finished
    {
        if (mixer == nullptr || !mixer->IsPlaying(SoundEffects[i]))
        {
            SoundEffects.erase(SoundEffects.begin() + i);
            i--;
        }
    }

    TimeDiff += time;
    while (TimeDiff > BeatLength)
    {
        TimeDiff -= BeatLength;
        NextNote();
    }
}

simaudio::SoundBufferPtr FSCPlayer::LoadSound(const std::string& filename)
{
    auto it = SoundCache.find(filename);
    if (it != SoundCache.end()) return it->second;
    FSO::Files::XA::XAFile xa(BaseDir + filename);
    auto buf = std::make_shared<simaudio::SoundBuffer>();
    buf->Channels = xa.Channels() ? xa.Channels() : 1;
    buf->Rate = (int)xa.SampleRate();
    buf->Samples.assign(xa.Samples(), xa.Samples() + xa.SampleCount());
    SoundCache[filename] = buf;
    return buf;
}

void FSCPlayer::NextNote()
{
    if (fsc->Notes.empty()) return;
    if (LoopCount == -1)
    {
        auto note = fsc->Notes[(size_t)CurrentPosition++];
        if (CurrentPosition >= (int)fsc->Notes.size()) CurrentPosition = 0;
        if (note.Filename != "NONE")
        {
            bool play;
            if (note.Rand) play = (HITVM::NextRandom(16) < note.Prob);
            else play = true;
            (void)play; // (sic) the C# computes it and plays anyway

            float volume = (note.Volume / 1024.0f) * (fsc->MasterVolume / 1024.0f) * Volume;
            try
            {
                auto sound = LoadSound(note.Filename);
                auto mixer = HITVM::Get() ? HITVM::Get()->Mixer : nullptr;
                if (mixer != nullptr)
                {
                    int instance = mixer->Play(sound, volume, (note.LRPan / 512.0f) - 1, false, 3 /*AMBIENCE*/);
                    if (instance != 0) SoundEffects.push_back(instance);
                }
            }
            catch (std::exception&) {}
        }
        LoopCount = (int16_t)(note.Loop - 1);
    }
    else LoopCount--;
}

TS1AmbiencePlayer::TS1AmbiencePlayer(uint32_t mode, std::shared_ptr<const FSO::Files::HIT::FSC> score,
                                     simaudio::AudioMixer& mixer, uint32_t& randomState)
    : Mode(mode), Score(std::move(score)), Mixer(mixer), RandomState(randomState), Cells(Score->Notes.size())
{
    SetPosition(0, 0);
}

TS1AmbiencePlayer::~TS1AmbiencePlayer() { Stop(); }

void TS1AmbiencePlayer::SetPosition(int exposure, int timeOfDay)
{
    const auto findCenter = [](int value, int size, int radius) {
        const int point = size * std::clamp(value, 0, 1000) / 1000;
        return std::min(size - 1, std::max(radius, std::min(point, size - 1 - radius)));
    };
    CenterRow = findCenter(exposure, Score->Rows, Score->SelY);
    CenterColumn = findCenter(timeOfDay, Score->Columns, Score->SelX);
    const int firstRow = std::max(0, CenterRow - Score->SelY);
    const int lastRow = std::min(Score->Rows - 1, CenterRow + Score->SelY);
    const int firstColumn = std::max(0, CenterColumn - Score->SelX);
    const int lastColumn = std::min(Score->Columns - 1, CenterColumn + Score->SelX);
    if (firstRow == FirstRow && lastRow == LastRow && firstColumn == FirstColumn && lastColumn == LastColumn)
        return;
    FirstRow = firstRow; LastRow = lastRow;
    FirstColumn = firstColumn; LastColumn = lastColumn;
    ChanceCells = 0;
    int ungrouped = 0;
    std::vector<uint16_t> groups;
    for (int row = FirstRow; row <= LastRow; ++row) {
        for (int column = FirstColumn; column <= LastColumn; ++column) {
            const auto& note = Score->Notes[row * Score->Columns + column];
            if (note.Filename.empty()) continue;
            ++ChanceCells;
            if (!note.GroupID) ++ungrouped;
            else if (std::find(groups.begin(), groups.end(), note.GroupID) == groups.end())
                groups.push_back(note.GroupID);
        }
    }
    Minimum = std::min<int>(Score->Min, ungrouped + groups.size());
}

void TS1AmbiencePlayer::Start()
{
    if (Playing) return;
    Playing = true;
    SetPosition(0, 0);
    Ticks = Beat = NextBeatPoll = 0;
    Phase = Score->BPB > 2 ? Score->BPB - 1 : Score->BPB;
}

void TS1AmbiencePlayer::Stop()
{
    if (!Playing) return;
    Playing = false;
    for (auto& cell : Cells) {
        if (cell.Voice) Mixer.Stop(cell.Voice);
        cell.Voice = 0;
        cell.Ready.reset();
    }
}

int TS1AmbiencePlayer::Draw()
{
    RandomState = RandomState * 214013u + 2531011u;
    return int((RandomState >> 16) & 32767u);
}

int TS1AmbiencePlayer::ChooseCell(const std::vector<uint16_t>& occupiedGroups)
{
    // The DVD's chance scale uses a 15-bit draw and divides by the number
    // of cells with samples in the rectangle, including grouped cells.
    static constexpr int chance[21] = {
        0, 600, 1500, 3000, 7500, 12000, 15000, 18000, 21000, 25500,
        32767, 36000, 45000, 58000, 67500, 90000, 120000, 210000, 300000, 40000000, 40000000
    };
    if (ChanceCells == 0) return -1;
    const int rows = LastRow - FirstRow + 1, columns = LastColumn - FirstColumn + 1;
    const int offset = Draw();
    const int startRow = std::clamp(CenterRow - Score->SelY + (offset >> 8) % (2 * Score->SelY + 1),
                                    FirstRow, LastRow) - FirstRow;
    const int startColumn = std::clamp(CenterColumn - Score->SelX + (offset & 255) % (2 * Score->SelX + 1),
                                       FirstColumn, LastColumn) - FirstColumn;
    int selected = -1;
    int bestRank = 0;
    for (int row = 0; row < rows; ++row) {
        const int base = (FirstRow + (startRow + row) % rows) * Score->Columns;
        for (int column = 0; column < columns; ++column) {
            const int index = base + FirstColumn + (startColumn + column) % columns;
            const auto& note = Score->Notes[index];
            const auto& cell = Cells[index];
            if (note.Filename.empty() || cell.Occupied() || cell.MissingSample ||
                (note.GroupID && std::find(occupiedGroups.begin(), occupiedGroups.end(), note.GroupID) != occupiedGroups.end()))
                continue;
            const int probability = std::min<int>(note.Prob, 20);
            const int rank = probability == 20 ? 100 :
                int(probability && Draw() < chance[probability] / ChanceCells);
            if (rank > bestRank) {
                bestRank = rank;
                selected = index;
            }
        }
    }
    return selected;
}

void TS1AmbiencePlayer::ChooseNotes()
{
    int occupied = 0;
    std::vector<uint16_t> groups;
    for (size_t i = 0; i < Cells.size(); ++i) {
        if (!Cells[i].Occupied()) continue;
        ++occupied;
        if (Score->Notes[i].GroupID) groups.push_back(Score->Notes[i].GroupID);
    }
    if (occupied >= Score->Max) return;
    int index = ChooseCell(groups);
    if (index < 0 && occupied < Minimum) index = ChooseCell(groups);
    if (index < 0) return;
    auto& cell = Cells[index];
    const auto& note = Score->Notes[index];
    cell.Ready = FSO::Content::Audio::Get()->GetAmbienceSample(Mode, note.Filename);
    cell.MissingSample = !cell.Ready;
    cell.AdmittedBeat = Beat;
}

void TS1AmbiencePlayer::Tick(bool inhibited)
{
    if (!Playing) return;
    const uint64_t now = Ticks++;
    const uint64_t elapsed = now * 1000 / 60;
    if (inhibited || now < NextBeatPoll || elapsed < Beat * 60000 / Score->Tempo) return;
    // On resuming from a manual pause, the DVD drains overdue beats at about 10 Hz.
    NextBeatPoll = now + 6;
    if (Phase == Score->BPB - 1) ChooseNotes();
    for (size_t i = 0; i < Cells.size(); ++i) {
        auto& cell = Cells[i];
        if (cell.Voice && !Mixer.IsPlaying(cell.Voice)) cell.Voice = 0;
        if (Phase != 1 || !cell.Ready || cell.AdmittedBeat == Beat) continue;
        const auto& note = Score->Notes[i];
        int semitones = 0;
        if ((note.pitchL || note.pitchR) && note.pitchL <= note.pitchR)
            semitones = note.pitchL + Draw() % (int(note.pitchR) - note.pitchL + 1);
        const int rate = cell.Ready->Rate;
        const double hz = std::floor(rate * std::exp2(semitones / 12.0));
        const float pitch = float(std::clamp(hz, 100.0, 100000.0) / rate);
        const int rawGain = std::min<int>(1024, int64_t(note.Volume) * Score->MasterVolume / 1024);
        if (note.Rand && note.Volume * Mixer.GroupVolume(simaudio::AudioMixer::GroupAmbience) > 3)
            Draw(); // The zero-fade path still consumes the authored volume draw.
        float pan = note.LRPan / 512.0f - 1.0f;
        if (note.Rand2) {
            if (note.LRPan == 512 && note.FBPan == 512) {
                const int direction = Draw() & 3;
                if (direction >= 2) pan = direction == 2 ? -1.0f : 1.0f;
            } else if (note.LRPan == 512) pan = (Draw() & 1) ? 1.0f : -1.0f;
            else if (note.FBPan == 512) Draw(); // Front/back has no stereo channel.
        }
        cell.Voice = Mixer.Play(std::move(cell.Ready), rawGain / 1024.0f, pan, false,
                                simaudio::AudioMixer::GroupAmbience, pitch, simaudio::AudioMixer::GainCurve::Hit);
        const auto* hit = HITVM::Get();
        if (cell.Voice && hit && hit->EventLog)
            hit->EventLog("ambience", "mode " + std::to_string(Mode) + " started " + note.Filename);
    }
    ++Beat;
    Phase = Phase == Score->BPB ? 1 : Phase + 1;
}

}} // namespace FSO::HIT
