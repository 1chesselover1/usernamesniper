// C++20 tui.hpp ICE (Windows x64) - terminal UI core
#pragma once

#include "config.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ice {

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    constexpr Rgb() = default;
    constexpr Rgb(uint8_t rr, uint8_t gg, uint8_t bb) : r(rr), g(gg), b(bb) {}
    static constexpr Rgb from_hex(uint32_t hex) {
        return Rgb(uint8_t(hex >> 16), uint8_t((hex >> 8) & 0xFF), uint8_t(hex & 0xFF));
    }
    std::string fg() const {
        return "\x1b[38;2;" + std::to_string(r) + ";" + std::to_string(g) + ";" + std::to_string(b) + "m";
    }
    std::string bg() const {
        return "\x1b[48;2;" + std::to_string(r) + ";" + std::to_string(g) + ";" + std::to_string(b) + "m";
    }
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
    bool operator!=(const Rgb& o) const { return !(*this == o); }
};

// Palette. Ground is deep slate because this is a tool that runs for hours.
// Ice cyan is the single accent and marks focus and the brand, nothing else.
// Amber is reserved for degraded state, green for a name that is actually free.
namespace palette {
constexpr Rgb bg_deep      = Rgb::from_hex(0x0B0F14);
constexpr Rgb bg_surface   = Rgb::from_hex(0x131A22);
constexpr Rgb bg_raised    = Rgb::from_hex(0x1C2733);
constexpr Rgb border_dim   = Rgb::from_hex(0x27323D);
constexpr Rgb border_focus = Rgb::from_hex(0x00E5FF);
constexpr Rgb text_primary = Rgb::from_hex(0xE3ECF4);
constexpr Rgb text_muted   = Rgb::from_hex(0x8FA3B5);
constexpr Rgb text_dim     = Rgb::from_hex(0x5C6B7A);
constexpr Rgb ice          = Rgb::from_hex(0x00E5FF);
constexpr Rgb ice_dim      = Rgb::from_hex(0x007A8C);
constexpr Rgb amber        = Rgb::from_hex(0xFFB300);
constexpr Rgb green        = Rgb::from_hex(0x2FE58C);
constexpr Rgb red          = Rgb::from_hex(0xFF5C5C);
constexpr Rgb purple       = Rgb::from_hex(0xB98CFF);
} // namespace palette

// UTF-8 helpers. The frame is a grid of single-column cells, so a code point
// above 127 lives in one cell as `cp` and counts as one column; wrapping,
// truncation and cursor maths stay exact.
inline uint32_t utf8_next(const std::string& s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; return c; }
    int extra = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07u; extra = 3; }
    else { ++i; return c; }
    if (i + size_t(extra) >= s.size()) { ++i; return c; }
    uint32_t out = cp;
    for (int k = 0; k < extra; ++k) {
        const unsigned char cc = static_cast<unsigned char>(s[i + 1 + size_t(k)]);
        if ((cc & 0xC0) != 0x80) { ++i; return c; }
        out = (out << 6) | (cc & 0x3Fu);
    }
    i += size_t(extra) + 1;
    return out;
}

inline void utf8_put(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

inline size_t utf8_columns(const std::string& s) {
    size_t n = 0, i = 0;
    while (i < s.size()) {
        utf8_next(s, i);
        ++n;
    }
    return n;
}

struct Cell {
    char ch = ' ';
    uint32_t cp = 0; // non-zero: glyph to encode instead of ch
    Rgb fg = palette::text_primary;
    Rgb bg = palette::bg_deep;
    bool bold = false;
    bool underline = false;
    // OSC 8 hyperlink id: 0 none, 1 = invite (see tui.cpp link_url).
    uint8_t link = 0;
    bool operator==(const Cell& o) const {
        return ch == o.ch && cp == o.cp && fg.r == o.fg.r && fg.g == o.fg.g && fg.b == o.fg.b &&
               bg.r == o.bg.r && bg.g == o.bg.g && bg.b == o.bg.b &&
               bold == o.bold && underline == o.underline && link == o.link;
    }
};

class Frame {
public:
    Frame(int w, int h) : w_(w), h_(h), cells_(size_t(w) * size_t(h)) {}
    int w() const { return w_; }
    int h() const { return h_; }
    void resize(int w, int h) {
        w_ = w; h_ = h;
        cells_.assign(size_t(w) * size_t(h), Cell{});
    }
    Cell& at(int x, int y) { return cells_[size_t(y) * size_t(w_) + size_t(x)]; }
    const Cell& at(int x, int y) const { return cells_[size_t(y) * size_t(w_) + size_t(x)]; }
    void clear(const Cell& c = Cell{}) { std::fill(cells_.begin(), cells_.end(), c); }
    void swap(Frame& o) {
        cells_.swap(o.cells_);
        std::swap(w_, o.w_);
        std::swap(h_, o.h_);
    }
    std::string diff(const Frame& prev) const;

private:
    int w_, h_;
    std::vector<Cell> cells_;
};

enum class Key { None, Up, Down, Left, Right, Enter, Esc, Tab, Backspace, Char, CtrlC, Resize };

struct Event {
    Key key = Key::None;
    char ch = 0;
    int w = 0, h = 0;
};

class Input {
public:
    Input();
    ~Input();
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    Event poll(int timeout_ms = 0);

private:
#ifdef _WIN32
    HANDLE in_ = INVALID_HANDLE_VALUE;
    DWORD orig_mode_ = 0;
#else
    int fd_ = 0;
    struct TermState;
    std::unique_ptr<TermState> term_;
#endif
};

namespace easing {
inline float out_cubic(float t) { return 1.0f - std::pow(1.0f - t, 3.0f); }
inline float in_out_cubic(float t) {
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
}
inline float out_expo(float t) { return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t); }
inline float in_out_sine(float t) { return -(std::cos(3.14159265f * t) - 1.0f) / 2.0f; }
} // namespace easing

struct Anim {
    float progress = 0.0f;
    float duration_s = 1.0f;
    float elapsed_s = 0.0f;
    Anim() = default;
    Anim(float p, float d) : progress(p), duration_s(d) {}
    bool done() const { return progress >= 1.0f; }
    void tick(float dt) {
        if (done()) return;
        elapsed_s += dt;
        progress = duration_s <= 0.0f ? 1.0f : std::min(1.0f, elapsed_s / duration_s);
    }
    void restart() { progress = 0.0f; elapsed_s = 0.0f; }
    float eased(float (*fn)(float)) const { return fn(progress); }
};

class Screen {
public:
    virtual ~Screen() = default;
    virtual void on_enter() {}
    virtual void on_exit() {}
    virtual void tick(float) {}
    virtual void render(Frame&) = 0;
    virtual bool handle(const Event&) { return false; }
    virtual std::string id() const = 0;
};

class ScreenManager {
public:
    // Immediate transitions, for the application loop only.
    void push(std::unique_ptr<Screen> s);
    void pop();
    void replace(std::unique_ptr<Screen> s);

    // Deferred transitions, for screens. A screen that pops itself from inside
    // handle() would be destroyed while its own member function is still on the
    // stack; these queue the transition and the loop applies it after the event.
    void later_push(std::unique_ptr<Screen> s) { queue_.push_back({Op::Kind::Push, std::move(s)}); }
    void later_pop() { queue_.push_back({Op::Kind::Pop, nullptr}); }
    void later_replace(std::unique_ptr<Screen> s) { queue_.push_back({Op::Kind::Replace, std::move(s)}); }
    void flush();

    Screen* top() { return stack_.empty() ? nullptr : stack_.back().get(); }
    bool empty() const { return stack_.empty(); }

private:
    struct Op {
        enum class Kind { Push, Pop, Replace } kind;
        std::unique_ptr<Screen> screen;
    };
    std::vector<std::unique_ptr<Screen>> stack_;
    std::vector<Op> queue_;
};

// True when the attached console can render ANSI sequences. On Windows this
// turns on ENABLE_VIRTUAL_TERMINAL_PROCESSING, which is off by default; without
// it every escape sequence is printed as literal text.
bool console_ready(std::string* why);

class App {
public:
    // Off-console harness: feed synthetic keys and dump each frame as text.
    struct Script {
        std::string keys;
        int frames = 0;
        int frame_ms = 0;
    };

    explicit App(sniper::Config cfg, std::string config_path = {});
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    int run();
    void set_script(Script s) {
        script_ = std::move(s);
        script_mode_ = true;
    }

    ScreenManager& screens() { return screens_; }
    sniper::Config& config() { return cfg_; }
    const std::string& config_path() const { return config_path_; }
    int width() const { return width_; }
    int height() const { return height_; }
    void request_exit(int code) {
        exit_code_ = code;
        should_exit_ = true;
    }

private:
    void loop();
    void loop_scripted();
    void render();
    void dump_frame(std::ostream& os) const;
    void dump_frame_json(const char* path) const;

    sniper::Config cfg_;
    std::string config_path_;
    ScreenManager screens_;
    std::unique_ptr<Input> input_;
    Frame front_;
    Frame back_;
    Script script_;
    bool script_mode_ = false;
    int width_ = 80, height_ = 24;
    bool should_exit_ = false;
    bool full_repaint_ = true;
    int exit_code_ = 0;
    std::chrono::steady_clock::time_point last_frame_;
};

} // namespace ice
