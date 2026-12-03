#pragma once
#include <cstdint>
#include <cstddef>

/** Max notes per sequencer step — must match the per-engine voice limit
 *  (NUM_VOICES in EngineBase.h; static-asserted in ArpeggiatorSequencer.h). */
constexpr size_t kMaxChordNotes = 8;

struct ChordNote {
    int8_t key_ = 0;
    bool remove_ = false;
    float transpose_nn_ = 0.f;
};

/** One sequencer step: 1..kMaxChordNotes notes that sound together.
 *  A chromatic rest is a single note with key_ == 28 (never mixed with notes). */
struct NotesInfo {
    ChordNote notes[kMaxChordNotes];
    uint32_t order_ = 0;  // step entry order (removal recency, sort restore)
    uint8_t count_ = 0;
};
