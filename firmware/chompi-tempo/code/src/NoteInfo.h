#pragma once
#include <cstdint>

struct NoteInfo {
    int8_t key_;
    float transpose_nn_;
    uint32_t order_;
    uint32_t timestamp_;
    int8_t key_number_;
    bool remove_;
};
