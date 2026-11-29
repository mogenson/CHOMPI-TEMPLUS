#pragma once
#include "FileStreamingManager.h"
#include "core_json.h"

namespace chompi {
class PresetManager 
{
    public:
    PresetManager() {}
    ~PresetManager() {}


    void Init(float* defaults)
    {
        updated = true;

        for (size_t mode = 0; mode < kMaxModes; ++mode) {
            for (size_t bank = 0; bank < kMaxBanks; ++bank) {
                for(size_t slot = 0; slot < kMaxSlots; slot++)
                {
                    for(int control = 0; control < kMaxControls; control++)
                    {
                        presetValues[mode][bank][slot][control] = defaults[control];
                    }
                }
            }
        }

        for (size_t i = 0; i < kMaxControls; ++i) {
            preset_defaults[i] = presetValues[0][0][0][i];
        }
    }

    static constexpr int kMaxModes = 2; // chromatic, slice
    static constexpr int kMaxBanks = 5; // a, b, c, d, e
    static constexpr int kMaxSlots = 14; // 1, 2, 3, etc.
    static constexpr int kMaxControls = 11;

    enum class Result
    {
        OK,
        ERR_BUFF_OVERFLOW,
        ERR_INVALID_JSON,
        ERR_GENERIC,
    };

    void StrAppend(char* buffer, const char* append)
    {
        size_t len = strlen(buffer);
        size_t app_len = strlen(append);

        for(size_t i = 0; i < app_len; i++)
        {
            buffer[len + i] = append[i];
        }
        buffer[len + app_len] = '\0';
    }

    Result WriteWholeFile(char* buffer, size_t size)
    {
        if(!updated)
            return Result::ERR_GENERIC;

        if (size < 32)
            return Result::ERR_BUFF_OVERFLOW;

        updated = false;

        std::fill_n(buffer, size, '\0');
        strcpy(buffer, "[");
        char append[24];
        for (size_t mode = 0; mode < kMaxModes; ++mode) {
            StrAppend(buffer, "[");
            for (size_t bank = 0; bank < kMaxBanks; ++bank) {
                StrAppend(buffer, "[");
                for(int slot = 0; slot < kMaxSlots; slot++)
                {
                    StrAppend(buffer, "[");
                    for(int ctrl = 0; ctrl < kMaxControls; ctrl++)
                    {
                        if (ctrl < kMaxControls - 1) {
                            sprintf(append, "%d,", int(presetValues[mode][bank][slot][ctrl] * 1000));
                        }
                        else {
                            sprintf(append, "%d", int(presetValues[mode][bank][slot][ctrl] * 1000));
                        }
                        if (strlen(buffer) + strlen(append) + 16 >= size) {
                            return Result::ERR_BUFF_OVERFLOW;
                        }
                        StrAppend(buffer, append);
                    }
                    StrAppend(buffer, slot < kMaxSlots - 1 ? "]," : "]");
                }
                StrAppend(buffer, bank < static_cast<size_t>(kMaxBanks - 1) ? "]," : "]");
            }
            StrAppend(buffer, mode < static_cast<size_t>(kMaxModes - 1) ? "]," : "]");
        }
        StrAppend(buffer, "]");

        return Result::OK;
    }

    /** loads the JSON file, storing in name/value pairs for all keys */
    Result Parse(char* buffer, size_t size)
    {
        updated = true;
        JSONStatus_t json_res;

        Result ret = Result::ERR_INVALID_JSON;
        
        size_t len = strlen(buffer);
        json_res = JSON_Validate(buffer, len);
        if(json_res == JSONSuccess)
        {
            char   query[51];
            char*  value;
            size_t value_len;

            if (JSON_Search(buffer, len, "[0][0][0][0]", strlen("[0][0][0][0]"), &value, &value_len) == JSONSuccess)
            {
                /** Get 4D [mode][bank][slot][ctrl] module presets */
                for (int mode = 0; mode < kMaxModes; ++mode)
                {
                    for (int bank = 0; bank < kMaxBanks; ++bank)
                    {
                        for(int slot = 0; slot < kMaxSlots; slot++)
                        {
                            for(int ctrl = 0; ctrl < kMaxControls; ctrl++)
                            {
                                sprintf(query, "[%d][%d][%d][%d]", mode, bank, slot, ctrl);

                                json_res = JSON_Search(buffer, len, query, strlen(query), &value, &value_len);

                                if(json_res == JSONSuccess)
                                {
                                    char tmp[16];
                                    size_t n = value_len < sizeof(tmp)-1 ? value_len : sizeof(tmp)-1;
                                    memcpy(tmp, value, n);
                                    tmp[n] = '\0';

                                    float v;

                                    if (ctrl == 0) {
                                        int iv = atoi(tmp);
                                        v = nextafterf(iv * 0.001f, -INFINITY);
                                    }
                                    else {
                                        v = .001f * atof(value);
                                    }

                                    presetValues[mode][bank][slot][ctrl] = v;
                                }
                            }
                        }
                    }
                }
                ret = Result::OK;
            }
            else if (JSON_Search(buffer, len, "[0][0][0]", strlen("[0][0][0]"), &value, &value_len) == JSONSuccess)
            {
                /** Migrate legacy 3D [mode][slot][ctrl] presets into bank 0 */
                for (int mode = 0; mode < kMaxModes; ++mode)
                {
                    for(int slot = 0; slot < kMaxSlots; slot++)
                    {
                        for(int ctrl = 0; ctrl < kMaxControls; ctrl++)
                        {
                            sprintf(query, "[%d][%d][%d]", mode, slot, ctrl);

                            json_res = JSON_Search(buffer, len, query, strlen(query), &value, &value_len);

                            if(json_res == JSONSuccess)
                            {
                                char tmp[16];
                                size_t n = value_len < sizeof(tmp)-1 ? value_len : sizeof(tmp)-1;
                                memcpy(tmp, value, n);
                                tmp[n] = '\0';

                                float v;

                                if (ctrl == 0) {
                                    int iv = atoi(tmp);
                                    v = nextafterf(iv * 0.001f, -INFINITY);
                                }
                                else {
                                    v = .001f * atof(value);
                                }

                                presetValues[mode][0][slot][ctrl] = v;
                            }
                        }
                    }
                }
                ret = Result::OK;
            }
        }

        WriteWholeFile(buffer, size);

        return ret;
    }

    /** Returns the string value of a given key, or NULL */
    float GetValue(size_t mode, size_t bank, size_t slot, size_t control)
    {
        if(mode >= kMaxModes || bank >= kMaxBanks || slot >= kMaxSlots || control >= kMaxControls)
            return 0xff;

        return presetValues[mode][bank][slot][control];
    }

    void SetValue(float value, size_t mode, size_t bank, size_t slot, size_t control)
    {
        if (slot == 0)
            return;
        slot -= 1;
        if(mode >= kMaxModes || bank >= kMaxBanks || slot >= kMaxSlots || control >= kMaxControls)
            return;

        presetValues[mode][bank][slot][control] = value;
    }

    float getDefault(size_t control) {
        return preset_defaults[control];
    }

    void Save(size_t mode, size_t bank, size_t slot)
    {
        (void)mode;
        (void)bank;
        (void)slot;
        updated = true;
    }

    float presetValues[kMaxModes][kMaxBanks][kMaxSlots][kMaxControls];

    private:
    bool updated;
    float preset_defaults[kMaxControls];
};
} // namespace chompi
