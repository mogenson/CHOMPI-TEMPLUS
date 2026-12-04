#pragma once
#include "clockManager.h"
#include "SampleEngine.h"
#include "SliceEngine.h"
#include "EngineBase.h"
#include "hardware.h"
#include "OptionsManager.h"
#include "temp_led_stuff.h"
#include "NotesInfo.h"
#include "StateSaver.h"

static_assert(kMaxChordNotes == NUM_VOICES, "a step may not exceed the voice count");

constexpr size_t kMaxDeferFrames = 30;
constexpr size_t kNumEngines = 2;
/** Sequencer tracks: 0,1 = primary chromatic/slice, 2,3 = secondary chromatic/slice.
 *  Secondary tracks are routed to engines_[track & 1] and midi_out_channel_[track & 1]. */
constexpr size_t kNumSeqTracks = 4;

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

    void Init(BaseEngine **engines, clockManager *clockManager, Hardware *hw, OptionsManager *options, StateSaver *state_saver) {
        engines_ = engines;
        clock_manager_ = clockManager;
        hw_ = hw;
        state_saver_ = state_saver;

        for (size_t i = 0; i < kNumSeqTracks; ++i) {
            play_[i] = false;
            latch_[i] = false;
            pattern_[i] = SEQUENCE;
            rest_pattern_[i] = NONE;
            just_changed_pattern_[i] = false;
            curIdx[i] = 0;
            restIdx[i] = 0;
            next_order_[i] = 0;
            prev_step_count_[i] = 0;
            sustainMode_[i] = false;
            sustain_activated_time_[i] = 0;
            clock_edge_[i] = false;
            deferring_trig_[i] = false;
            defer_frames_[i] = 0;
            just_swapped_sequence_[i] = false;
            skip_next_note_[i] = false;
            randomness_[i] = 0.f;
            ping_pong_up_[i] = true;
            entry_held_[i] = 0;
            deferred_step_[i].count_ = 0;
            temp_step_[i].count_ = 0;
            pattern_switch_step_[i].count_ = 0;
        }

        left_lights_ = true;

        engine_type_ = 0;
        latch_key_ = false;
        play_key_ = false;
        just_decoupled_ = false;
        just_turned_on_ = false;
        just_set_latch_ = false;
        note_end_time_ = 0;
        last_latch_press_ = 0;
        last_play_press_ = 0;

        midi_out_channel_[0] = options->midi_ch_out_chroma;
        midi_out_channel_[1] = options->midi_ch_out_slice;
        transport_out_ = options->transport_type == 0 || options->transport_type == 1;
    }

    void checkAndPop() { //This is going to send extra STOPs but I think its ok
        for (size_t i = 0; i < kNumSeqTracks; ++i) {
            if (clock_edge_[i]) {
                if ((notes[i].size() > 0 && play_[i]) || just_swapped_sequence_[i]) { // Redundant check
                    if (notes[i].size() > 0 && (curIdx[i] < 0 || curIdx[i] >= static_cast<int16_t>(notes[i].size()))) {
                        curIdx[i] = 0;
                    }
                    if (restPatterns[rest_pattern_[i]][restIdx[i]]) {
                        pushKeyRequest(false, i);
                        eraseMarkedNotes(i);
                        if (notes[i].size() > 0) {
                            getNewIdx(false, i);
                            getNewRestIdx(i);
                            pushKeyRequest(true, i);
                        }
                    }
                    else {
                        pushKeyRequest(false, i);
                        eraseMarkedNotes(i);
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
        // Deferred retrigs are serviced for all tracks (primary and secondary);
        // the user request FIFO consumer below stays primary-only.
        for (size_t i = 0; i < kNumSeqTracks; ++i) {
            if (deferring_trig_[i]) {
                if (notes[i].empty() || deferred_step_[i].count_ == 0) {
                    deferring_trig_[i] = false;
                }
                else {
                    defer_frames_[i]++;
                    if (defer_frames_[i] >= kMaxDeferFrames) {
                        for (uint8_t n = 0; n < deferred_step_[i].count_; ++n) {
                            ChordNote &cn = deferred_step_[i].notes[n];
                            engines_[i & 1]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                                cn.transpose_nn_, cn.key_, 127.f, trackSource(i)));
                            engines_[i & 1]->handleRetrigEnv(false, cn.key_);
                        }
                        deferring_trig_[i] = false;
                    }
                }
            }
        }
        while (!request_fifo.IsEmpty()) {
            KeyRequest req = request_fifo.PopFront();
            if (latch_[engine_type_]) {
                //seq mode
                if (req.type_ == KeyRequest::Type::START) {
                    // enter the note into the open step on press down; the step
                    // stays open until all keys are released (see STOP below)
                    size_t tr = engine_type_;
                    bool is_rest_key = (tr == 0 && req.key_ == 28);
                    if (entry_held_[tr] == 0) {
                        NotesInfo step;
                        step.order_ = next_order_[tr]++;
                        notes[tr].push_back(step);
                    }
                    NotesInfo &open = notes[tr].back();
                    bool open_is_rest = (tr == 0 && open.count_ == 1 && open.notes[0].key_ == 28);
                    bool dup = false;
                    for (uint8_t n = 0; n < open.count_; ++n) {
                        dup |= (open.notes[n].key_ == req.key_);
                    }
                    bool accept = !dup
                        && (is_rest_key ? (open.count_ == 0) : !open_is_rest)
                        && open.count_ < kMaxChordNotes
                        && getKeyCount(req.key_, tr) < chompi::kMaxNotesPerKey;
                    if (accept) {
                        open.notes[open.count_].key_ = req.key_;
                        open.notes[open.count_].remove_ = false;
                        open.notes[open.count_].transpose_nn_ = req.transpose_nn_;
                        open.count_++;
                    }
                    // count every press so release tracking stays symmetric
                    entry_held_[tr]++;
                }
                else if (req.type_ == KeyRequest::Type::STOP) {
                    // release: the open step closes once all keys are released
                    size_t tr = engine_type_;
                    if (entry_held_[tr] > 0) {
                        entry_held_[tr]--;
                        if (entry_held_[tr] == 0) {
                            bool added = !notes[tr].empty() && notes[tr].back().count_ > 0;
                            if (!added && !notes[tr].empty()) {
                                // every tentative note was long-press removed
                                notes[tr].pop_back();
                                clampCurIdx(tr);
                            }
                            if (added && pattern_[tr] != SEQUENCE) {
                                sortByKey();
                            }
                        }
                    }
                }
                else if (req.type_ == KeyRequest::Type::REMOVE_LAST) {
                    size_t tr = engine_type_;
                    // Part 1: discard this press's tentative note from the open step
                    // (the step object itself survives until the gesture closes)
                    if (entry_held_[tr] > 0 && !notes[tr].empty()) {
                        NotesInfo &open = notes[tr].back();
                        for (uint8_t n = 0; n < open.count_; ++n) {
                            if (open.notes[n].key_ == req.key_ && !open.notes[n].remove_) {
                                if (play_[tr] && curIdx[tr] == static_cast<int16_t>(notes[tr].size() - 1)) {
                                    open.notes[n].remove_ = true;
                                }
                                else {
                                    for (uint8_t j = n + 1; j < open.count_; ++j) {
                                        open.notes[j - 1] = open.notes[j];
                                    }
                                    open.count_--;
                                }
                                break;
                            }
                        }
                    }
                    // Part 2: remove the most recent matching note outside the open step
                    int targetStep = -1;
                    uint8_t targetNote = 0;
                    uint32_t maxOrder = 0;
                    size_t limit = notes[tr].size();
                    if (entry_held_[tr] > 0 && limit > 0) {
                        limit--; // exclude the open step
                    }
                    for (size_t s = 0; s < limit; ++s) {
                        NotesInfo &step = notes[tr][s];
                        for (uint8_t n = 0; n < step.count_; ++n) {
                            if (step.notes[n].key_ == req.key_ && !step.notes[n].remove_) {
                                if (targetStep == -1 || step.order_ >= maxOrder) {
                                    targetStep = static_cast<int>(s);
                                    targetNote = n;
                                    maxOrder = step.order_;
                                }
                            }
                        }
                    }
                    if (targetStep != -1) {
                        if (play_[tr] && targetStep == static_cast<int>(curIdx[tr])) {
                            notes[tr][targetStep].notes[targetNote].remove_ = true;
                        }
                        else {
                            eraseNoteFromStep(tr, static_cast<size_t>(targetStep), targetNote);
                        }
                        if (sustainMode_[tr] && getKeyCount(req.key_, tr) == 0) {
                            engines_[tr]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                                req.transpose_nn_, req.key_, 127.f));
                            hw_->queueMidiNote(midi_out_channel_[tr], static_cast<int>(req.transpose_nn_ + 60), 127, NoteOff);
                        }
                    }
                    else if (sustainMode_[tr]) {
                        engines_[tr]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                            req.transpose_nn_, req.key_, 127.f));
                        hw_->queueMidiNote(midi_out_channel_[tr], static_cast<int>(req.transpose_nn_ + 60), 127, NoteOff);
                    }
                }
            }
            else {
                //arp mode: each held key is its own single-note step
                if (req.type_ == KeyRequest::Type::START) {
                    pushSingletonStep(engine_type_, req.key_, req.transpose_nn_);
                    if (pattern_[engine_type_] != SEQUENCE) {
                        sortByKey();
                    }
                }
                else if (req.type_ == KeyRequest::Type::STOP) {
                    for (size_t s = 0; s < notes[engine_type_].size(); ++s) {
                        if (notes[engine_type_][s].count_ == 1
                            && notes[engine_type_][s].notes[0].key_ == req.key_) {
                            if (static_cast<int16_t>(s) == curIdx[engine_type_]) {
                                notes[engine_type_][s].notes[0].remove_ = true;
                            }
                            else {
                                eraseNoteFromStep(engine_type_, s, 0);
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
            if (notes[i].empty() || curIdx[i] < 0 || curIdx[i] >= static_cast<int16_t>(notes[i].size())) {
                return;
            }
            NotesInfo &step = notes[i][curIdx[i]];
            if (skip_next_note_[i]) {
                skip_next_note_[i] = false;
                prev_step_count_[i] = 0;
                return;
            }
            // defer the START when the step repeats itself, so the retrigger stays audible
            bool has_notes = false;
            for (uint8_t n = 0; n < step.count_; ++n) {
                if (!(!(i & 1) && step.notes[n].key_ == 28)) {
                    has_notes = true;
                }
            }
            bool defer = has_notes && (notes[i].size() == 1 || sharesKeyWithPrev(i, step));
            if (defer) {
                deferred_step_[i] = step;
                for (uint8_t n = 0; n < deferred_step_[i].count_; ++n) {
                    ChordNote &cn = deferred_step_[i].notes[n];
                    if (i & 1) {
                        cn.transpose_nn_ = 0.f;
                    }
                    if (static_cast<float>(rand()) / static_cast<float>(RAND_MAX) < randomness_[i]) {
                        cn.transpose_nn_ += (rand() % 2 == 0) ? 12.f : -12.f;
                    }
                    if (!(!(i & 1) && cn.key_ == 28)) {
                        engines_[i & 1]->handleRetrigEnv(true, cn.key_);
                    }
                }
                deferring_trig_[i] = true;
                defer_frames_[i] = 0;
            }
            else {
                for (uint8_t n = 0; n < step.count_; ++n) {
                    ChordNote &cn = step.notes[n];
                    if (!(i & 1) && cn.key_ == 28) {
                        continue; // rest
                    }
                    float nn = (i & 1) ? 0.f : cn.transpose_nn_;
                    if (static_cast<float>(rand()) / static_cast<float>(RAND_MAX) < randomness_[i]) {
                        nn += (rand() % 2 == 0) ? 12.f : -12.f;
                    }
                    engines_[i & 1]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                        nn, cn.key_, 127.f, trackSource(i)));
                }
            }
            for (uint8_t n = 0; n < step.count_; ++n) {
                if (!(!(i & 1) && step.notes[n].key_ == 28)) {
                    hw_->queueMidiNote(midi_out_channel_[i & 1], static_cast<int>(step.notes[n].transpose_nn_ + 60), 127, NoteOn);
                }
            }
            prev_step_count_[i] = 0;
            if (i == engine_type_) {
                size_t interval = (clock_manager_->getInterval() / 1000) * clock_manager_->getDiv(engine_type_);
                size_t now = System::GetNow();
                note_end_time_ = now + interval - 50;
            }
        }
        else {
            if (just_swapped_sequence_[i]) {
                stopStepNotes(i, temp_step_[i]);
                recordPrevStep(i, temp_step_[i]);
                just_swapped_sequence_[i] = false;
                if (!play_[i]) {
                    skip_next_note_[i] = true;
                }
            }
            else if (just_changed_pattern_[i]) {
                stopStepNotes(i, pattern_switch_step_[i]);
                recordPrevStep(i, pattern_switch_step_[i]);
                just_changed_pattern_[i] = false;
            }
            else {
                if (notes[i].empty() || curIdx[i] < 0 || curIdx[i] >= static_cast<int16_t>(notes[i].size())) {
                    return;
                }
                stopStepNotes(i, notes[i][curIdx[i]]);
                recordPrevStep(i, notes[i][curIdx[i]]);
            }
        }
    }

    void Prepare() {
        ProcessKeyRequests();
        if (play_[0] || play_[1] || play_[2] || play_[3]
            || just_swapped_sequence_[0] || just_swapped_sequence_[1]) {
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
                stopPrimaryVoices();
                purgeRemovedNotes(0);
                purgeRemovedNotes(1);
                // transport stop exits dual-state playback
                stopSecondary();
                if (state_saver_) {
                    state_saver_->clearDualState();
                }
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
                prev_step_count_[0] = prev_step_count_[1] = 0;
                clock_edge_[0] = clock_edge_[1] = false;
                clock_manager_->setNow(0);
                clock_manager_->setNow(1);
                clock_manager_->setNow(clockManager::kMasterClockSlot);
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
            prev_step_count_[0] = prev_step_count_[1] = 0;
            clock_edge_[0] = clock_edge_[1] = false;
            for (size_t i = 0; i < kNumEngines; ++i) {
                if (notes[i].size()) {
                    pushKeyRequest(true, i);
                }
            }
        }
        else {
            play_[0] = play_[1] = false;
            stopPrimaryVoices();
            purgeRemovedNotes(0);
            purgeRemovedNotes(1);
            // MIDI transport stop exits dual-state playback
            stopSecondary();
            if (state_saver_) {
                state_saver_->clearDualState();
            }
        }
    }

    /** Load a saved state's sequencer settings into secondary track (eng + 2)
     *  and start playback, honoring the saved play / latch (sustain) flags. */
    void startSecondaryTrack(size_t eng, SavedState *st) {
        if (eng >= kNumEngines || st == nullptr) {
            return;
        }
        size_t track = eng + kNumEngines;

        setSequence(track, &st->sequence);
        purgeRemovedNotes(track);
        curIdx[track] = 0;
        restIdx[track] = 0;
        pattern_[track] = st->pattern;
        rest_pattern_[track] = st->rest_pattern;
        randomness_[track] = st->arp_randomness;
        latch_[track] = (st->latch_state >> 1) & 1u;
        sustainMode_[track] = st->latch_state & 1u;
        play_[track] = st->play && !sustainMode_[track];
        prev_step_count_[track] = 0;
        clock_edge_[track] = false;
        deferring_trig_[track] = false;
        defer_frames_[track] = 0;
        just_swapped_sequence_[track] = false;
        just_changed_pattern_[track] = false;
        skip_next_note_[track] = false;
        ping_pong_up_[track] = true;

        clock_manager_->setDivImmediate(track, st->clock_div);

        if (sustainMode_[track]) {
            // start all unique sequence keys as sustained notes
            bool started[64] = {false};
            for (const auto &step : notes[track]) {
                for (uint8_t n = 0; n < step.count_; ++n) {
                    int8_t k = step.notes[n].key_;
                    if (k >= 0 && k < 64 && !started[k] && !(eng == 0 && k == 28)) {
                        started[k] = true;
                        float nn = (eng == 0) ? step.notes[n].transpose_nn_ : 0.f;
                        engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                            nn, k, 127.f, KeyRequest::Source::SECONDARY_SEQUENCER));
                        hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(step.notes[n].transpose_nn_ + 60), 127, NoteOn);
                    }
                }
            }
        }
        else if (play_[track] && !notes[track].empty()) {
            getNewIdx(true, track);
            pushKeyRequest(true, track);
        }
    }

    /** Stop both secondary tracks: halt sounding voices/MIDI notes and clear state. */
    void stopSecondary() {
        for (size_t track = kNumEngines; track < kNumSeqTracks; ++track) {
            if (sustainMode_[track]) {
                stopEngineVoices(track);
            }
            else {
                stopVoice(track);
            }
            play_[track] = false;
            latch_[track] = false;
            sustainMode_[track] = false;
            notes[track].clear();
            curIdx[track] = 0;
            next_order_[track] = 0;
            prev_step_count_[track] = 0;
            clock_edge_[track] = false;
            deferring_trig_[track] = false;
            defer_frames_[track] = 0;
            just_swapped_sequence_[track] = false;
            just_changed_pattern_[track] = false;
            skip_next_note_[track] = false;
        }
    }

    void setEngine(bool g) {
        engine_type_ = g ? 0 : 1;
        // force-close any open entry step (engine switch mid-gesture)
        for (size_t tr = 0; tr < kNumEngines; ++tr) {
            resetEntryTracking(tr);
        }
    }

    bool checkNotePlaying(float req_nn_) {
        if (play_[engine_type_] && !notes[engine_type_].empty() &&
            curIdx[engine_type_] >= 0 && curIdx[engine_type_] < static_cast<int16_t>(notes[engine_type_].size())) {
            const NotesInfo &step = notes[engine_type_][curIdx[engine_type_]];
            for (uint8_t n = 0; n < step.count_; ++n) {
                if (step.notes[n].transpose_nn_ == req_nn_) {
                    return true;
                }
            }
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
                    prev_step_count_[engine_type_] = 0;
                    resetEntryTracking(engine_type_);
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
            for (const auto &step : notes[eng]) {
                for (uint8_t n = 0; n < step.count_; ++n) {
                    int8_t k = step.notes[n].key_;
                    if (k >= 0 && k < 64 && !started[k] && !(eng == 0 && k == 28)) {
                        started[k] = true;
                        float nn = eng == 0 ? step.notes[n].transpose_nn_ : 0.f;
                        engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START, nn, k, 127.f));
                        hw_->queueMidiNote(midi_out_channel_[eng], static_cast<size_t>(step.notes[n].transpose_nn_ + 60), 127, NoteOn);
                    }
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

            // sustain capture closes any open entry step
            resetEntryTracking(engine_type_);

            // First start all sequence keys (deduplicated per key)
            bool started[64] = {false};
            for (const auto &step : notes[engine_type_]) {
                for (uint8_t n = 0; n < step.count_; ++n) {
                    int8_t k = step.notes[n].key_;
                    if (k >= 0 && k < 64 && !started[k] && !(engine_type_ == 0 && k == 28)) {
                        started[k] = true;
                        engines_[engine_type_]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::START,
                                    step.notes[n].transpose_nn_, k, 127.f));
                    }
                }
            }

            // Then get all active non-sequence keys into sequence as single-note steps
            uint16_t activeKeys[NUM_VOICES] = {255, 255, 255, 255, 255, 255, 255, 255};
            float transpose_nns_[NUM_VOICES] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
            engines_[engine_type_]->getActiveKeys(activeKeys, transpose_nns_);
            for (size_t i = 0; i < NUM_VOICES; ++i) {
                if (activeKeys[i] != 255 && !isKeyInSeq(activeKeys[i], engine_type_)) {
                    pushSingletonStep(engine_type_, activeKeys[i], transpose_nns_[i]);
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
        bool was_playing = play_[0] || play_[1] || sustainMode_[0] || sustainMode_[1];
        for (size_t e = 0; e < kNumEngines; ++e) {
            play_[e] = false;
            if (sustainMode_[e]) {
                stopEngineVoices(e);
                sustainMode_[e] = false;
            }
            else {
                stopVoice(e);
            }
            purgeRemovedNotes(e);
            resetEntryTracking(e);
            clock_edge_[e] = false;
            deferring_trig_[e] = false;
            just_swapped_sequence_[e] = false;
            just_changed_pattern_[e] = false;
            skip_next_note_[e] = false;
        }
        if (was_playing && clock_manager_->getClockMode() == FREE && transport_out_) {
            size_t ch_eng = (eng < kNumEngines) ? eng : engine_type_;
            hw_->queueMidiTransport(midi_out_channel_[ch_eng], false);
        }
    }

    void stopVoice(size_t track) {
        if (!notes[track].empty() && curIdx[track] >= 0 && curIdx[track] < static_cast<int16_t>(notes[track].size())) {
            stopStepNotes(track, notes[track][curIdx[track]]);
        }
        prev_step_count_[track] = 0;
    }

    void stopPrimaryVoices() {
        for (size_t i = 0; i < kNumEngines; ++i) {
            stopVoice(i);
        }
    }

    bool isCurStepPendingRemoval(size_t key, size_t eng) const {
        if (!(play_[eng] && !notes[eng].empty() &&
              curIdx[eng] >= 0 && curIdx[eng] < static_cast<int16_t>(notes[eng].size()))) {
            return false;
        }
        const NotesInfo &step = notes[eng][curIdx[eng]];
        for (uint8_t n = 0; n < step.count_; ++n) {
            if (step.notes[n].key_ == static_cast<int8_t>(key) && step.notes[n].remove_) {
                return true;
            }
        }
        return false;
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
                 isRestStep(0, curIdx[0]) && key == 28) {
            led_on = true;
        }
        if (play_[engine_type_] && !notes[engine_type_].empty()) {
            const NotesInfo &next = notes[engine_type_][peekNextNote()];
            size_t now = System::GetNow();
            for (uint8_t n = 0; n < next.count_; ++n) {
                if (next.notes[n].key_ == static_cast<int8_t>(key) && now > note_end_time_) {
                    led_on = false;
                }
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
                captureCurrentStep(engine_type_, pattern_switch_step_[engine_type_]);
            }
            sortByKey();
        }
        else if (old_pattern_ == ARP_RANDOM) {
            if (!just_changed_pattern_[engine_type_]) {
                just_changed_pattern_[engine_type_] = true;
                captureCurrentStep(engine_type_, pattern_switch_step_[engine_type_]);
            }
            sortSteps(notes[engine_type_], [](const NotesInfo& a, const NotesInfo& b) {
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
        for (const auto &step : notes[eng]) {
            for (uint8_t n = 0; n < step.count_; ++n) {
                if (step.notes[n].key_ == static_cast<int8_t>(key) && !step.notes[n].remove_) {
                    ++count;
                }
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
        if (notes[1].empty() || curIdx[1] < 0 || curIdx[1] >= static_cast<int16_t>(notes[1].size())) {
            return false;
        }
        const NotesInfo &step = notes[1][curIdx[1]];
        for (uint8_t n = 0; n < step.count_; ++n) {
            if (step.notes[n].key_ == static_cast<int8_t>(key)) {
                return true;
            }
        }
        return false;
    }

    void setClockEdge(size_t eng) {
        clock_edge_[eng] = true;
    }

    void setSequence(size_t eng, std::vector<NotesInfo> *seq) {
        notes[eng] = *seq;
        uint32_t max_order = 0;
        for (const auto& s : notes[eng]) {
            if (s.order_ >= max_order) {
                max_order = s.order_ + 1;
            }
        }
        next_order_[eng] = max_order;
        if (notes[eng].empty() || curIdx[eng] >= static_cast<int16_t>(notes[eng].size())) {
            curIdx[eng] = 0;
        }
        prev_step_count_[eng] = 0;
        resetEntryTracking(eng);
    }

    std::vector<NotesInfo> *getSequence(size_t eng) {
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
                    captureCurrentStep(i, temp_step_[i]);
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
    std::vector<NotesInfo> notes[kNumSeqTracks];

    private:

    /** Primary tracks keep the historical default USER source; only secondary
     *  tracks tag their requests so the engines can isolate voice ownership. */
    static KeyRequest::Source trackSource(size_t track) {
        return track >= kNumEngines ? KeyRequest::Source::SECONDARY_SEQUENCER
                                    : KeyRequest::Source::USER;
    }

    bool isRestStep(size_t track, size_t step) const {
        return !(track & 1) && notes[track][step].count_ == 1
            && notes[track][step].notes[0].key_ == 28;
    }

    void clampCurIdx(size_t track) {
        if (notes[track].empty()) {
            curIdx[track] = 0;
        }
        else if (curIdx[track] < 0 || curIdx[track] >= static_cast<int16_t>(notes[track].size())) {
            curIdx[track] = static_cast<int16_t>(notes[track].size()) - 1;
        }
    }

    void resetEntryTracking(size_t track) {
        if (entry_held_[track] > 0 && !notes[track].empty() && notes[track].back().count_ == 0) {
            notes[track].pop_back();
            clampCurIdx(track);
        }
        entry_held_[track] = 0;
    }

    void pushSingletonStep(size_t track, int8_t key, float transpose_nn) {
        NotesInfo step;
        step.order_ = next_order_[track]++;
        step.count_ = 1;
        step.notes[0].key_ = key;
        step.notes[0].remove_ = false;
        step.notes[0].transpose_nn_ = transpose_nn;
        notes[track].push_back(step);
    }

    /** Erase note n from a step, erasing the step itself if it empties. */
    void eraseNoteFromStep(size_t track, size_t step, uint8_t n) {
        NotesInfo &s = notes[track][step];
        for (uint8_t j = n + 1; j < s.count_; ++j) {
            s.notes[j - 1] = s.notes[j];
        }
        s.count_--;
        if (s.count_ == 0) {
            if (static_cast<int16_t>(step) < curIdx[track]) {
                curIdx[track]--;
            }
            notes[track].erase(notes[track].begin() + step);
            clampCurIdx(track);
        }
    }

    /** Erase remove_-marked notes in the current step (marks only ever exist there). */
    void eraseMarkedNotes(size_t i) {
        if (notes[i].empty() || curIdx[i] < 0 || curIdx[i] >= static_cast<int16_t>(notes[i].size())) {
            return;
        }
        NotesInfo &step = notes[i][curIdx[i]];
        bool any = false;
        for (uint8_t n = 0; n < step.count_; ++n) {
            any |= step.notes[n].remove_;
        }
        if (!any) {
            return;
        }
        uint8_t w = 0;
        for (uint8_t n = 0; n < step.count_; ++n) {
            if (!step.notes[n].remove_) {
                step.notes[w++] = step.notes[n];
            }
        }
        step.count_ = w;
        if (w == 0) {
            notes[i].erase(notes[i].begin() + curIdx[i]);
            clampCurIdx(i);
        }
    }

    void stopStepNotes(size_t track, const NotesInfo &step) {
        size_t eng = track & 1;
        for (uint8_t n = 0; n < step.count_; ++n) {
            int8_t k = step.notes[n].key_;
            if (!(eng == 0 && k == 28)) {
                engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                    0.f, k, 127.f, trackSource(track)));
                hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(step.notes[n].transpose_nn_ + 60), 127, NoteOff);
            }
        }
    }

    void recordPrevStep(size_t track, const NotesInfo &step) {
        prev_step_count_[track] = 0;
        for (uint8_t n = 0; n < step.count_; ++n) {
            int8_t k = step.notes[n].key_;
            if (!(!(track & 1) && k == 28) && prev_step_count_[track] < kMaxChordNotes) {
                prev_step_keys_[track][prev_step_count_[track]++] = k;
            }
        }
    }

    bool sharesKeyWithPrev(size_t track, const NotesInfo &step) const {
        for (uint8_t n = 0; n < step.count_; ++n) {
            if (!(track & 1) && step.notes[n].key_ == 28) {
                continue;
            }
            for (uint8_t p = 0; p < prev_step_count_[track]; ++p) {
                if (step.notes[n].key_ == prev_step_keys_[track][p]) {
                    return true;
                }
            }
        }
        return false;
    }

    void captureCurrentStep(size_t track, NotesInfo &out) {
        if (notes[track].empty() || curIdx[track] < 0 || curIdx[track] >= static_cast<int16_t>(notes[track].size())) {
            out.count_ = 0;
            return;
        }
        out = notes[track][curIdx[track]];
    }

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
                        if (ping_pong_up_[i]) {
                            curIdx[i]++;
                            if (curIdx[i] > static_cast<int>(notes[i].size()) - 1) {
                                curIdx[i]--;
                                ping_pong_up_[i] = false;
                            }
                        }
                        else {
                            curIdx[i]--;
                            if (curIdx[i] < 0) {
                                curIdx[i]++;
                                ping_pong_up_[i] = true;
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
        if (notes[engine_type_].empty()) {
            return 0;
        }
        if (curIdx[engine_type_] < 0 || curIdx[engine_type_] >= static_cast<int16_t>(notes[engine_type_].size())) {
            curIdx[engine_type_] = 0;
        }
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

    void purgeRemovedNotes(size_t eng) {
        for (size_t s = notes[eng].size(); s-- > 0;) {
            NotesInfo &step = notes[eng][s];
            uint8_t w = 0;
            for (uint8_t n = 0; n < step.count_; ++n) {
                if (!step.notes[n].remove_) {
                    step.notes[w++] = step.notes[n];
                }
            }
            step.count_ = w;
            if (w == 0) {
                if (static_cast<int16_t>(s) < curIdx[eng]) {
                    curIdx[eng]--;
                }
                notes[eng].erase(notes[eng].begin() + s);
            }
        }
        clampCurIdx(eng);
    }

    void stopAllVoices() {
        for (size_t eng = 0; eng < kNumEngines; ++eng) {
            bool stopped[64] = {false};
            for (const auto &step : notes[eng]) {
                for (uint8_t n = 0; n < step.count_; ++n) {
                    int8_t k = step.notes[n].key_;
                    if (k >= 0 && k < 64 && !stopped[k] && !(eng == 0 && k == 28)) {
                        stopped[k] = true;
                        engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                            0.f, k, 127.f));
                        hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(step.notes[n].transpose_nn_ + 60), 127, NoteOff);
                    }
                }
            }
        }
    }

    void stopEngineVoices(size_t track) {
        size_t eng = track & 1;
        bool stopped[64] = {false};
        for (const auto &step : notes[track]) {
            for (uint8_t n = 0; n < step.count_; ++n) {
                int8_t k = step.notes[n].key_;
                if (k >= 0 && k < 64 && !stopped[k] && !(eng == 0 && k == 28)) {
                    stopped[k] = true;
                    engines_[eng]->request_fifo.PushBack(KeyRequest(KeyRequest::Type::STOP,
                        0.f, k, 127.f, trackSource(track)));
                    hw_->queueMidiNote(midi_out_channel_[eng], static_cast<int>(step.notes[n].transpose_nn_ + 60), 127, NoteOff);
                }
            }
        }
    }

    /** Sequences are short, so a tiny insertion sort beats std::sort here —
     *  an introsort instantiation over 72-byte steps costs several KB of flash. */
    template <typename Less>
    void sortSteps(std::vector<NotesInfo> &v, Less less) {
        for (size_t i = 1; i < v.size(); ++i) {
            NotesInfo tmp = v[i];
            size_t j = i;
            while (j > 0 && less(tmp, v[j - 1])) {
                v[j] = v[j - 1];
                j--;
            }
            v[j] = tmp;
        }
    }

    void sortByKey() {
        sortSteps(notes[engine_type_], [](const NotesInfo& a, const NotesInfo& b) {
            auto minKey = [](const NotesInfo& s) {
                size_t m = 99;
                for (uint8_t n = 0; n < s.count_; ++n) {
                    size_t kn = (s.notes[n].key_ >= 0 && s.notes[n].key_ < 32)
                        ? keyMap[s.notes[n].key_] : 99;
                    if (kn < m) {
                        m = kn;
                    }
                }
                return m;
            };
            size_t ka = minKey(a);
            size_t kb = minKey(b);
            if (ka != kb) return ka < kb;
            return a.order_ < b.order_;
        });
    }


    NotesInfo temp_step_[kNumSeqTracks];
    NotesInfo pattern_switch_step_[kNumSeqTracks];
    NotesInfo deferred_step_[kNumSeqTracks];
    int16_t curIdx[kNumSeqTracks];
    int8_t restIdx[kNumSeqTracks];
    uint32_t next_order_[kNumSeqTracks];
    int8_t prev_step_keys_[kNumSeqTracks][kMaxChordNotes];
    uint8_t prev_step_count_[kNumSeqTracks];
    uint8_t entry_held_[kNumSeqTracks];
    uint8_t pattern_[kNumSeqTracks], rest_pattern_[kNumSeqTracks];
    BaseEngine **engines_;
    clockManager *clock_manager_;
    Hardware *hw_;
    StateSaver *state_saver_;
    bool play_[kNumSeqTracks], latch_[kNumSeqTracks];
    bool clock_edge_[kNumSeqTracks];
    uint8_t engine_type_;
    bool sustainMode_[kNumSeqTracks];
    uint32_t sustain_activated_time_[kNumSeqTracks];
    bool latch_key_, play_key_;

    bool deferring_trig_[kNumSeqTracks];
    size_t defer_frames_[kNumSeqTracks];
    bool ping_pong_up_[kNumSeqTracks];

    size_t note_end_time_;

    uint8_t midi_out_channel_[kNumEngines];
    bool transport_out_;

    uint32_t last_latch_press_, last_play_press_;

    bool just_decoupled_, just_turned_on_;
    bool just_swapped_sequence_[kNumSeqTracks];
    bool skip_next_note_[kNumSeqTracks];
    bool just_changed_pattern_[kNumSeqTracks];
    bool just_set_latch_;

    float randomness_[kNumSeqTracks];

    bool left_lights_;
};
