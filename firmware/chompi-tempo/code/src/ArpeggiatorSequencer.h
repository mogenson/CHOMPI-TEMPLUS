#pragma once
#include "clockManager.h"
#include "SampleEngine.h"
#include "SliceEngine.h"
#include "EngineBase.h"
#include "hardware.h"
#include "OptionsManager.h"
#include "temp_led_stuff.h"

struct NoteInfo {
    int8_t key_;
    float transpose_nn_;
    uint32_t order_;
    uint32_t timestamp_;
    int8_t key_number_;
    bool remove_;
};

constexpr size_t kMaxDeferFrames = 30;
constexpr size_t kNumEngines = 2;

constexpr size_t keyMap[32] = {99, 99, 99, 7, 99, 99, 8, 1, 2, 4, 5, 7, 3, 6, 8, 
                                    0, 9, 11, 12, 14, 16, 10, 13, 15, 17, 19, 21, 23, 24, 18, 20, 22};

enum patternMode {
    SEQUENCE,
    ARP_UP,
    ARP_DOWN,
    ARP_PP,
    ARP_RANDOM
};

enum restMode {
    NONE,
    LAST,
    SECOND_LAST,
    MIDDLE_TWO,
    ONLY_FIRST
};

bool restPatterns[5][20] = {
    {true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true},
    {true, true, true, false, true, true, true, false, true, true, true, false, true, true, true, false, true, true, true, false},
    {true, true, false, false, true, true, false, false, true, true, false, false, true, true, false, false, true, true, false, false},
    {true, false, true, false, true, false, true, false, true, false, true, false, true, false, true, false, true, false, true, false},
    {true, false, true, true, false, true, false, true, true, false, true, false, true, true, false, true, false, true, true, false}
};

class ArpeggiatorSequencer {
    public:
    ArpeggiatorSequencer() {}
    ~ArpeggiatorSequencer() {}

    enum randomEvent {
        PITCH_UP,
        PITCH_DOWN,
        REST
    };

    static constexpr uint32_t kLongPressDurationMs = 1000;

    void Init(BaseEngine **engines, clockManager *clockManager, Hardware *hw, OptionsManager *options) {
        engines_ = engines;
        clock_manager_ = clockManager;
        hw_ = hw;

        play_[0] = play_[1] = false;
        latch_[0] = latch_[1] = false;
        pattern_[0] = pattern_[1] = SEQUENCE;
        rest_pattern_[0] = rest_pattern_[1] = NONE;
        just_changed_pattern_[0] = just_changed_pattern_[1] = false;

        curIdx[0] = curIdx[1] = 0;
        next_order_[0] = next_order_[1] = 0;
        prev_played_key_[0] = prev_played_key_[1] = -1;

        left_lights_ = true;

        engine_type_ = 0;
        sustainMode_[0] = sustainMode_[1] = false;
        sustain_activated_time_[0] = sustain_activated_time_[1] = 0;
        latch_key_ = false;

        midi_out_channel_[0] = options->midi_ch_out_chroma;
        midi_out_channel_[1] = options->midi_ch_out_slice;
        transport_out_ = options->transport_type == 0 || options->transport_type == 1;
    }

    void checkAndPop() { //This is going to send extra STOPs but I think its ok
        for (size_t i = 0; i < kNumEngines; ++i) {
            if (clock_edge_[i]) {
                if ((notes[i].size() > 0 && play_[i]) || just_swapped_sequence_[i]) { // Redundant check
                    if (notes[i].size() > 0 && (curIdx[i] < 0 || curIdx[i] >= static_cast<int16_t>(notes[i].size()))) {
                        curIdx[i] = 0;
                    }
                    if (restPatterns[rest_pattern_[i]][restIdx[i]]) {
                        pushKeyRequest(false, i);
                        if (notes[i].size() > 0 && notes[i][curIdx[i]].remove_) {
                            notes[i].erase(notes[i].begin() + curIdx[i]);
                            if (notes[i].empty()) {
                                curIdx[i] = 0;
                            }
                            else if (curIdx[i] >= static_cast<int16_t>(notes[i].size())) {
                                curIdx[i] = static_cast<int16_t>(notes[i].size()) - 1;
                            }
                        }
                        if (notes[i].size() > 0) {
                            getNewIdx(false, i);
                            getNewRestIdx(i);
                            pushKeyRequest(true, i);
                        }
                    }
                    else {
                        pushKeyRequest(false, i);
                        if (notes[i].size() > 0 && notes[i][curIdx[i]].remove_) {
                            notes[i].erase(notes[i].begin() + curIdx[i]);
                            if (notes[i].empty()) {
                                curIdx[i] = 0;
                            }
                            else if (curIdx[i] >= static_cast<int16_t>(notes[i].size())) {
                                curIdx[i] = static_cast<int16_t>(notes[i].size()) - 1;
                            }
                        }
                        getNewRestIdx(i);
                    }
                }
                if (i == engine_type_) {
                    left_lights_ = !left_lights_;
                }
                clock_edge_[i] = false;
            }
        }
    }

    void ProcessKeyRequests() {
        for (size_t i = 0; i < kNumEngines; ++i) {
            if (deferring_trig_[i]) {
                if (notes[i].empty()) {
                    deferring_trig_[i] = false;
                }
                else {
                    defer_frames_[i]++;
                    if (defer_frames_[i] >= kMaxDeferFrames) {
                        if (curIdx[i] < 0 || curIdx[i] >= static_cast<int16_t>(notes[i].size())) {
                            curIdx[i] = 0;
                        }
                        engines_[i]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                            out_pitch_[i], notes[i][curIdx[i]].key_, 127.f));

                        deferring_trig_[i] = false;

                        engines_[i]->handleRetrigEnv(false, notes[i][curIdx[i]].key_);
                    }
                }
            }
        }
        while (!request_fifo.IsEmpty()) {
            KeyRequest req = request_fifo.PopFront();
            if (latch_[engine_type_]) {
                //seq mode
                if (req.type_ == KeyRequest::Type::START) {
                    if (getKeyCount(req.key_, engine_type_) < chompi::kMaxNotesPerKey) {
                        addKey(req);
                        if (pattern_[engine_type_] != SEQUENCE) {
                            sortByKey();
                        }
                    }
                }
                else if (req.type_ == KeyRequest::Type::REMOVE_LAST) {
                    int targetIdx = -1;
                    uint32_t maxOrder = 0;
                    for (size_t i = 0; i < notes[engine_type_].size(); ++i) {
                        if (notes[engine_type_][i].key_ == req.key_ && !notes[engine_type_][i].remove_) {
                            if (targetIdx == -1 || notes[engine_type_][i].order_ >= maxOrder) {
                                targetIdx = static_cast<int>(i);
                                maxOrder = notes[engine_type_][i].order_;
                            }
                        }
                    }
                    if (targetIdx != -1) {
                        size_t idx = static_cast<size_t>(targetIdx);
                        if (play_[engine_type_] && idx == static_cast<size_t>(curIdx[engine_type_])) {
                            notes[engine_type_][idx].remove_ = true;
                        }
                        else {
                            if (idx < static_cast<size_t>(curIdx[engine_type_])) {
                                curIdx[engine_type_]--;
                            }
                            notes[engine_type_].erase(notes[engine_type_].begin() + idx);
                            if (notes[engine_type_].empty()) {
                                curIdx[engine_type_] = 0;
                            }
                            else if (curIdx[engine_type_] >= static_cast<int16_t>(notes[engine_type_].size())) {
                                curIdx[engine_type_] = static_cast<int16_t>(notes[engine_type_].size()) - 1;
                            }
                        }
                        if (sustainMode_[engine_type_] && getKeyCount(req.key_, engine_type_) == 0) {
                            engines_[engine_type_]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                                req.transpose_nn_, req.key_, 127.f));
                            hw_->queueMidiNote(midi_out_channel_[engine_type_], static_cast<int>(req.transpose_nn_ + 60), 127, NoteOff);
                        }
                    }
                    else if (sustainMode_[engine_type_]) {
                        engines_[engine_type_]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                            req.transpose_nn_, req.key_, 127.f));
                        hw_->queueMidiNote(midi_out_channel_[engine_type_], static_cast<int>(req.transpose_nn_ + 60), 127, NoteOff);
                    }
                }
            }
            else {
                //arp mode
                if (req.type_ == KeyRequest::Type::START) {
                    addKey(req);
                    if (pattern_[engine_type_] != SEQUENCE) {
                        sortByKey();
                    }
                }
                else if (req.type_ == KeyRequest::Type::STOP) {
                    for (size_t i = 0; i < notes[engine_type_].size(); ++i) {
                        if (notes[engine_type_][i].key_ == req.key_) {
                            if (i == static_cast<size_t>(curIdx[engine_type_])) {
                                notes[engine_type_][i].remove_ = true;
                            }
                            else {
                                if (i < static_cast<size_t>(curIdx[engine_type_])) {
                                    curIdx[engine_type_]--;
                                }
                                notes[engine_type_].erase(notes[engine_type_].begin() + i);
                            }
                            break;
                        }
                    }
                }
            }
        }
    }

    void pushKeyRequest(bool start, size_t i) {
        if (start) {
            out_pitch_[i] = notes[i][curIdx[i]].transpose_nn_;
            if (i == 1) {
                out_pitch_[i] = 0.f;
            }
            bool event = static_cast<float>(rand()) / static_cast<float>(RAND_MAX) < randomness_[i];
            if (event) {
                size_t event_type = static_cast<randomEvent>(rand() % 2);
                switch (event_type) {
                    case randomEvent::PITCH_UP: {
                        out_pitch_[i] += 12.f;
                    }
                    break;
                    case randomEvent::PITCH_DOWN: {
                        out_pitch_[i] -= 12.f;
                    }
                    break;
                }
            }
            if (skip_next_note_[i]) {
                skip_next_note_[i] = false;
                prev_played_key_[i] = -1;
                return;
            }
            int8_t cur_key = notes[i][curIdx[i]].key_;
            bool is_rest = (i == 0 && cur_key == 28);
            if (!is_rest) {
                if (notes[i].size() == 1 || prev_played_key_[i] == cur_key) {
                    deferring_trig_[i] = true;
                    defer_frames_[i] = 0;
                    engines_[i]->handleRetrigEnv(true, cur_key);
                }
                else {
                    engines_[i]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                        out_pitch_[i], cur_key, 127.f));
                }
            }
            prev_played_key_[i] = -1;
            if (i == engine_type_) {
                size_t interval = (clock_manager_->getInterval() / 1000) * clock_manager_->getDiv(engine_type_);
                size_t now = System::GetNow();
                note_end_time_ = now + interval - 50;
            }
            if (!is_rest) {
                hw_->queueMidiNote(midi_out_channel_[i], static_cast<int>(notes[i][curIdx[i]].transpose_nn_ + 60), 127, NoteOn);
            }
        }
        else {
            int8_t stop_key = -1;
            float stop_nn = 0.f;
            float stop_midi_nn = 0.f;
            if (just_swapped_sequence_[i]) {
                stop_key = tempNote[i].key_;
                stop_nn = i == 0 ? tempNote[0].transpose_nn_ : 0.f;
                stop_midi_nn = tempNote[i].transpose_nn_;
                just_swapped_sequence_[i] = false;
                if (!play_[i]) {
                    skip_next_note_[i] = true;
                }
            }
            else if (just_changed_pattern_[i]) {
                stop_key = patternSwitchNote[i].key_;
                stop_nn = i == 0 ? patternSwitchNote[0].transpose_nn_ : 0.f;
                stop_midi_nn = patternSwitchNote[i].transpose_nn_;
                just_changed_pattern_[i] = false;
            }
            else {
                stop_key = notes[i][curIdx[i]].key_;
                stop_nn = i == 0 ? notes[0][curIdx[0]].transpose_nn_ : 0.f;
                stop_midi_nn = notes[i][curIdx[i]].transpose_nn_;
            }
            if (!(i == 0 && stop_key == 28)) {
                engines_[i]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                    stop_nn, stop_key, 127.f));
                prev_played_key_[i] = stop_key;
                hw_->queueMidiNote(midi_out_channel_[i], static_cast<int>(stop_midi_nn + 60), 127, NoteOff);
            }
            else {
                prev_played_key_[i] = -1;
            }
        }
    }

    void Prepare() {
        ProcessKeyRequests();
        if (play_[0] || play_[1] || just_swapped_sequence_[0] || just_swapped_sequence_[1]) {
            checkAndPop();
        }
        checkSustain();
        checkDecouplePlay();
    }

    void setPlay(bool rising) {
        if (!rising) {
            play_key_ = false;
            if (just_decoupled_) {
                just_decoupled_ = false;
                return;
            }
            if (play_[0] && play_[1] && !just_turned_on_) {
                play_[0] = play_[1] = false;
                stopVoice(2);
                purgeRemovedNotes(0);
                purgeRemovedNotes(1);
                if (clock_manager_->getClockMode() == FREE && transport_out_) {
                    hw_->queueMidiTransport(midi_out_channel_[engine_type_], false);
                }
            }
            if (just_turned_on_) {
                just_turned_on_ = false;
            }
        }
        else {
            if (play_[0] ^ play_[1]) {
                play_[0] = play_[1] = true;
                getNewIdx(true, engine_type_);
                just_turned_on_ = true;
                if (sustainMode_[engine_type_]) {
                    stopEngineVoices(engine_type_);
                    sustainMode_[engine_type_] = false;
                }
                if (clock_manager_->getClockMode() == FREE && transport_out_) {
                    hw_->queueMidiTransport(midi_out_channel_[engine_type_], true);
                }
            }
            else if (!play_[0] && !play_[1]) {
                play_[0] = play_[1] = true;
                if (sustainMode_[engine_type_]) {
                    stopEngineVoices(engine_type_);
                    sustainMode_[engine_type_] = false;
                }
                getNewIdx(true, 0);
                getNewIdx(true, 1);
                prev_played_key_[0] = prev_played_key_[1] = -1;
                clock_edge_[0] = clock_edge_[1] = false;
                clock_manager_->setNow(0);
                clock_manager_->setNow(1);
                clock_manager_->setNow(2);
                for (size_t i = 0; i < kNumEngines; ++i) {
                    if (notes[i].size()) {
                        pushKeyRequest(true, i);
                    }
                }
                just_turned_on_ = true;
                if (clock_manager_->getClockMode() == FREE && transport_out_) {
                    hw_->queueMidiTransport(midi_out_channel_[engine_type_], true);
                }
            }
            last_play_press_ = System::GetNow();
            play_key_ = true;
        }
    }

    bool getPlay(size_t eng) {
        return play_[eng];
    }

    size_t getPlayType() {
        if (play_[engine_type_]) {
            return 2;
        }
        if (!play_[engine_type_] && play_[engine_type_ ^ 1]) {
            return 1;
        }
        else {
            return 0;
        }
    }

    void setPlayDirect(size_t eng, bool on) {
        play_[eng] = on;
    }

    void setPlayTransport(bool on) {
        if (on) {
            play_[0] = play_[1] = true;
            getNewIdx(true, 0);
            getNewIdx(true, 1);
            prev_played_key_[0] = prev_played_key_[1] = -1;
            clock_edge_[0] = clock_edge_[1] = false;
            for (size_t i = 0; i < kNumEngines; ++i) {
                if (notes[i].size()) {
                    pushKeyRequest(true, i);
                }
            }
        }
        else {
            play_[0] = play_[1] = false;
            stopVoice(2);
            purgeRemovedNotes(0);
            purgeRemovedNotes(1);
        }
    }

    void setEngine(bool g) {
        engine_type_ = g ? 0 : 1;
    }

    bool checkNotePlaying(float req_nn_) {
        if (play_[engine_type_] && !notes[engine_type_].empty() &&
            curIdx[engine_type_] >= 0 && curIdx[engine_type_] < static_cast<int16_t>(notes[engine_type_].size()) &&
            req_nn_ == notes[engine_type_][curIdx[engine_type_]].transpose_nn_) {
            return true;
        }
        return false;
    }

    void setLatch(bool rising) {
        if (rising) {
            latch_key_ = true;
            last_latch_press_ = System::GetNow();
            if (just_set_latch_) {
                just_set_latch_ = false;
                return;
            }
            if (!latch_[engine_type_]) {
                latch_[engine_type_] = true;
                just_set_latch_ = true;
            }
        }
        else {
            latch_key_ = false;
            if (just_set_latch_) {
                just_set_latch_ = false;
                return;
            }
            if (sustainMode_[engine_type_]) {
                sustainMode_[engine_type_] = false;
                latch_[engine_type_] = true;
                stopAllVoices();
            }
            else {
                if (latch_[engine_type_]) {
                    latch_[engine_type_] = false;
                }

                if (!latch_[engine_type_]) {
                    stopVoice(engine_type_);
                    notes[engine_type_].clear();
                    curIdx[engine_type_] = 0;
                    next_order_[engine_type_] = 0;
                    prev_played_key_[engine_type_] = -1;
                }
            }
        }
    }

    bool getLatch() {
        return latch_[engine_type_];
    }

    size_t getLatchType(size_t eng) {
        // pack latch as bit1 and sustain as bit0 -> 0..3
        return (static_cast<size_t>(latch_[eng]) << 1)
            | static_cast<size_t>(sustainMode_[eng]);
    }

    void setLatchDirect(size_t eng, size_t state) {
        latch_[eng] = (state >> 1) & 1u;
        sustainMode_[eng] = state & 1u;

        if (sustainMode_[eng]) {
            bool started[64] = {false};
            for (size_t i = 0; i < notes[eng].size(); ++i) {
                int8_t k = notes[eng][i].key_;
                if (k >= 0 && k < 64 && !started[k] && !(eng == 0 && k == 28)) {
                    started[k] = true;
                    float nn = eng == 0 ? notes[eng][i].transpose_nn_ : 0.f;
                    engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START, nn, k, 127.f));
                    hw_->queueMidiNote(midi_out_channel_[eng], static_cast<size_t>(notes[eng][i].transpose_nn_ + 60), 127, NoteOn);
                }
            }
        }
    }

    bool getLeftLights() {
        return left_lights_;
    }

    void checkDecouplePlay() {
        if ((System::GetNow() - last_play_press_ > kLongPressDurationMs) && (play_key_ && play_[engine_type_])) {
            stopVoice(engine_type_);
            play_[engine_type_] = false;
            purgeRemovedNotes(engine_type_);
            just_decoupled_ = true;
            //notes[engine_type_].clear();
        }
    }

    void checkSustain() {
        if ((System::GetNow() - last_latch_press_ > kLongPressDurationMs) && (latch_key_ && !play_[engine_type_] && latch_[engine_type_] && !sustainMode_[engine_type_])) {
            sustainMode_[engine_type_] = true;
            sustain_activated_time_[engine_type_] = System::GetNow();
            just_set_latch_ = true;

            // First start all sequence keys (deduplicated per key)
            bool started[64] = {false};
            for (size_t i = 0; i < notes[engine_type_].size(); ++i) {
                int8_t k = notes[engine_type_][i].key_;
                if (k >= 0 && k < 64 && !started[k] && !(engine_type_ == 0 && k == 28)) {
                    started[k] = true;
                    engines_[engine_type_]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                                notes[engine_type_][i].transpose_nn_, k, 127.f));
                }
            }

            // Then get all active non-sequence keys into sequence
            uint16_t activeKeys[NUM_VOICES] = {255, 255, 255, 255, 255, 255, 255, 255};
            float transpose_nns_[NUM_VOICES] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
            engines_[engine_type_]->getActiveKeys(activeKeys, transpose_nns_);
            for (size_t i = 0; i < NUM_VOICES; ++i) {
                if (activeKeys[i] != 255 && !isKeyInSeq(activeKeys[i], engine_type_)) {
                    NoteInfo info;
                    info.key_ = activeKeys[i];
                    info.order_ = next_order_[engine_type_]++;
                    info.transpose_nn_ = transpose_nns_[i];
                    info.key_number_ = keyMap[info.key_];
                    info.remove_ = false;
                    notes[engine_type_].push_back(info);
                }
            }
        }
    }

    bool getSustain() {
        return sustainMode_[engine_type_];
    }

    uint32_t getSustainActivatedTime() const {
        return sustain_activated_time_[engine_type_];
    }

    bool getEngineSustain(size_t e) { // I am trying to avoid as much as possible modifying anything that already exists
        return sustainMode_[e];
    }

    void stopForBankSwitch(size_t eng) {
        if (eng >= kNumEngines) {
            return;
        }
        bool was_playing = play_[eng] || sustainMode_[eng];
        play_[eng] = false;
        if (sustainMode_[eng]) {
            stopEngineVoices(eng);
            sustainMode_[eng] = false;
        }
        else {
            stopVoice(eng);
        }
        purgeRemovedNotes(eng);
        clock_edge_[eng] = false;
        deferring_trig_[eng] = false;
        just_swapped_sequence_[eng] = false;
        just_changed_pattern_[eng] = false;
        skip_next_note_[eng] = false;
        if (was_playing && !play_[0] && !play_[1] && clock_manager_->getClockMode() == FREE && transport_out_) {
            hw_->queueMidiTransport(midi_out_channel_[eng], false);
        }
    }

    void stopVoice(size_t eng) {
        if (eng == 2) {
            for (size_t i = 0; i < kNumEngines; ++i) {
                if (!notes[i].empty() && curIdx[i] >= 0 && curIdx[i] < static_cast<int16_t>(notes[i].size())) {
                    int8_t k = notes[i][curIdx[i]].key_;
                    if (!(i == 0 && k == 28)) {
                        engines_[i]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                            0.f, k, 127.f));
                        hw_->queueMidiNote(midi_out_channel_[i], static_cast<int>(notes[i][curIdx[i]].transpose_nn_ + 60), 127, NoteOff);
                    }
                }
                prev_played_key_[i] = -1;
            }
        }
        else {
            if (!notes[eng].empty() && curIdx[eng] >= 0 && curIdx[eng] < static_cast<int16_t>(notes[eng].size())) {
                int8_t k = notes[eng][curIdx[eng]].key_;
                if (!(eng == 0 && k == 28)) {
                    engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                        0.f, k, 127.f));
                    hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(notes[eng][curIdx[eng]].transpose_nn_ + 60), 127, NoteOff);
                }
            }
            prev_played_key_[eng] = -1;
        }
    }

    bool isCurStepPendingRemoval(size_t key, size_t eng) const {
        return play_[eng] && !notes[eng].empty() &&
               curIdx[eng] >= 0 && curIdx[eng] < static_cast<int16_t>(notes[eng].size()) &&
               notes[eng][curIdx[eng]].key_ == static_cast<int8_t>(key) &&
               notes[eng][curIdx[eng]].remove_;
    }

    bool isKeyPlaying(size_t key) {
        if (isCurStepPendingRemoval(key, engine_type_)) {
            return false;
        }
        bool led_on = false;
        if (engines_[engine_type_]->isKeyPlaying(key)) {
            led_on = true;
        }
        else if (engine_type_ == 0 && play_[0] && !notes[0].empty() &&
                 curIdx[0] >= 0 && curIdx[0] < static_cast<int16_t>(notes[0].size()) &&
                 notes[0][curIdx[0]].key_ == 28 && key == 28) {
            led_on = true;
        }
        if (play_[engine_type_] && !notes[engine_type_].empty()) {
            volatile size_t next_key = notes[engine_type_][peekNextNote()].key_;
            volatile size_t now = System::GetNow();
            if (key == next_key && now > note_end_time_) {
                led_on = false;
            }
        }
        return led_on;
    }

    void incrementPattern() {
        uint8_t old_pattern_ = pattern_[engine_type_];
        pattern_[engine_type_]++;
        if (pattern_[engine_type_] > 4) {
            pattern_[engine_type_] = SEQUENCE;
        }
        if (old_pattern_ == SEQUENCE) {
            if (!just_changed_pattern_[engine_type_]) {
                just_changed_pattern_[engine_type_] = true;
                patternSwitchNote[engine_type_] = notes[engine_type_][curIdx[engine_type_]];
            }
            sortByKey();
        }
        else if (old_pattern_ == ARP_RANDOM) {
            if (!just_changed_pattern_[engine_type_]) {
                just_changed_pattern_[engine_type_] = true;
                patternSwitchNote[engine_type_] = notes[engine_type_][curIdx[engine_type_]];
            }
            std::sort(notes[engine_type_].begin(), notes[engine_type_].end(), [](const NoteInfo& a, const NoteInfo& b) {
                return a.order_ < b.order_;
            });
        }
    }

    uint8_t getPattern() {
        return pattern_[engine_type_];
    }

    void incrementRestMode() {
        rest_pattern_[engine_type_]++;
        if (rest_pattern_[engine_type_] > 4) {
            rest_pattern_[engine_type_] = NONE;
        }
    }

    uint8_t getRestMode() {
        return rest_pattern_[engine_type_];
    }

    void setPattern(size_t eng, size_t pat) {
        pattern_[eng] = pat;
    }

    void setRestMode(size_t eng, size_t rst) {
        rest_pattern_[eng] = rst;
    }

    size_t getKeyCount(size_t key, size_t eng) const {
        size_t count = 0;
        for (size_t i = 0; i < notes[eng].size(); ++i) {
            if (notes[eng][i].key_ == static_cast<int8_t>(key) && !notes[eng][i].remove_) {
                ++count;
            }
        }
        return count;
    }

    bool isKeyInSeq(size_t key, size_t eng) const {
        return getKeyCount(key, eng) > 0;
    }

    bool isRestPlaying(size_t key) {
        if (isCurStepPendingRemoval(key, 1)) {
            return false;
        }
        for (size_t i = 0; i < notes[1].size(); ++i) {
            if (notes[1][curIdx[1]].key_ == static_cast<int8_t>(key)) {
                return true;
            }
        }
        return false;
    }

    void setClockEdge(size_t eng) {
        clock_edge_[eng] = true;
    }

    void setSequence(size_t eng, std::vector<NoteInfo> *seq) {
        notes[eng] = *seq;
        uint32_t max_order = 0;
        for (const auto& n : notes[eng]) {
            if (n.order_ >= max_order) {
                max_order = n.order_ + 1;
            }
        }
        next_order_[eng] = max_order;
        if (notes[eng].empty() || curIdx[eng] >= static_cast<int16_t>(notes[eng].size())) {
            curIdx[eng] = 0;
        }
        prev_played_key_[eng] = -1;
    }

    std::vector<NoteInfo> *getSequence(size_t eng) {
        return &notes[eng];
    }

    void setTempNote() {
        if (sustainMode_[engine_type_]) {
            stopAllVoices();
            return;
        }
        if (!just_swapped_sequence_[0] && !just_swapped_sequence_[1]) {
            for (size_t i = 0; i < kNumEngines; ++i) {
                if (notes[i].size()) {
                    tempNote[i] = notes[i][curIdx[i]];
                    just_swapped_sequence_[i] = true;
                }
            }
        }
    }

    void checkTempNote() {
        for (size_t i = 0; i < kNumEngines; ++i) {
            if (sustainMode_[i]) {
                just_swapped_sequence_[i] = false;
            }
        }
    }

    void setRandomness(float val, size_t eng) {
        randomness_[eng] = val;
    }

    FIFO<KeyRequest, 64> request_fifo;
    std::vector<NoteInfo> notes[kNumEngines];

    private:

    void getNewIdx(bool getFirstElement, size_t i) {
        if (notes[i].size()) {
            if (getFirstElement) {
                switch (pattern_[i]) {
                    case SEQUENCE: {
                        curIdx[i] = 0;
                    }
                    break;
                    case ARP_UP: {
                        curIdx[i] = 0;
                    }
                    break;
                    case ARP_DOWN: {
                        curIdx[i] = notes[i].size() - 1;
                    }
                    break;
                    case ARP_PP: {
                        curIdx[i] = 0;
                    }
                    break;
                    case ARP_RANDOM: {
                        curIdx[i] = rand() % notes[i].size();
                    }
                    break;
                }
                restIdx[i] = 0;
            }
            else {
                switch (pattern_[i]) {
                    case SEQUENCE: {
                        curIdx[i]++;
                        if (curIdx[i] > static_cast<int>(notes[i].size()) - 1) {
                            curIdx[i] = 0;
                        }
                    }
                    break;
                    case ARP_UP: {
                        curIdx[i]++;
                        if (curIdx[i] > static_cast<int>(notes[i].size()) - 1) {
                            curIdx[i] = 0;
                        }
                    }
                    break;
                    case ARP_DOWN: {
                        curIdx[i]--;
                        if (curIdx[i] < 0) {
                            curIdx[i] = notes[i].size() - 1;
                        }
                    }
                    break;
                    case ARP_PP: {
                        static bool up_;
                        if (up_) {
                            curIdx[i]++;
                            if (curIdx[i] > static_cast<int>(notes[i].size()) - 1) {
                                curIdx[i]--;
                                up_ = false;
                            }
                        }
                        else {
                            curIdx[i]--;
                            if (curIdx[i] < 0) {
                                curIdx[i]++;
                                up_ = true;
                            }
                        }
                    }
                    break;
                    case ARP_RANDOM: {
                        curIdx[i] = rand() % notes[i].size();
                    }
                    break;
                }
            }
        }
    }

    size_t peekNextNote() {
        int32_t next_note = 0;
        switch (pattern_[engine_type_]) {
            case SEQUENCE: {
                next_note = curIdx[engine_type_] + 1;
                if (next_note > static_cast<int32_t>(notes[engine_type_].size()) - 1) {
                    next_note = 0;
                }
            }
            break;
            case ARP_UP: {
                next_note = curIdx[engine_type_] + 1;
                if (next_note > static_cast<int32_t>(notes[engine_type_].size()) - 1) {
                    next_note = 0;
                }
            }
            break;
            case ARP_DOWN: {
                next_note = curIdx[engine_type_] - 1;
                if (next_note < 0) {
                    next_note = notes[engine_type_].size() - 1;
                }
            }
            break;
            case ARP_PP: {
                static bool up_;
                if (up_) {
                    next_note = curIdx[engine_type_] + 1;
                    if (next_note > static_cast<int32_t>(notes[engine_type_].size()) - 1) {
                        next_note--;
                        up_ = false;
                    }
                }
                else {
                    next_note = curIdx[engine_type_] - 1;
                    if (next_note < 0) {
                        next_note++;
                        up_ = true;
                    }
                }
            }
            break;
            case ARP_RANDOM: {
                
            }
            break;
        }
        return next_note;
    }

    void getNewRestIdx(size_t i) {
        restIdx[i]++;
        if (restIdx[i] > 19) {
            restIdx[i] = 0;
        }
    }

    void addKey(KeyRequest req) {
        NoteInfo info_;
        info_.key_ = req.key_;
        info_.order_ = next_order_[engine_type_]++;
        info_.transpose_nn_ = req.transpose_nn_;
        info_.key_number_ = keyMap[info_.key_];
        info_.remove_ = false;
        notes[engine_type_].push_back(info_);
    }

    void purgeRemovedNotes(size_t eng) {
        for (size_t i = notes[eng].size(); i-- > 0;) {
            if (notes[eng][i].remove_) {
                if (static_cast<int16_t>(i) < curIdx[eng]) {
                    curIdx[eng]--;
                }
                notes[eng].erase(notes[eng].begin() + i);
            }
        }
        if (notes[eng].empty()) {
            curIdx[eng] = 0;
        }
        else if (curIdx[eng] >= static_cast<int16_t>(notes[eng].size())) {
            curIdx[eng] = static_cast<int16_t>(notes[eng].size()) - 1;
        }
    }

    void stopAllVoices() {
        for (size_t eng = 0; eng < kNumEngines; ++eng) {
            bool stopped[64] = {false};
            for (size_t i = 0; i < notes[eng].size(); ++i) {
                int8_t k = notes[eng][i].key_;
                if (k >= 0 && k < 64 && !stopped[k] && !(eng == 0 && k == 28)) {
                    stopped[k] = true;
                    engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                        0.f, k, 127.f));
                    hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(notes[eng][i].transpose_nn_ + 60), 127, NoteOff);
                }
            }
        }
    }

    void stopEngineVoices(size_t eng) {
        bool stopped[64] = {false};
        for (size_t i = 0; i < notes[eng].size(); ++i) {
            int8_t k = notes[eng][i].key_;
            if (k >= 0 && k < 64 && !stopped[k] && !(eng == 0 && k == 28)) {
                stopped[k] = true;
                engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                    0.f, k, 127.f));
                hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(notes[eng][i].transpose_nn_ + 60), 127, NoteOff);
            }
        }
    }

    void sortByKey() {
        std::sort(notes[engine_type_].begin(), notes[engine_type_].end(), [](const NoteInfo& a, const NoteInfo& b) {
            if (a.key_number_ != b.key_number_) return a.key_number_ < b.key_number_;
            return a.order_ < b.order_;
        });
    }

    
    NoteInfo tempNote[kNumEngines];
    NoteInfo patternSwitchNote[kNumEngines];
    int16_t curIdx[kNumEngines];
    int8_t restIdx[kNumEngines];
    uint32_t next_order_[kNumEngines];
    int8_t prev_played_key_[kNumEngines];
    uint8_t pattern_[kNumEngines], rest_pattern_[kNumEngines];
    BaseEngine **engines_;
    clockManager *clock_manager_;
    Hardware *hw_;
    bool play_[kNumEngines], latch_[kNumEngines];
    bool clock_edge_[kNumEngines];
    uint8_t engine_type_;
    bool sustainMode_[kNumEngines];
    uint32_t sustain_activated_time_[kNumEngines];
    bool latch_key_, play_key_;

    bool deferring_trig_[kNumEngines];
    size_t defer_frames_[kNumEngines];

    size_t note_end_time_;

    uint8_t midi_out_channel_[kNumEngines];
    bool transport_out_;

    uint32_t last_latch_press_, last_play_press_;

    bool just_decoupled_, just_turned_on_;
    bool just_swapped_sequence_[kNumEngines];
    bool skip_next_note_[kNumEngines];
    bool just_changed_pattern_[kNumEngines];
    bool just_set_latch_;

    float randomness_[kNumEngines];
    float out_pitch_[kNumEngines];

    bool left_lights_;
};
