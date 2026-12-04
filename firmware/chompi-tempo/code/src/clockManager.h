#pragma once
#include "daisy.h"
#include "daisysp.h"

using namespace daisy;
using namespace daisysp;

enum clockMode {
    FREE,
    SYNC
};

struct ClockDivMapping {
    int min_enc;
    int max_enc;
    uint8_t div_pos;
    size_t clock_division;
    float r1, g1, b1;
    float r2, g2, b2;
};

constexpr ClockDivMapping syncDivs[] = {
    {0, 12, 0, 48, 0.f, .84f, 1.f, 0.f, 0.f, 0.f},                        //med_blue
    {12, 24, 1, 24, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f},                        //green
    {24, 36, 2, 12, .1f, .1f, .1f, .1f, .1f, .1f},                        //dim white
    {36, 48, 3, 6, 0.f, 0.f, 0.f, 1.f, .95f, 0.05f},                      //yellow
    {48, 60, 4, 3, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f},                         //red
};

constexpr ClockDivMapping freeDivs[] = {
    {0, 12, 0, 24,  0.f, .84f, 1.f, 0.f, 0.f, 0.f},
    {12, 24, 1, 18, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f},
    {24, 36, 2, 12, .1f, .1f, .1f, .1f, .1f, .1f},
    {36, 48, 3, 8, 0.f, 0.f, 0.f, 1.f, .95f, 0.05f},
    {48, 60, 4, 6, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f},
};

constexpr uint32_t tapTempoTimeout = 750; // period between 160BPM notes

/** Tempo range (in the 2x tempo units used internally: 320 = 160 BPM). */
constexpr uint32_t kMinTempo = 80;
constexpr uint32_t kMaxTempo = 480;
// The 16-bit clock timer at its 1 MHz tick floors out at ~76.4 tempo units
// (65536 ticks / 1 MHz -> 15.26 Hz -> * 60 / 12), so the min must stay above it.
static_assert(kMinTempo > 76.4f, "kMinTempo must stay above the 16-bit timer floor (~76.4)");

class clockManager {

    public:
    clockManager() {};
    ~clockManager() {};

    float freeClockMults[5] = {2.f, 1.5f, 1.f, .66f, .5f};
    float syncClockMults[5] = {4.f, 2.f, 1.f, .5f, .25f};

    void Init(TimerHandle *clock_timer, size_t base_freq) {
        mode_ = FREE;

        clock_timer_ = clock_timer;
        base_freq_ = base_freq * 2;
        prescaler_ = 239;

        for (size_t i = 0; i < kNumClockTracks; ++i) {
            SyncDivPos[i] = FreeDivPos[i] = 2;
            newSyncDivPos[i] = newFreeDivPos[i] = 2;
            MIDIclockDiv[i] = 12;
            MIDIcounter[i] = 0;
            intervalCounter[i] = 0;
            freeEncoderCounter[i] = syncEncoderCounter[i] = 30;
            deferredDivChange[i] = false;
        }
        intervalCounter[kMasterClockSlot] = 0;
        MIDIcounter[kMasterClockSlot] = 0;
        for (size_t i = 0; i <= kMasterClockSlot; ++i) {
            calculatedInterval[i] = 12;
        }

        AvgIdx = 0;
        intervalUsSync = 320000;
        sync_tempo = 187;

        current_tempo = 320; //Initial clock tempo 320 bpm
        changeTempo(0);
    }

    bool checkIntervalExpired(size_t eng) {
        if (mode_ == FREE && intervalCounter[eng] >= calculatedInterval[eng]) {
            if (eng == kMasterClockSlot) {
                for (size_t i = 0; i < kNumClockTracks; ++i) {
                    if (deferredDivChange[i]) {
                        FreeDivPos[i] = newFreeDivPos[i];
                        calculatedInterval[i] = freeDivs[FreeDivPos[i]].clock_division;
                        deferredDivChange[i] = false;
                        setNow(i);
                    }
                }
            }
            setNow(eng);
            return true;
        }
        else if (mode_ == SYNC && MIDIcounter[eng] >= MIDIclockDiv[eng]) {
            MIDIcounter[eng] = 0;
            return true;
        }
        return false;
    }

    int getTempo() {
        if (mode_ == FREE) {
            return current_tempo;
        }
        else {
            return sync_tempo;
        }
    }

    size_t getInterval() {
        if (mode_ == FREE) {
            return intervalUsFree;
        }
        else {
            return intervalUsSync + syncDelayBoost;
        }
    }

    float getDiv(size_t eng) {
        if (mode_ == FREE) {
            return freeClockMults[FreeDivPos[eng]];
        }
        else {
            return syncClockMults[SyncDivPos[eng]];
        }
    }

    void incrementCounters() {
        for (size_t i = 0; i <= kMasterClockSlot; ++i) {
            intervalCounter[i]++;
        }
    }

    void toggleClockMode() {
        mode_ = !mode_;
    }

    int getClockMode() {
        return mode_;
    }

    int getClockDivPos(size_t eng) {
        if (mode_ == SYNC) {
            return SyncDivPos[eng];
        }
        else {
            return FreeDivPos[eng];
        }
    }

    void fillLEDdata(float *leds, size_t eng) {
        if (mode_ == SYNC) {
            leds[0] = syncDivs[SyncDivPos[eng]].r1;
            leds[1] = syncDivs[SyncDivPos[eng]].g1;
            leds[2] = syncDivs[SyncDivPos[eng]].b1;
            leds[3] = syncDivs[SyncDivPos[eng]].r2;
            leds[4] = syncDivs[SyncDivPos[eng]].g2;
            leds[5] = syncDivs[SyncDivPos[eng]].b2;
        }
        else {
            leds[0] = freeDivs[newFreeDivPos[eng]].r1;
            leds[1] = freeDivs[newFreeDivPos[eng]].g1;
            leds[2] = freeDivs[newFreeDivPos[eng]].b1;
            leds[3] = freeDivs[newFreeDivPos[eng]].r2;
            leds[4] = freeDivs[newFreeDivPos[eng]].g2;
            leds[5] = freeDivs[newFreeDivPos[eng]].b2;
        }
    }

    void changeTempo(int turns) {
        current_tempo += turns;
        if (current_tempo > kMaxTempo) {
            current_tempo = kMaxTempo;
        }
        else if (current_tempo < kMinTempo) {
            current_tempo = kMinTempo;
        }

        intervalUsFree = 60000000 / current_tempo;

        float midi_clock_hz = static_cast<float>(current_tempo) * 12.f / 60.f;
        uint32_t tick_rate = base_freq_ / (prescaler_ + 1);
        uint32_t arr = (tick_rate / midi_clock_hz) - 1;

        clock_timer_->SetPeriod(arr);
    }

    void setTempo(size_t t) {
        current_tempo = t;

        intervalUsFree = 60000000 / current_tempo;

        float midi_clock_hz = static_cast<float>(current_tempo) * 12.f / 60.f;
        uint32_t tick_rate = base_freq_ / (prescaler_ + 1);
        uint32_t arr = (tick_rate / midi_clock_hz) - 1;

        clock_timer_->SetPeriod(arr);
    }

    void changeDiv(int turns, size_t eng) {
        if (mode_ == SYNC) {
            syncEncoderCounter[eng] += turns;
            if (syncEncoderCounter[eng] < 0) {
                syncEncoderCounter[eng] = 0;
            }
            else if (syncEncoderCounter[eng] > 60) {
                syncEncoderCounter[eng] = 60;
            }

            bool change_ = false;
            if (syncEncoderCounter[eng] < syncDivs[SyncDivPos[eng]].min_enc) {
                SyncDivPos[eng]--;
                change_ = true;
            }
            else if (syncEncoderCounter[eng] > syncDivs[SyncDivPos[eng]].max_enc) {
                SyncDivPos[eng]++;
                change_ = true;
            }

            if (change_) {
                size_t new_min = syncDivs[SyncDivPos[eng]].min_enc;
                size_t new_max = syncDivs[SyncDivPos[eng]].max_enc;
                syncEncoderCounter[eng] = new_min + (new_max - new_min) / 2;
                MIDIclockDiv[eng] = syncDivs[SyncDivPos[eng]].clock_division;
            }
        }
        else {
            freeEncoderCounter[eng] += turns;
            if (freeEncoderCounter[eng] < 0) {
                freeEncoderCounter[eng] = 0;
            }
            else if (freeEncoderCounter[eng] > 60) {
                freeEncoderCounter[eng] = 60;
            }

            bool change_ = false;
            if (freeEncoderCounter[eng] < freeDivs[newFreeDivPos[eng]].min_enc) {
                newFreeDivPos[eng]--;
                deferredDivChange[eng] = true;
                change_ = true;
            }
            else if (freeEncoderCounter[eng] > freeDivs[newFreeDivPos[eng]].max_enc) {
                newFreeDivPos[eng]++;
                deferredDivChange[eng] = true;
                change_ = true;
            }

            if (change_) {
                size_t new_min = freeDivs[newFreeDivPos[eng]].min_enc;
                size_t new_max = freeDivs[newFreeDivPos[eng]].max_enc;
                freeEncoderCounter[eng] = new_min + (new_max - new_min) / 2;
            }
        }
    }

    void setDiv(size_t eng, size_t div) {
        if (mode_ == FREE) {
            newFreeDivPos[eng] = div;
        }
        else {
            MIDIclockDiv[eng] = div;
        }
        deferredDivChange[eng] = true;
    }

    /** Apply a div position immediately (used when starting secondary tracks,
     *  where waiting for the deferred change would leave a stale interval). */
    void setDivImmediate(size_t eng, size_t div) {
        if (div > 4) {
            div = 4;
        }
        if (mode_ == FREE) {
            FreeDivPos[eng] = newFreeDivPos[eng] = static_cast<uint8_t>(div);
            calculatedInterval[eng] = freeDivs[div].clock_division;
            deferredDivChange[eng] = false;
        }
        else {
            SyncDivPos[eng] = static_cast<uint8_t>(div);
            MIDIclockDiv[eng] = syncDivs[div].clock_division;
        }
        setNow(eng);
    }

    void setNow(size_t eng) {
        if (mode_ == FREE) {
            intervalCounter[eng] = 0;
        }
        else {
            MIDIcounter[eng] = 0;
        }
    }

    void processMidiClock() {
        AvgIdx++;
        // increment MIDI counters for existing logic
        for (size_t i = 0; i < kNumClockTracks; ++i) {
            MIDIcounter[i]++;
        }
    }

    void averageMidiClock() {
        constexpr float alpha = 0.1f;
        
        size_t now = System::GetTick();

        if (AvgIdx == 0) {
            last_time_ = now;
        }
        if (AvgIdx >= 24) {
            size_t inst_interval = (now - last_time_) / (System::GetTickFreq() / 1000000);
            intervalUsSync_f += alpha * ((float)(inst_interval >> 1) - intervalUsSync_f);
            intervalUsSync = (size_t)(intervalUsSync_f + 0.5f);
            AvgIdx = 0;
            sync_tempo = 60000000 / intervalUsSync;

            int32_t d = (int32_t)intervalUsSync - 151520;
            if (d < 0) {
                d = 0;
            }
            syncDelayBoost = (size_t)((138 * d * d) / 1000000000 + (194 * d) / 10000 + 3900);
        }
    }

    float processTapClock(float enc_value) {
        uint32_t now = System::GetNow();
        float ret;
        if (now - tapTempoTimer > tapTempoTimeout) {
            ret = enc_value;
        }
        else {
            current_tempo = static_cast<uint32_t>(120000.f / (now - tapTempoTimer)); // 2 beats per tap interval
            current_tempo = current_tempo > kMaxTempo ? kMaxTempo : current_tempo;

            changeTempo(0);

            ret = static_cast<float>(current_tempo - kMinTempo) / static_cast<float>(kMaxTempo - kMinTempo);
        }
        tapTempoTimer = now;
        return ret;
    }

    int mode_;

    /** Sequence clock slots: 0,1 = primary chromatic/slice, 2,3 = secondary. */
    static constexpr size_t kNumClockTracks = 4;
    /** Master counter slot that applies deferred div changes for all tracks. */
    static constexpr size_t kMasterClockSlot = 4;

    private:
    float calculatedInterval[kNumClockTracks + 1];

    size_t intervalCounter[kNumClockTracks + 1];
    uint8_t MIDIcounter[kNumClockTracks + 1];

    uint8_t MIDIclockDiv[kNumClockTracks + 1];

    uint8_t SyncDivPos[kNumClockTracks];
    uint8_t FreeDivPos[kNumClockTracks];
    uint8_t newSyncDivPos[kNumClockTracks];
    uint8_t newFreeDivPos[kNumClockTracks];

    uint32_t current_tempo;
    uint32_t sync_tempo;
    float noteTime[kNumClockTracks];

    int32_t syncEncoderCounter[kNumClockTracks];
    int32_t freeEncoderCounter[kNumClockTracks];

    size_t intervalUsFree, intervalUsSync;
    float intervalUsSync_f;
    size_t syncDelayBoost = 0;

    size_t last_time_;
    size_t AvgIdx;

    uint32_t MIDIclockTimer;

    uint32_t tapTempoTimer;

    uint32_t clockPulseCounter;
    float clockPulseInterval;

    TimerHandle *clock_timer_;
    size_t base_freq_;
    size_t prescaler_;

    bool deferredDivChange[kNumClockTracks];
};