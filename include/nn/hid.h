#pragma once

#include <cstdint>

namespace nn {
    namespace hid {
        constexpr uint64_t BUTTON_A = 0x01;
        constexpr uint64_t BUTTON_B = 0x02;
        constexpr uint64_t BUTTON_X = 0x04;
        constexpr uint64_t BUTTON_Y = 0x08;
        constexpr uint64_t BUTTON_STICK_L = 0x10;
        constexpr uint64_t BUTTON_STICK_R = 0x20;
        constexpr uint64_t BUTTON_MINUS = 0x800;
        constexpr uint64_t BUTTON_PLUS = 0x400;
        constexpr uint64_t BUTTON_LEFT = 0x1000;
        constexpr uint64_t BUTTON_UP = 0x2000;
        constexpr uint64_t BUTTON_RIGHT = 0x4000;
        constexpr uint64_t BUTTON_DOWN = 0x8000;
        constexpr uint64_t BUTTON_L = 0x40;
        constexpr uint64_t BUTTON_R = 0x80;
        constexpr uint64_t BUTTON_ZL = 0x100;
        constexpr uint64_t BUTTON_ZR = 0x200;

        struct full_key_state {
            int64_t sample;
            uint64_t buttons;
            int32_t sl_x;
            int32_t sl_y;
            int32_t sr_x;
            int32_t sr_y;
            uint32_t attributes;
        };

        constexpr uint32_t TOUCH_START = 1;  // TouchAttribute: the sample the finger came down on
        constexpr uint32_t TOUCH_END = 2;    // and the last one it is still down on

        struct touch_state {
            int64_t delta_time_ns;
            uint32_t attributes;
            int32_t finger_id;
            int32_t x;  // 1280x720 screen pixels, y down
            int32_t y;
            int32_t diameter_x;
            int32_t diameter_y;
            int32_t rotation_angle;
            int32_t reserved;
        };

        // TouchScreenState<N>, for any N: the touches follow the header.
        struct touch_screen_state {
            int64_t sample;
            int32_t count;
            int32_t reserved;
            touch_state touches[1];
        };
    }
}
