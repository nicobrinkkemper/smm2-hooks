#include "smm2/tas.h"
#include "smm2/probe.h"
#include "smm2/frame.h"
#include "smm2/status.h"
#include "smm2/log.h"
#include "nn/hid.h"
#include "nn/fs.h"
#include "hk/hook/Trampoline.h"

#include <cstring>
#include <cstdlib>
#include <cstdio>

namespace smm2 {
namespace tas {

// ============================================================
// Two modes of input injection:
//
// 1. SCRIPT MODE: reads tas.csv at boot, plays back keyframes
//    Good for reproducible test sequences.
//
// 2. LIVE MODE: polls sd:/smm2-hooks/input.bin every frame
//    buttons(u64), sticks, and a tap on the touch screen. Written by host, read by hook.
//    Good for real-time remote control from WSL.
//
// If tas.csv exists → script mode. Otherwise → live mode.
// ============================================================

// --- Script mode ---
constexpr int MAX_KEYFRAMES = 2048;

struct Keyframe {
    uint32_t frame;
    uint64_t buttons;
    int32_t stick_lx;
    int32_t stick_ly;
};

static Keyframe script[MAX_KEYFRAMES];
static int script_len = 0;
static int script_idx = 0;
static bool script_active = false;
// A header with "anchor=player" counts the script's frames from the frame
// this play's player was first seen (status::player_since), not from boot,
// so a script found in the simulator lines up whatever the boot took.
static bool script_anchor_player = false;

static bool load_script() {
    nn::fs::FileHandle f;
    if (nn::fs::OpenFile(&f, "sd:/smm2-hooks/tas.csv", nn::fs::MODE_READ) != 0)
        return false;

    char buf[65536];
    size_t bytes_read = 0;
    nn::fs::ReadFile(&bytes_read, f, 0, buf, sizeof(buf) - 1);
    nn::fs::CloseFile(f);
    buf[bytes_read] = '\0';

    script_len = 0;
    char* line = buf;

    // Skip header (it may carry "anchor=player")
    char* nl = std::strchr(line, '\n');
    if (nl) *nl = '\0';
    script_anchor_player = std::strstr(line, "anchor=player") != nullptr;
    if (nl) line = nl + 1;

    while (*line && script_len < MAX_KEYFRAMES) {
        Keyframe& kf = script[script_len];
        kf.frame = (uint32_t)std::strtoul(line, &line, 10);
        if (*line == ',') line++;
        kf.buttons = (uint64_t)std::strtoull(line, &line, 0);
        if (*line == ',') line++;
        kf.stick_lx = (int32_t)std::strtol(line, &line, 10);
        if (*line == ',') line++;
        kf.stick_ly = (int32_t)std::strtol(line, &line, 10);
        while (*line && *line != '\n') line++;
        if (*line == '\n') line++;
        script_len++;
    }

    return script_len > 0;
}

// --- Live mode ---
// input.bin: buttons(u64) lx(i32) ly(i32), then optionally a tap:
// x(i32) y(i32) frames(u32) seq(u32). A file that stops after the sticks
// leaves a running tap alone.
struct LiveInput {
    uint64_t buttons;
    int32_t stick_lx;
    int32_t stick_ly;
    bool has_tap;
    int32_t tap_x;
    int32_t tap_y;
    uint32_t tap_frames;
    uint32_t tap_seq;
};

static bool live_mode = false;

static bool read_live_input(LiveInput& out) {
    nn::fs::FileHandle f;
    if (nn::fs::OpenFile(&f, "sd:/smm2-hooks/input.bin", nn::fs::MODE_READ) != 0)
        return false;

    uint8_t buf[32];
    size_t bytes_read = 0;
    nn::fs::ReadFile(&bytes_read, f, 0, buf, sizeof(buf));
    nn::fs::CloseFile(f);

    if (bytes_read >= 8) {
        std::memcpy(&out.buttons, buf, 8);
        if (bytes_read >= 16) {
            std::memcpy(&out.stick_lx, buf + 8, 4);
            std::memcpy(&out.stick_ly, buf + 12, 4);
        } else {
            out.stick_lx = 0;
            out.stick_ly = 0;
        }
        out.has_tap = bytes_read >= 32;
        if (out.has_tap) {
            std::memcpy(&out.tap_x, buf + 16, 4);
            std::memcpy(&out.tap_y, buf + 20, 4);
            std::memcpy(&out.tap_frames, buf + 24, 4);
            std::memcpy(&out.tap_seq, buf + 28, 4);
        }
        return true;
    }
    return false;
}

// --- Tap ---
// A tap is one finger down at a screen point from the frame after its seq is
// first read, for tap_len frames. The frames are counted here, so the host's
// timing does not decide how long the game sees the finger.
static bool tap_first_read = true;
static uint32_t tap_seq = 0;
static uint32_t tap_start = 0;
static uint32_t tap_len = 0;
static int32_t tap_x = 0;
static int32_t tap_y = 0;

static void update_tap(const LiveInput& inp) {
    // The tap a file from an earlier session still holds is not replayed.
    bool first = tap_first_read;
    tap_first_read = false;
    if (!inp.has_tap || inp.tap_seq == tap_seq) return;
    tap_seq = inp.tap_seq;
    if (first || inp.tap_frames == 0) return;
    tap_x = inp.tap_x;
    tap_y = inp.tap_y;
    tap_len = inp.tap_frames;
    tap_start = frame::current() + 1;  // whole frames, whichever of pad and touch the game reads first
}

// --- Shared state ---
static uint64_t cur_buttons = 0;
static int32_t cur_lx = 0;
static int32_t cur_ly = 0;
static uint32_t s_input_poll_count = 0;  // increments each GetNpadStates call

// Common input update logic (called from any NpadStates variant hook)
static void update_input() {
    s_input_poll_count++;
    // Fallback status update — fires in ALL scenes (editor, menu, loading)
    status::update_from_input_poll();

    // Script mode: advance keyframes
    uint32_t since = script_anchor_player ? status::player_since() : 0;
    // A new anchor (the title demo's player goes, the booted course's player
    // comes) starts the script over: the demo must not consume the course's
    // keyframes.
    static uint32_t s_last_since = 0;
    if (script_anchor_player && since != s_last_since) {
        s_last_since = since;
        script_idx = 0;
        cur_buttons = 0; cur_lx = 0; cur_ly = 0;
        script_active = script_len > 0;
    }
    bool anchored = !script_anchor_player || (since != 0 && frame::current() >= since);   // no player yet: nothing pressed
    if (script_active && script_len > 0 && anchored) {
        uint32_t f = frame::current() - since;
        while (script_idx < script_len && script[script_idx].frame <= f) {
            cur_buttons = script[script_idx].buttons;
            cur_lx = script[script_idx].stick_lx;
            cur_ly = script[script_idx].stick_ly;
            script_idx++;
        }
        if (script_idx >= script_len && cur_buttons == 0) {
            script_active = false;
        }
    }

    // Live mode: read input file every 2 frames
    if (live_mode && (frame::current() % 2 == 0)) {
        LiveInput inp;
        if (read_live_input(inp)) {
            cur_buttons = inp.buttons;
            cur_lx = inp.stick_lx;
            cur_ly = inp.stick_ly;
            update_tap(inp);
        }
    }
}

static uint64_t s_seen_buttons = 0;  // what the game read last, injected input included

static void inject_buttons(nn::hid::full_key_state* out, int written) {
    for (int i = 0; i < written; i++) {
        out[i].buttons |= cur_buttons;
        if (cur_lx != 0) out[i].sl_x = cur_lx;
        if (cur_ly != 0) out[i].sl_y = cur_ly;
    }
}

// Hook GetNpadStates(NpadFullKeyState*) — Pro Controller
static HkTrampoline<int, nn::hid::full_key_state*, int, const uint32_t&> npad_fullkey_hook =
    hk::hook::trampoline([](nn::hid::full_key_state* out, int count, const uint32_t& id) -> int {
        int written = npad_fullkey_hook.orig(out, count, id);
        update_input();
        inject_buttons(out, written);
        if (written > 0) {
            s_seen_buttons = out[0].buttons;
            probe::log_pad(out[0].buttons, out[0].sl_x, out[0].sl_y);
        }
        return written;
    });

// The touch screen as the game reads it: GetTouchScreenState<5> is the live
// reader (sead's touch panel, what the editor's taps come from);
// GetTouchScreenState<1> has one caller, sub_71008AB060 (3.0.3). Both get the
// tap as their first and only finger.
static void inject_touch(nn::hid::touch_screen_state* out) {
    uint32_t at = frame::current() - tap_start;
    if (tap_len == 0 || at >= tap_len) return;
    out->count = 1;
    nn::hid::touch_state& t = out->touches[0];
    t = {};
    t.attributes = (at == 0 ? nn::hid::TOUCH_START : 0) | (at == tap_len - 1 ? nn::hid::TOUCH_END : 0);
    t.x = tap_x;
    t.y = tap_y;
    t.diameter_x = 15;
    t.diameter_y = 15;
}

static HkTrampoline<void, nn::hid::touch_screen_state*> touch_screen_1_hook =
    hk::hook::trampoline([](nn::hid::touch_screen_state* out) -> void {
        touch_screen_1_hook.orig(out);
        inject_touch(out);
    });

static HkTrampoline<void, nn::hid::touch_screen_state*> touch_screen_5_hook =
    hk::hook::trampoline([](nn::hid::touch_screen_state* out) -> void {
        touch_screen_5_hook.orig(out);
        inject_touch(out);
    });

uint32_t input_poll_count() {
    return s_input_poll_count;
}

uint64_t seen_buttons() {
    return s_seen_buttons;
}

void init() {
    if (load_script()) {
        script_active = true;
        script_idx = 0;
    } else {
        // No script → try live mode
        // Create input.bin if it doesn't exist
        nn::fs::CreateFile("sd:/smm2-hooks/input.bin", 16);
        live_mode = true;
    }

    npad_fullkey_hook.installAtSym<"_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj">();
    touch_screen_1_hook.installAtSym<"_ZN2nn3hid19GetTouchScreenStateILm1EEEvPNS0_16TouchScreenStateIXT_EEE">();
    touch_screen_5_hook.installAtSym<"_ZN2nn3hid19GetTouchScreenStateILm5EEEvPNS0_16TouchScreenStateIXT_EEE">();
}

} // namespace tas
} // namespace smm2
