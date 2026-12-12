#pragma once
#include "daisy.h"
#include "daisysp.h"
#include "FileStreamingManager.h"
#include "SampleInfo.h"

#define MAX_SLOTS 14

class sampleManager {
    public:
    static constexpr size_t kMaxBanks = 5;

    sampleManager() {}
    ~sampleManager() {}

    void Init(void *start_addr, FileStreamingManager *fm, float sr) {

        sdram_start_addr_ = static_cast<uint8_t*>(start_addr) + 7680000; // Skip first ~4MB (960,000 floats) We need to skip over where delay is

        sdram_buff_ptr_ = sdram_start_addr_;
        sdram_buff_end_ = static_cast<uint8_t*>(sdram_buff_ptr_) + 1920000; // 10 seconds of stereo 2 byte int16 samples

        sdram_write_ptr_ = sdram_buff_end_; //Preset samples go at the end of buffer

        active_bank_[0] = 0;
        active_bank_[1] = 0;
        bank_loading_[0] = false;
        bank_loading_[1] = false;

        for (size_t eng = 0; eng < 2; ++eng) {
            for (size_t bank = 0; bank < kMaxBanks; ++bank) {
                for (size_t i = 0; i < MAX_SLOTS; ++i) {
                    loadedSamples[eng][bank][i].start = nullptr;
                    loadedSamples[eng][bank][i].numSamples = 0;
                    loadedSamples[eng][bank][i].name.clear();
                    loadedSamples[eng][bank][i].fullPath.clear();
                    loadedSamples[eng][bank][i].sampleRate = 0;
                    loadedSamples[eng][bank][i].status = SampleStatus::EMPTY;
                }
            }
        }

        bufferSample.start = nullptr;
        bufferSample.numSamples = 0;
        bufferSample.name.clear();
        bufferSample.fullPath.clear();
        bufferSample.sampleRate = 0;
        bufferSample.status = SampleStatus::EMPTY;

        file_manager_ = fm;
        file_manager_->Init(sr);

        loadFileInfo();
        bufferFilled = false;
        overdub_recording_ = false;
        overdub_end_ptr_ = nullptr;
    }

    static char bankChar(size_t bank) {
        return static_cast<char>('a' + (bank < kMaxBanks ? bank : 0));
    }

    void* slotAddr(size_t engine, size_t slot_idx) const {
        size_t global_slot = engine * MAX_SLOTS + slot_idx;
        return static_cast<uint8_t*>(sdram_buff_end_) + global_slot * 1920000;
    }

    void loadFileInfo() {
        DIR dir;
        FILINFO fno;
        FRESULT res;

        res = f_opendir(&dir, "Chromatic");
        if (res == FR_OK) {
            while (true) {
                res = f_readdir(&dir, &fno);
                if (res != FR_OK || fno.fname[0] == 0) {
                    break;
                }
                if (strstr(fno.fname, "chroma_") == fno.fname && strstr(fno.fname, ".wav") && fno.fname[0] != '.') {
                    char bc = fno.fname[strlen("chroma_")];
                    if (bc >= 'a' && bc <= 'e') {
                        size_t bank = static_cast<size_t>(bc - 'a');
                        const char* numberPart = fno.fname + strlen("chroma_") + 1;
                        int slotNum = atoi(numberPart);
                        if (slotNum >= 1 && slotNum <= MAX_SLOTS) {
                            loadedSamples[0][bank][slotNum - 1].name = fno.fname;
                            loadedSamples[0][bank][slotNum - 1].fullPath = "Chromatic/" + loadedSamples[0][bank][slotNum - 1].name;
                            loadedSamples[0][bank][slotNum - 1].status = (bank == 0) ? SampleStatus::LOADING : SampleStatus::UNLOADED;
                        }
                    }
                }
            }
            f_closedir(&dir);
        }

        res = f_opendir(&dir, "Slice");
        if (res == FR_OK) {
            while (true) {
                res = f_readdir(&dir, &fno);
                if (res != FR_OK || fno.fname[0] == 0) {
                    break;
                }
                if (strstr(fno.fname, "slice_") == fno.fname && strstr(fno.fname, ".wav") && fno.fname[0] != '.') {
                    char bc = fno.fname[strlen("slice_")];
                    if (bc >= 'a' && bc <= 'e') {
                        size_t bank = static_cast<size_t>(bc - 'a');
                        const char* numberPart = fno.fname + strlen("slice_") + 1;
                        int slotNum = atoi(numberPart);
                        if (slotNum >= 1 && slotNum <= MAX_SLOTS) {
                            loadedSamples[1][bank][slotNum - 1].name = fno.fname;
                            loadedSamples[1][bank][slotNum - 1].fullPath = "Slice/" + loadedSamples[1][bank][slotNum - 1].name;
                            loadedSamples[1][bank][slotNum - 1].status = (bank == 0) ? SampleStatus::LOADING : SampleStatus::UNLOADED;
                        }
                    }
                }
            }
            f_closedir(&dir);
        }

        res = f_opendir(&dir, "Buffer");
        if (res == FR_OK) {
            while (true) {
                res = f_readdir(&dir, &fno);
                if (res != FR_OK || fno.fname[0] == 0) {
                    break;
                }
                if (strcmp(fno.fname, "buffer.wav") == 0) {
                    bufferSample.name = fno.fname;
                    bufferSample.fullPath = "Buffer/" + bufferSample.name;
                    bufferSample.status = SampleStatus::LOADING;
                }
            }
            f_closedir(&dir);
        }
    }

    void queueBankLoad(size_t engine, size_t bank) {
        for (size_t i = 0; i < MAX_SLOTS; ++i) {
            SampleInfo& info = loadedSamples[engine][bank][i];
            if (!info.name.empty()) {
                info.status = SampleStatus::LOADING;
                info.numSamples = 0;
                info.start = slotAddr(engine, i);

                FileRequest openReq(FileRequest::Type::OPEN, &testFile, info.fullPath.c_str(), 0, nullptr, nullptr, nullptr);
                file_manager_->request_fifo.PushBack(openReq);

                FileRequest parseReq(FileRequest::Type::PARSE_HEADER, &testFile, nullptr, 0, nullptr, nullptr, &info);
                file_manager_->request_fifo.PushBack(parseReq);

                FileRequest readReq(FileRequest::Type::MASS_READ_INT16, &testFile, nullptr, 0, nullptr, info.start, &info);
                file_manager_->request_fifo.PushBack(readReq);

                FileRequest closeReq(FileRequest::Type::CLOSE, &testFile, nullptr, 0, nullptr, nullptr, nullptr);
                file_manager_->request_fifo.PushBack(closeReq);
            }
            else {
                info.status = SampleStatus::EMPTY;
                info.numSamples = 0;
                info.start = nullptr;
            }
        }
    }

    void selectRandomBanks() {
        for (size_t eng = 0; eng < 2; ++eng) {
            uint8_t valid_banks[kMaxBanks];
            size_t count = 0;
            for (size_t bank = 0; bank < kMaxBanks; ++bank) {
                for (size_t s = 0; s < MAX_SLOTS; ++s) {
                    if (!loadedSamples[eng][bank][s].name.empty()) {
                        valid_banks[count++] = static_cast<uint8_t>(bank);
                        break;
                    }
                }
            }
            uint8_t chosen = count > 0 ? valid_banks[daisy::Random::GetValue() % count] : 0;
            active_bank_[eng] = chosen;
            for (size_t bank = 0; bank < kMaxBanks; ++bank) {
                for (size_t s = 0; s < MAX_SLOTS; ++s) {
                    if (!loadedSamples[eng][bank][s].name.empty()) {
                        loadedSamples[eng][bank][s].status = (bank == chosen) ? SampleStatus::LOADING : SampleStatus::UNLOADED;
                    }
                }
            }
        }
    }

    size_t getRandomValidSlot(size_t engine) const {
        if (engine >= 2) {
            return 14;
        }
        size_t valid_slots[MAX_SLOTS];
        size_t count = 0;
        uint8_t bank = active_bank_[engine];
        for (size_t s = 1; s <= MAX_SLOTS; ++s) {
            if (isValidSampleInBank(s, engine, bank)) {
                valid_slots[count++] = s - 1;
            }
        }
        if (count == 0) {
            return 14;
        }
        return valid_slots[daisy::Random::GetValue() % count];
    }

    void loadFileData() {
        selectRandomBanks();
        queueBankLoad(0, active_bank_[0]);
        queueBankLoad(1, active_bank_[1]);

        if (!bufferSample.name.empty()) {
            FileRequest openReq(FileRequest::Type::OPEN, &testFile, bufferSample.fullPath.c_str(), 0, nullptr, nullptr, nullptr);
            file_manager_->request_fifo.PushBack(openReq);

            FileRequest parseReq(FileRequest::Type::PARSE_HEADER, &testFile, nullptr, 0, nullptr, nullptr, &bufferSample);
            file_manager_->request_fifo.PushBack(parseReq);

            FileRequest readReq(FileRequest::Type::MASS_READ_INT16, &testFile, nullptr, 0, nullptr, sdram_buff_ptr_, &bufferSample);
            file_manager_->request_fifo.PushBack(readReq);

            FileRequest closeReq(FileRequest::Type::CLOSE, &testFile, nullptr, 0, nullptr, nullptr, nullptr);
            file_manager_->request_fifo.PushBack(closeReq);

            bufferFilled = true;
            bufferSample.start = sdram_buff_ptr_;
        }
    }

    void switchBank(size_t engine, uint8_t bank) {
        if (engine >= 2 || bank >= kMaxBanks || bank_loading_[0] || bank_loading_[1]) {
            return;
        }
        uint8_t old_bank = active_bank_[engine];
        if (old_bank != bank) {
            for (size_t i = 0; i < MAX_SLOTS; ++i) {
                SampleInfo& info = loadedSamples[engine][old_bank][i];
                if (info.status == SampleStatus::LOADED || info.status == SampleStatus::LOADING) {
                    info.status = SampleStatus::UNLOADED;
                    info.start = nullptr;
                }
            }
        }
        active_bank_[engine] = bank;
        bank_loading_[engine] = true;
        queueBankLoad(engine, bank);
    }

    uint8_t getActiveBank(size_t engine) const {
        return engine < 2 ? active_bank_[engine] : 0;
    }

    bool isBankLoading(size_t engine) const {
        return engine < 2 ? bank_loading_[engine] : false;
    }

    bool checkBankLoaded(size_t engine) {
        if (engine >= 2) {
            return true;
        }
        uint8_t bank = active_bank_[engine];
        for (size_t i = 0; i < MAX_SLOTS; ++i) {
            if (loadedSamples[engine][bank][i].status == SampleStatus::LOADING) {
                return false;
            }
        }
        bank_loading_[engine] = false;
        return true;
    }

    bool checkLoaded() {
        for (size_t eng = 0; eng < 2; ++eng) {
            uint8_t bank = active_bank_[eng];
            for (size_t i = 0; i < MAX_SLOTS; ++i) {
                if (loadedSamples[eng][bank][i].status == SampleStatus::LOADING) {
                    return false;
                }
            }
        }
        if (bufferSample.status == SampleStatus::LOADING) {
            return false;
        }
        return true;
    }

    void saveSlot(size_t slot, size_t engine) {
        saveSlot(slot, engine, active_bank_[engine]);
    }

    void saveSlot(size_t slot, size_t engine, size_t dst_bank) {
        if (engine >= 2 || dst_bank >= kMaxBanks || slot < 1 || slot > MAX_SLOTS) {
            return;
        }
        WriteFileToCard(15, slot, engine, engine, 0, dst_bank);
        SampleInfo& dstInfo = loadedSamples[engine][dst_bank][slot - 1];
        dstInfo.numSamples = bufferSample.numSamples;
        if (engine == 0) {
            dstInfo.name = std::string("chroma_") + bankChar(dst_bank) + std::to_string(slot) + ".wav";
            dstInfo.fullPath = "Chromatic/" + dstInfo.name;
        }
        else {
            dstInfo.name = std::string("slice_") + bankChar(dst_bank) + std::to_string(slot) + ".wav";
            dstInfo.fullPath = "Slice/" + dstInfo.name;
        }
        if (dst_bank == active_bank_[engine]) {
            copyRamToRam(15, slot, engine, engine, dst_bank);
            dstInfo.start = slotAddr(engine, slot - 1);
            dstInfo.status = SampleStatus::LOADED;
        }
        else {
            dstInfo.start = nullptr;
            dstInfo.status = SampleStatus::UNLOADED;
        }
    }

    void deleteSlot(size_t slot, size_t engine) {
        deleteSlot(slot, engine, active_bank_[engine]);
    }

    void deleteSlot(size_t slot, size_t engine, size_t bank) {
        if (engine >= 2 || bank >= kMaxBanks || slot < 1 || slot > MAX_SLOTS) {
            return;
        }
        SampleInfo& info = loadedSamples[engine][bank][slot - 1];
        if (!info.fullPath.empty()) {
            delBuffer = info.fullPath;
        }
        else if (engine == 0) {
            delBuffer = std::string("Chromatic/chroma_") + bankChar(bank) + std::to_string(slot) + ".wav";
        }
        else {
            delBuffer = std::string("Slice/slice_") + bankChar(bank) + std::to_string(slot) + ".wav";
        }
        FileRequest delReq(FileRequest::Type::UNLINK, nullptr, delBuffer.c_str(), 0, nullptr, nullptr, nullptr);
        file_manager_->request_fifo.PushBack(delReq);
        invalidateSlot(slot, engine, bank);
    }

    void copySlot(size_t src, size_t dst, size_t src_engine, size_t dst_engine) {
        copySlot(src, dst, src_engine, dst_engine, active_bank_[src_engine], active_bank_[dst_engine]);
    }

    void copySlot(size_t src, size_t dst, size_t src_engine, size_t dst_engine, size_t src_bank, size_t dst_bank) {
        if (src_engine >= 2 || dst_engine >= 2 || src_bank >= kMaxBanks || dst_bank >= kMaxBanks ||
            dst < 1 || dst > MAX_SLOTS || (src != 15 && (src < 1 || src > MAX_SLOTS))) {
            return;
        }
        SampleInfo& dstInfo = loadedSamples[dst_engine][dst_bank][dst - 1];
        if (dst_engine == 0) {
            dstInfo.name = std::string("chroma_") + bankChar(dst_bank) + std::to_string(dst) + ".wav";
            dstInfo.fullPath = "Chromatic/" + dstInfo.name;
        }
        else {
            dstInfo.name = std::string("slice_") + bankChar(dst_bank) + std::to_string(dst) + ".wav";
            dstInfo.fullPath = "Slice/" + dstInfo.name;
        }

        if (src == 15 || src_bank == active_bank_[src_engine]) {
            WriteFileToCard(src, dst, src_engine, dst_engine, src_bank, dst_bank);
            dstInfo.numSamples = (src == 15) ? bufferSample.numSamples : loadedSamples[src_engine][src_bank][src - 1].numSamples;
            if (dst_bank == active_bank_[dst_engine]) {
                copyRamToRam(src, dst, src_engine, dst_engine, dst_bank);
                dstInfo.start = slotAddr(dst_engine, dst - 1);
                dstInfo.status = SampleStatus::LOADED;
            }
            else {
                dstInfo.start = nullptr;
                dstInfo.status = SampleStatus::UNLOADED;
            }
        }
        else {
            SampleInfo& srcInfo = loadedSamples[src_engine][src_bank][src - 1];
            dstInfo.numSamples = srcInfo.numSamples;
            FileRequest copyReq(FileRequest::Type::SD_COPY, &copySrcFile, dstInfo.fullPath.c_str(), 0, nullptr, nullptr, nullptr, srcInfo.fullPath.c_str(), &copyDstFile);
            file_manager_->request_fifo.PushBack(copyReq);

            if (dst_bank == active_bank_[dst_engine]) {
                dstInfo.start = slotAddr(dst_engine, dst - 1);
                dstInfo.status = SampleStatus::LOADING;

                FileRequest openReq(FileRequest::Type::OPEN, &testFile, dstInfo.fullPath.c_str(), 0, nullptr, nullptr, nullptr);
                file_manager_->request_fifo.PushBack(openReq);

                FileRequest parseReq(FileRequest::Type::PARSE_HEADER, &testFile, nullptr, 0, nullptr, nullptr, &dstInfo);
                file_manager_->request_fifo.PushBack(parseReq);

                FileRequest readReq(FileRequest::Type::MASS_READ_INT16, &testFile, nullptr, 0, nullptr, dstInfo.start, &dstInfo);
                file_manager_->request_fifo.PushBack(readReq);

                FileRequest closeReq(FileRequest::Type::CLOSE, &testFile, nullptr, 0, nullptr, nullptr, nullptr);
                file_manager_->request_fifo.PushBack(closeReq);
            }
            else {
                dstInfo.start = nullptr;
                dstInfo.status = SampleStatus::UNLOADED;
            }
        }
    }

    uint8_t getNumSamples() {
        size_t slots = 0;
        for (size_t i = 0; i < 2; ++i) {
            uint8_t bank = active_bank_[i];
            for (size_t j = 0; j < MAX_SLOTS; ++j) {
                if (loadedSamples[i][bank][j].status == SampleStatus::LOADING) {
                    ++slots;
                }
            }
        }
        return slots;
    }

    SampleStatus checkSlotForLEDS(uint8_t slot) {
        if (slot == 14) {
            return bufferSample.status;
        }
        return loadedSamples[0][active_bank_[0]][slot].status;
    }

    SampleStatus getSlotStatus(size_t slot_idx, size_t engine, size_t bank) const {
        if (slot_idx == 14) {
            return bufferSample.status;
        }
        if (engine >= 2 || bank >= kMaxBanks || slot_idx >= MAX_SLOTS) {
            return SampleStatus::EMPTY;
        }
        return loadedSamples[engine][bank][slot_idx].status;
    }

    bool isValidSample(size_t slot, size_t engine) {
        if (slot == 15) {
            return bufferFilled;
        }
        return isValidSampleInBank(slot, engine, active_bank_[engine]);
    }

    bool isValidSampleInBank(size_t slot, size_t engine, size_t bank) const {
        if (slot == 15) {
            return bufferFilled;
        }
        if (engine >= 2 || bank >= kMaxBanks || slot < 1 || slot > MAX_SLOTS) {
            return false;
        }
        const SampleInfo& info = loadedSamples[engine][bank][slot - 1];
        if (bank == active_bank_[engine]) {
            return info.numSamples > 0 && info.status == SampleStatus::LOADED;
        }
        return !info.name.empty() && info.status != SampleStatus::EMPTY && info.status != SampleStatus::FAILED;
    }

    void *getNextSample(size_t slot, size_t engine) {
        if (slot == 14) {
            return bufferSample.start;
        }
        else {
            return loadedSamples[engine][active_bank_[engine]][slot].start;
        }
    }

    size_t getNextSampleSize(size_t slot, size_t engine) {
        if (slot == 14) {
            return bufferSample.numSamples / 4;
        }
        else {
            return loadedSamples[engine][active_bank_[engine]][slot].numSamples / 4; //Stereo sample frame size
        }
    }

    void startRecording(bool overdub = false) {
        sdram_rec_ptr_ = sdram_buff_ptr_;
        overdub_recording_ = overdub && bufferFilled && (bufferSample.start == sdram_buff_ptr_) && (bufferSample.numSamples > 0);
        if (overdub_recording_) {
            uint8_t* end_ptr = static_cast<uint8_t*>(sdram_buff_ptr_) + bufferSample.numSamples;
            overdub_end_ptr_ = (end_ptr <= static_cast<uint8_t*>(sdram_buff_end_)) ? static_cast<void*>(end_ptr) : sdram_buff_end_;
        }
        else {
            overdub_end_ptr_ = nullptr;
        }
    }

    void stopRecording() {
        //more file stuff
        int16_t* start = static_cast<int16_t*>(sdram_buff_ptr_);
        int16_t* end   = static_cast<int16_t*>(sdram_rec_ptr_);

        size_t buffSize = static_cast<size_t>(end - start) * 2; // Number of bytes
        if (overdub_recording_ && bufferSample.numSamples > buffSize) {
            buffSize = bufferSample.numSamples;
        }

        bufferSample.numSamples = buffSize;
        bufferSample.start = sdram_buff_ptr_;
        bufferSample.status = SampleStatus::LOADED;

        overdub_recording_ = false;
        overdub_end_ptr_ = nullptr;
        bufferFilled = true;
    }

    bool stereoWrite(int16_t l, int16_t r) {
        int16_t* dst = static_cast<int16_t*>(sdram_rec_ptr_);
        if (static_cast<void*>(dst + 2) > sdram_buff_end_) {
            return false;
        }

        if (overdub_recording_ && static_cast<void*>(dst + 2) <= overdub_end_ptr_) {
            int32_t sum_l = static_cast<int32_t>(dst[0]) + static_cast<int32_t>(l);
            int32_t sum_r = static_cast<int32_t>(dst[1]) + static_cast<int32_t>(r);
            l = static_cast<int16_t>(std::max<int32_t>(-32768, std::min<int32_t>(32767, sum_l)));
            r = static_cast<int16_t>(std::max<int32_t>(-32768, std::min<int32_t>(32767, sum_r)));
        }

        dst[0] = l;
        dst[1] = r;

        sdram_rec_ptr_ = static_cast<void*>(dst + 2);

        return true;
    }

    void WriteFileToCard(size_t src, size_t dst, size_t src_engine, size_t dst_engine, size_t src_bank, size_t dst_bank) {

        if (dst_engine == 0) {
            writeBuffer = std::string("Chromatic/chroma_") + bankChar(dst_bank) + std::to_string(dst) + ".wav";
        }
        else {
            writeBuffer = std::string("Slice/slice_") + bankChar(dst_bank) + std::to_string(dst) + ".wav";
        }

        FileRequest openReq(FileRequest::Type::OPEN_NEW, &writeFile, writeBuffer.c_str(), 0, nullptr, nullptr, nullptr);
        file_manager_->request_fifo.PushBack(openReq);

        if (src == 15) {
            FileRequest writeReq(FileRequest::Type::MASS_WRITE, &writeFile, nullptr, bufferSample.numSamples, nullptr, bufferSample.start, &bufferSample);
            file_manager_->request_fifo.PushBack(writeReq);
        }
        else {
            SampleInfo& srcInfo = loadedSamples[src_engine][src_bank][src - 1];
            FileRequest writeReq(FileRequest::Type::MASS_WRITE, &writeFile, nullptr, srcInfo.numSamples, nullptr, srcInfo.start, &srcInfo);
            file_manager_->request_fifo.PushBack(writeReq);
        }

        FileRequest headerReq(FileRequest::Type::HEADER, &writeFile, nullptr, 0, nullptr, nullptr, nullptr);
        file_manager_->request_fifo.PushBack(headerReq);

        FileRequest closeReq(FileRequest::Type::CLOSE, &writeFile, nullptr, 0, nullptr, nullptr, nullptr);
        file_manager_->request_fifo.PushBack(closeReq);
    }

    void fillDefaultSample(float sr) {
        const float volume = .05f;
        const float freq = 220.f;
        const float period = sr / freq;
        const size_t totalFrames = static_cast<size_t>(3 * sr);

        for (size_t i = 0; i < totalFrames; ++i) {
            float t = static_cast<float>(i) / period;
            float tri = (2.0f * fabsf(2.0f * (t - floorf(t + 0.5f))) - 1.0f) * volume;
            int16_t sample = f2s16(tri);
            if (!stereoWrite(sample, sample)) {
                break;
            }
        }
    }

    SampleInfo loadedSamples[2][kMaxBanks][MAX_SLOTS];
    SampleInfo bufferSample;

    private:

    void invalidateSlot(uint8_t slot, size_t engine, size_t bank) {
        loadedSamples[engine][bank][slot - 1].start = nullptr;
        loadedSamples[engine][bank][slot - 1].numSamples = 0;
        loadedSamples[engine][bank][slot - 1].name.clear();
        loadedSamples[engine][bank][slot - 1].fullPath.clear();
        loadedSamples[engine][bank][slot - 1].status = SampleStatus::EMPTY;
    }

    void copyRamToRam(size_t src, size_t dst, size_t src_engine, size_t dst_engine, size_t dst_bank) {
        void* dst_ptr = slotAddr(dst_engine, dst - 1);
        if (src == 15) {
            memcpy(dst_ptr, bufferSample.start, bufferSample.numSamples);
        }
        else {
            size_t src_bank = active_bank_[src_engine];
            memcpy(dst_ptr, loadedSamples[src_engine][src_bank][src - 1].start, loadedSamples[src_engine][src_bank][src - 1].numSamples);
        }
    }

    std::string pathBuffer; //For passing strings to f_open() on file read
    std::string writeBuffer; //For passing strings to f_open() on file write
    std::string delBuffer; //For passing strings to f_unlink() on file delete
    void *sdram_start_addr_;
    void *sdram_write_ptr_; //For writing preset samples to RAM
    void *sdram_buff_ptr_; //Start of RAM buffer for playback
    void *sdram_rec_ptr_; //For writing new samples to RAM buffer
    void *sdram_end_addr_ = (void *)0xc4000000;
    void *sdram_buff_end_;
    void *overdub_end_ptr_ = nullptr;
    bool overdub_recording_ = false;
    bool bufferFilled;

    uint8_t active_bank_[2];
    bool bank_loading_[2];

    FileStreamingManager *file_manager_;
    float sample_size;
    FIL testFile;
    FIL writeFile;
    FIL copySrcFile;
    FIL copyDstFile;

};
class samplePlayer {
    public:

    samplePlayer() {}
    ~samplePlayer() {}

    static constexpr size_t kMaxCrossfadeLengthLoop = 256;
    static constexpr size_t kMaxCrossfadeLengthClick = 256;

    void Init(float sr) {
        playbackSampleRate_ = sr;
        reverse = false;
        loop = true;
        globalFrequency = 1.f;
    }

    void setStartPoint(float val) {
        size_t offset = static_cast<size_t>(static_cast<float>(num_samples_) * val);
        start_point_ = offset;
        calculateCrossfade();
    }

    void setEndPoint(float val) {
        size_t reduction = static_cast<size_t>(static_cast<float>(num_samples_) * (1.f - val));
        end_point_ = num_samples_ - reduction;
        if (end_point_ < 1) {
            end_point_ = 1; // Ensure at least 1 to avoid indexing issues
        }
        calculateCrossfade();
    }

    void setFrequency(float freq) {
        cur_key_ = freq;
        updateFrequency();
    }

    void setGlobalFrequency(float freq) {
        globalFrequency = freq;
        updateFrequency();
    }

    void updateFrequency() {
        constexpr float middleC = 440.f;
        tuningWord = (cur_key_ * globalFrequency) / middleC;
        if (reverse) {
            tuningWord = -tuningWord;
        }
        calculateCrossfade();
    }

    void setReverse(bool rev) {
        if (reverse != rev) {
            reverse = rev;
            calculateCrossfade();
        }
        reverse = rev;
    }

    void setLoop(bool l) {
        loop = l;
    }

    void resetPlayer(bool still_running) {
        crossfade_counter_ = 0.f;
        if ((still_running && loop) || (still_running && !loop && isVoiceResettable())) {
            crossfading_ = true;
        }
        else {
            crossfading_ = false;
            if (!reverse) {
                phaseAccumulator = static_cast<float>(start_point_);
            }
            else {
                phaseAccumulator = static_cast<float>(end_point_);
            }
        }
        click_crossfading_ = false;
        click_crossfade_counter_ = 0.f;
    }

    void PopStereoSamps(float* left, float* right) {

        if (sample_memory_ == nullptr) {
            // if we get here, there's a bug
            *left = 0.f;
            *right = 0.f;
            return;
        }

        int16_t* pcm_samples = static_cast<int16_t*>(sample_memory_);
        size_t idx = static_cast<size_t>(phaseAccumulator);
        size_t base, next_base;
        float frac;
    
        if (!reverse) {
            base = idx * 2;
            next_base = base + 2;
            if (idx >= end_point_) {
                if (loop) {
                    base = next_base = start_point_ * 2;
                    phaseAccumulator = static_cast<float>(start_point_);
                }
                else if (!crossfading_) {
                    *left = 0.f;
                    *right = 0.f;
                    return;
                }
            }
            frac = phaseAccumulator - static_cast<float>(idx);
        }
        else {
            base = idx * 2;
            next_base = base - 2;
            if (idx <= start_point_) {
                if (loop) {
                    base = next_base = (end_point_ - 1) * 2;
                    phaseAccumulator = static_cast<float>(end_point_ - 1);
                }
                if (!crossfading_) {
                    *left = 0.f;
                    *right = 0.f;
                    return;
                }
            }
            frac = 1.f - (phaseAccumulator - static_cast<float>(idx));
        }

        float crossfadeEnv = 1.f - crossfade_counter_ / static_cast<float>(kMaxCrossfadeLengthLoop);
        float clickEnv = 1.f - click_crossfade_counter_ / static_cast<float>(kMaxCrossfadeLengthClick);
    
        // Interpolate left channel
        int16_t l0 = pcm_samples[base];
        int16_t l1 = pcm_samples[next_base];
        float l_interp = static_cast<float>(l0) + (static_cast<float>(l1 - l0) * frac);
        *left = s162f(static_cast<int16_t>(l_interp)) * crossfadeEnv * clickEnv;
    
        // Interpolate right channel
        int16_t r0 = pcm_samples[base + 1];
        int16_t r1 = pcm_samples[next_base + 1];
        float r_interp = static_cast<float>(r0) + (static_cast<float>(r1 - r0) * frac);
        *right = s162f(static_cast<int16_t>(r_interp)) * crossfadeEnv * clickEnv;

        if (should_crossfade_  && loop) {
            if ((phaseAccumulator > crossfade_start_loop_ && !reverse && !crossfading_) || (phaseAccumulator < crossfade_start_loop_ && reverse && !crossfading_)) {
                crossfading_ = true;
                crossfade_counter_ = 0.f;
            }
        }
        else if (!loop) {
            if ((phaseAccumulator > crossfade_start_click_ && !reverse && !click_crossfading_) || (phaseAccumulator < crossfade_start_click_ && reverse && !click_crossfading_)) {
                click_crossfading_ = true;
                click_crossfade_counter_ = 0.f;
            }
        }
        if (crossfading_) {
            crossfade_counter_ += fabsf(tuningWord);
            float crossfade_pos;
            if (!reverse) {
                crossfade_pos = static_cast<float>(start_point_) + crossfade_counter_;
            }
            else {
                crossfade_pos = static_cast<float>(end_point_) - crossfade_counter_;
            }
            idx = static_cast<size_t>(crossfade_pos);
            base = idx * 2;
            next_base = base + (!reverse ? 2 : -2);
            frac = crossfade_pos - static_cast<float>(idx);
            if (reverse) {
                frac = 1.f - frac;
            }
            l0 = pcm_samples[base];
            l1 = pcm_samples[next_base];
            l_interp = static_cast<float>(l0) + (static_cast<float>(l1 - l0) * frac);
            *left += s162f(static_cast<int16_t>(l_interp)) * (1.f - crossfadeEnv);

            r0 = pcm_samples[base + 1];
            r1 = pcm_samples[next_base + 1];
            r_interp = static_cast<float>(r0) + (static_cast<float>(r1 - r0) * frac);
            *right += s162f(static_cast<int16_t>(r_interp)) * (1.f - crossfadeEnv);
            if (crossfade_counter_ > static_cast<float>(kMaxCrossfadeLengthLoop)) {
                crossfading_ = false;
                crossfade_counter_ = 0;
                phaseAccumulator = crossfade_pos;
            }
        }
        if (click_crossfading_) {
            click_crossfade_counter_ += fabsf(tuningWord);
            if (click_crossfade_counter_ > static_cast<float>(kMaxCrossfadeLengthClick)) {
                click_crossfading_ = false;
                click_crossfade_counter_ = 0.f;
            }
        }
    
        phaseAccumulator += tuningWord;
    }

    void setSample(void *addr, size_t ns) {
        sample_memory_ = addr;
        num_samples_ = ns;
        start_point_ = 0;
        end_point_ = ns;
        calculateCrossfade();
    }

    void calculateCrossfade() {
        window_size_ = end_point_ - start_point_;
        if (window_size_ > 4800) {
            should_crossfade_ = true;
        }
        else {
            should_crossfade_ = false;
        }

        if (!reverse) {
            crossfade_start_loop_ = static_cast<float>(end_point_ - kMaxCrossfadeLengthLoop);
            crossfade_start_click_ = static_cast<float>(end_point_ - kMaxCrossfadeLengthClick);
        }
        else {
            crossfade_start_loop_ = static_cast<float>(start_point_ + kMaxCrossfadeLengthLoop);
            crossfade_start_click_ = static_cast<float>(start_point_ + kMaxCrossfadeLengthClick);
        }
    }

    bool isVoiceResettable() {
        if (phaseAccumulator < crossfade_start_loop_ && !reverse) {
            return true;
        }
        if (phaseAccumulator > crossfade_start_loop_ && reverse) {
            return true;
        }
        return false;
    }

    void *sample_memory_;
    size_t num_samples_;
    size_t start_point_;
    size_t end_point_;
    float cur_key_;
    float phaseAccumulator;
    float tuningWord;
    float playbackSampleRate_;
    float globalFrequency;
    bool reverse;
    bool loop;

    size_t window_size_;
    bool crossfading_, should_crossfade_;
    float crossfade_start_loop_, crossfade_start_click_;
    bool click_crossfading_;
    float crossfade_counter_;
    float click_crossfade_counter_;

    private:
};