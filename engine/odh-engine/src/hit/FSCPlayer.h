/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// Translated from FreeSims SimsVille/HIT/FSCPlayer.cs (namespace TSO.HIT -> FSO::HIT)
// The loose-file player serves the older TSO path. The DVD player uses an
// archived score and keeps its grid, beat clock and scene voice ownership.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "audio/SoundBuffer.h"
#include "files/HIT/FSC.h"

namespace simaudio { class AudioMixer; }

namespace FSO { namespace HIT {

class FSCPlayer
{
    /// <summary>
    /// A Class to play FSC sequences. Bundled in with the HIT engine because it wouldn't really go anywhere else. :I
    /// </summary>
public:
    int CurrentPosition = 0;
    int16_t LoopCount = -1;
    float TimeDiff = 0;
private:
    std::shared_ptr<FSO::Files::HIT::FSC> fsc;
    std::string BaseDir;
    float BeatLength = 0.5f;
    float Volume = 1;
    std::vector<int> SoundEffects; // mixer voices

    std::map<std::string, simaudio::SoundBufferPtr> SoundCache;

public:
    FSCPlayer(std::shared_ptr<FSO::Files::HIT::FSC> fsc, const std::string& basedir);

    void SetManualTempo(int tempo);
    void SetVolume(float volume);
    void Tick(float time);

private:
    simaudio::SoundBufferPtr LoadSound(const std::string& filename);
    void NextNote();
};

class TS1AmbiencePlayer
{
public:
    TS1AmbiencePlayer(uint32_t mode, std::shared_ptr<const FSO::Files::HIT::FSC> score,
                      simaudio::AudioMixer& mixer, uint32_t& randomState);
    ~TS1AmbiencePlayer();

    void SetPosition(int exposure, int timeOfDay);
    void Start();
    void Stop();
    void Tick(bool inhibited);

private:
    struct Cell {
        simaudio::SoundBufferPtr Ready;
        uint64_t AdmittedBeat = 0;
        int Voice = 0;
        bool MissingSample = false;
        bool Occupied() const { return Ready || Voice; }
    };

    int ChooseCell(const std::vector<uint16_t>& occupiedGroups);
    void ChooseNotes();
    int Draw();

    uint32_t Mode;
    std::shared_ptr<const FSO::Files::HIT::FSC> Score;
    simaudio::AudioMixer& Mixer;
    uint32_t& RandomState;
    std::vector<Cell> Cells;
    int CenterRow = 0;
    int CenterColumn = 0;
    int FirstRow = 0;
    int LastRow = -1;
    int FirstColumn = 0;
    int LastColumn = -1;
    int ChanceCells = 0;
    int Minimum = 0;
    uint64_t Ticks = 0;
    uint64_t Beat = 0;
    uint64_t NextBeatPoll = 0;
    int Phase = 0;
    bool Playing = false;
};

}} // namespace FSO::HIT
