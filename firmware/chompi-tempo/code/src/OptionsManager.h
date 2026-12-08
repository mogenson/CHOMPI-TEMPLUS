#pragma once
#include "FileStreamingManager.h"
#include "core_json.h"

#define OPT_VERSION "1"

namespace chompi {
class OptionsManager 
{
    public:
    OptionsManager() {}
    ~OptionsManager() {}

    void StrAppend(char* buffer, char* append)
    {
        size_t len = strlen(buffer);
        size_t app_len = strlen(append);

        for(size_t i = 0; i < app_len; i++)
        {
            buffer[len + i] = append[i];
        }
        buffer[len + app_len] = '\0';
    }

    void AppendOption(const char* name, const char* val_str, bool first = false)
    {
        char append[80];
        sprintf(append, "%s\n\t\t{\n\t\t\t\"name\": \"%s\",\n\t\t\t\"value\": %s", first ? "" : "\n\t\t},", name, val_str);
        StrAppend(opt_file, append);
    }

    void AppendBoolOption(const char* name, bool val, bool first = false)
    {
        AppendOption(name, val ? "true" : "false", first);
    }

    void AppendIntOption(const char* name, int val)
    {
        char num[16];
        sprintf(num, "%d", val);
        AppendOption(name, num);
    }

    /** Init with defaults,
        open the file and parse, if valid overriding defaults,
        write a new file no matter what
    */
    void __attribute__((optimize("-Os"))) Init()
    {
        // fill in defaults
        record_latch = false;
        midi_ch_in = 0;
        midi_ch_out_chroma = 0;
        midi_ch_out_slice = 1;
        midi_clock_out = true;
        monitor_position = 0;
        pitch_shift_quantization = true;
        midi_cc_in = true;
        midi_cc_out = true;
        transport_type = 0;
        delay_mute = false;
        use_granular_delay2 = false;

        /** TODO: make sure the open settings are correct */
        const char fname[32] = "options.json";

        FRESULT res = f_stat(fname, nullptr);

        // create if not exist, don't overwrite
        f_open(&fptr_opt, fname, (FA_OPEN_ALWAYS | FA_WRITE | FA_READ));

        UINT br;
        f_read(&fptr_opt, &opt_file[0], kOptFileSize, &br);

        if(res == FR_OK)
            Parse();

        WriteFile();
    }

    /** Write a JSON file with whatever settings we have store locally
        These might be defaults, or whatever we parsed from the file most recently
    */
    void __attribute__((optimize("-Os"))) WriteFile()
    {
        // header
        std::fill_n(opt_file, kOptFileSize, '\0');
        strcpy(opt_file, "{\n\t\"chompi\": [");

        AppendBoolOption("Record Latch", record_latch, true);
        AppendIntOption("Midi In Channel", midi_ch_in + 1);
        AppendIntOption("Midi Out Channel Chromatic", int(midi_ch_out_chroma + 1));
        AppendIntOption("Midi Out Channel Slice", int(midi_ch_out_slice + 1));
        AppendBoolOption("MIDI Clock Out", midi_clock_out);
        AppendIntOption("Monitor Position", int(monitor_position + 1));
        AppendBoolOption("Pitch Quantize In Shift Menu", pitch_shift_quantization);
        AppendBoolOption("MIDI CC In", midi_cc_in);
        AppendBoolOption("MIDI CC Out", midi_cc_out);
        AppendIntOption("Midi Start-Stop Message Behavior", int(transport_type + 1));
        AppendBoolOption("Delay Buffer Unfreeze Mute", delay_mute);
        AppendBoolOption("Use Granular Delay 2", use_granular_delay2);

        // footer
        StrAppend(opt_file, const_cast<char*>("\n\t\t}\n\t]\n}"));

        // write the file
        UINT bw = 0;

        f_lseek(&fptr_opt, 0);
        f_write(&fptr_opt, opt_file, strlen(opt_file), &bw);
        f_truncate(&fptr_opt);
        f_sync(&fptr_opt);
    }

    /** loads the JSON file, storing in name/value pairs for all keys */
    void __attribute__((optimize("-Os"))) Parse()
    {
        JSONStatus_t json_res;

        size_t len = strlen(opt_file);
        json_res = JSON_Validate(opt_file, len);

        // is the file valid
        if(json_res == JSONSuccess)
        {
            char   query[51];
            char*  value;
            size_t value_len;

            /** TODO: ? Parse version number. Don't think we'll actually need this tbh  */

            for(size_t i = 0; i < kNumOptions; i++)
            {
                sprintf(query, "chompi[%d].name", i);
                json_res = JSON_Search(
                    opt_file, len, query, strlen(query), &value, &value_len);
                if(json_res != JSONSuccess)
                    continue;
                char save = value[value_len];
                value[value_len] = '\0';

                int field = -1;

                if(strcmp(value, "Record Latch") == 0 && json_res == JSONSuccess)
                    field = 0;
                if(strcmp(value, "Midi In Channel") == 0 && json_res == JSONSuccess)
                    field = 1;
                if(strcmp(value, "Midi Out Channel Chromatic") == 0 && json_res == JSONSuccess)
                    field = 2;
                if(strcmp(value, "Midi Out Channel Slice") == 0 && json_res == JSONSuccess)
                    field = 3;
                if(strcmp(value, "MIDI Clock Out") == 0 && json_res == JSONSuccess)
                    field = 4;
                if(strcmp(value, "Monitor Position") == 0 && json_res == JSONSuccess)
                    field = 5;
                if(strcmp(value, "Pitch Quantize In Shift Menu") == 0 && json_res == JSONSuccess)
                    field = 6;
                if(strcmp(value, "MIDI CC In") == 0 && json_res == JSONSuccess)
                    field = 7;
                if(strcmp(value, "MIDI CC Out") == 0 && json_res == JSONSuccess)
                    field = 8;
                if(strcmp(value, "Midi Start-Stop Message Behavior") == 0 && json_res == JSONSuccess)
                    field = 9;
                if(strcmp(value, "Delay Buffer Unfreeze Mute") == 0 && json_res == JSONSuccess)
                    field = 10;
                if(strcmp(value, "Use Granular Delay 2") == 0 && json_res == JSONSuccess)
                    field = 11;

                value[value_len] = save;

                if(field == 0 || field == 4 || field == 6 || field == 7 || field == 8 || field == 10 || field == 11)
                {
                    sprintf(query, "chompi[%d].value", i);
                    json_res = JSON_Search(
                        opt_file, len, query, strlen(query), &value, &value_len);
                    save = value[value_len];
                    value[value_len] = '\0';

                    if(strcmp(value, "true") == 0 && json_res == JSONSuccess && field == 0)
                        record_latch = true;
                    else if(strcmp(value, "false") == 0 && json_res == JSONSuccess && field == 4)
                        midi_clock_out = false;
                    else if(strcmp(value, "false") == 0 && json_res == JSONSuccess && field == 6)
                        pitch_shift_quantization = false;
                    else if(strcmp(value, "false") == 0 && json_res == JSONSuccess && field == 7)
                        midi_cc_in = false;
                    else if(strcmp(value, "false") == 0 && json_res == JSONSuccess && field == 8)
                        midi_cc_out = false;
                    else if(strcmp(value, "true") == 0 && json_res == JSONSuccess && field == 10)
                        delay_mute = true;
                    else if(strcmp(value, "true") == 0 && json_res == JSONSuccess && field == 11)
                        use_granular_delay2 = true;

                    value[value_len] = save;
                }
                else if(field == 1 || field == 2 || field == 3 || field == 5 || field == 9)
                {
                    sprintf(query, "chompi[%d].value", i);
                    json_res = JSON_Search(
                        opt_file, len, query, strlen(query), &value, &value_len);
                    save = value[value_len];
                    value[value_len] = '\0';

                    const uint8_t val = atoi(value) - 1;
                    // midi channels
                    if(val < 16 && json_res == JSONSuccess && (field == 1 || field == 2 || field == 3))
                    {
                        if(field == 1)
                            midi_ch_in = val;
                        else if(field == 2)
                            midi_ch_out_chroma = val;
                        else if(field == 3)
                            midi_ch_out_slice = val;
                    }
                    // monitor position
                    else if(val > 0 && val < 3 && field == 4)
                    {
                        monitor_position = val;
                    }
                    // transport behavior
                    else if(val > 0 && val < 4 && field == 9)
                    {
                        transport_type = val;
                    }

                    value[value_len] = save;
                }
            }
        }
    }

    bool record_latch;
    uint8_t midi_ch_in;
    uint8_t midi_ch_out_chroma;
    uint8_t midi_ch_out_slice;
    bool midi_clock_out;
    uint8_t monitor_position;
    bool midi_cc_in;
    bool midi_cc_out;
    uint8_t transport_type;
    bool delay_mute;
    bool use_granular_delay2;
    
    /**
    * if true, the shift menu is quantized, and normal is not.
    * if false, normal is quantized, and the shift menu is not.
    */
    bool pitch_shift_quantization;

    private:
        FIL fptr_opt;

        static const size_t kOptFileSize = 4096;
        static const size_t kNumOptions = 12;
        char opt_file[kOptFileSize];
};
} // namespace chompi