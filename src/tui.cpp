// C++20 tui.cpp ICE (Windows x64) - terminal UI core
#include "tui.hpp"

#include "brand.hpp"
#include "hardening.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <ostream>
#include <thread>

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#else
#include <termios.h>
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#endif

namespace ice {

#ifdef _WIN32

// Reads CF_UNICODETEXT from the clipboard; empty on failure or an empty clipboard.
std::string read_clipboard_text() {
    std::string out;
    if (!OpenClipboard(nullptr)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); return out; }
    const wchar_t* w = static_cast<const wchar_t*>(GlobalLock(h));
    if (w) {
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n > 1) {
            out.resize(size_t(n - 1));
            WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

// Drops control codes, trims, strips quotes and common prefixes so a pasted
// Discord token or webhook lands cleanly in the field without retyping.
std::string sanitize_paste(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x20) continue;                 // CR, LF, TAB, NUL...
        // Drop invisible zero-width glyphs: U+200B, U+200E, U+200F, U+FEFF
        if (c == 0xE2 && i + 2 < s.size() &&
            (unsigned char)s[i + 1] == 0x80 &&
            (unsigned char)s[i + 2] == 0x8B) { i += 2; continue; }
        if (c == 0xEF && i + 2 < s.size() &&
            (unsigned char)s[i + 1] == 0xBB &&
            (unsigned char)s[i + 2] == 0xBF) { i += 2; continue; }
        if (c == 0xE2 && i + 2 < s.size() &&
            (unsigned char)s[i + 1] == 0x80 &&
            ((unsigned char)s[i + 2] == 0x8E || (unsigned char)s[i + 2] == 0x8F)) { i += 2; continue; }
        out += char(c);
    }
    auto is_ws = [](char c) { return c == ' ' || c == '\t'; };
    size_t a = 0;
    while (a < out.size() && is_ws(out[a])) ++a;
    size_t b = out.size();
    while (b > a && is_ws(out[b - 1])) --b;
    out = out.substr(a, b - a);
    if (out.size() >= 2 && out.front() == '"' && out.back() == '"') out = out.substr(1, out.size() - 2);
    auto cut_prefix = [&](const char* pre) {
        size_t n = std::strlen(pre);
        if (out.size() >= n &&
            std::equal(pre, pre + n, out.begin(),
                       [](char x, char y) { return std::tolower((unsigned char)x) == y; })) {
            out.erase(0, n);
        }
    };
    cut_prefix("bearer ");
    cut_prefix("authorization: ");
    cut_prefix("token: ");
    cut_prefix("discord token ");
    while (a < out.size() && is_ws(out[a])) ++a;
    b = out.size();
    while (b > a && is_ws(out[b - 1])) --b;
    out = out.substr(a, b - a);
    return out;
}

#endif

namespace {

// ESC[2J uses the terminal's default background; clear with the app's ground colour instead.
std::string clear_with_ground() {
    return "\x1b[48;2;" + std::to_string(palette::bg_deep.r) + ";" +
           std::to_string(palette::bg_deep.g) + ";" + std::to_string(palette::bg_deep.b) +
           "m\x1b[2J\x1b[0m";
}

} // namespace

bool console_ready(std::string* why) {
#ifdef _WIN32
    // UTF-8 so the bullet in the tagline prints as one glyph.
    SetConsoleOutputCP(CP_UTF8);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h == INVALID_HANDLE_VALUE || !GetConsoleMode(h, &mode)) {
        if (why) *why = "stdout is not a console";
        return false;
    }
    if (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) return true;
    // VT processing is off by default on Windows; without it escapes print as text.
    if (SetConsoleMode(h, mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        return true;
    }
    if (why) {
        *why = "this console cannot render ansi. use Windows Terminal, or run: ice run";
    }
    return false;
#else
    (void)why;
    return true;
#endif
}

std::string Frame::diff(const Frame& prev) const {
    std::string out;
    out.reserve(8192);
    const bool size_changed = (w_ != prev.w_ || h_ != prev.h_);

    // Cursor moves only for non-adjacent cells and SGR only when attributes
    // change, so a full repaint costs about a byte per cell instead of thirty.
    int cur_x = -2, cur_y = -2;
    bool have_attr = false;
    Rgb fg, bg;
    bool bold = false, underline = false;

    // OSC 8 hyperlink spans are zero-width, so cell coordinates stay untouched.
    auto link_url = [](uint8_t id) -> const char* {
        return id == 1 ? kLink : "";
    };
    int cur_link = 0;

    for (int y = 0; y < h_; ++y) {
        for (int x = 0; x < w_; ++x) {
            const Cell& c = at(x, y);
            if (!size_changed && c == prev.at(x, y)) continue;

            if (x != cur_x + 1 || y != cur_y) {
                out += "\x1b[";
                out += std::to_string(y + 1);
                out += ';';
                out += std::to_string(x + 1);
                out += 'H';
            }
            if (int(c.link) != cur_link) {
                if (cur_link != 0) out += "\x1b]8;;\x07";
                if (c.link != 0) {
                    out += "\x1b]8;;";
                    out += link_url(c.link);
                    out += "\x07";
                }
                cur_link = int(c.link);
            }
            if (!have_attr || c.fg != fg || c.bg != bg || c.bold != bold || c.underline != underline) {
                out += c.fg.fg();
                out += c.bg.bg();
                if (!have_attr) {
                    // A fresh attribute block starts from the console default.
                    if (c.bold) out += "\x1b[1m";
                    if (c.underline) out += "\x1b[4m";
                } else {
                    if (c.bold != bold) out += c.bold ? "\x1b[1m" : "\x1b[22m";
                    if (c.underline != underline) out += c.underline ? "\x1b[4m" : "\x1b[24m";
                }
                fg = c.fg;
                bg = c.bg;
                bold = c.bold;
                underline = c.underline;
                have_attr = true;
            }
            if (c.cp != 0) utf8_put(out, c.cp);
            else out += c.ch;
            cur_x = x;
            cur_y = y;
        }
    }
    if (cur_link != 0) out += "\x1b]8;;\x07";
    if (!out.empty()) out += "\x1b[0m";
    return out;
}

Input::Input() {
#ifdef _WIN32
    in_ = GetStdHandle(STD_INPUT_HANDLE);
    if (in_ != INVALID_HANDLE_VALUE) {
        GetConsoleMode(in_, &orig_mode_);
        DWORD mode = orig_mode_;
        mode &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
        mode |= ENABLE_WINDOW_INPUT;
        SetConsoleMode(in_, mode);
    }
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    fd_ = STDIN_FILENO;
    struct TermState {
        termios orig{};
    };
    term_.reset(new TermState());
    tcgetattr(fd_, &term_->orig);
    termios raw = term_->orig;
    raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(OPOST);
    raw.c_cflag |= CS8;
    raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(fd_, TCSAFLUSH, &raw);
#endif
}

Input::~Input() {
#ifdef _WIN32
    if (in_ != INVALID_HANDLE_VALUE) SetConsoleMode(in_, orig_mode_);
#else
    if (term_) tcsetattr(fd_, TCSAFLUSH, &term_->orig);
#endif
}

Event Input::poll(int timeout_ms) {
    Event ev;
#ifdef _WIN32
    if (in_ == INVALID_HANDLE_VALUE) {
        if (timeout_ms > 0) Sleep(DWORD(timeout_ms));
        return ev;
    }
    // Wait for at least one event (or timeout).
    if (WaitForSingleObject(in_, timeout_ms < 0 ? INFINITE : DWORD(timeout_ms)) != WAIT_OBJECT_0) {
        return ev;
    }
    INPUT_RECORD rec[32];
    DWORD read = 0;
    if (!ReadConsoleInputA(in_, rec, 32, &read)) return ev;

    for (DWORD i = 0; i < read; ++i) {
        if (rec[i].EventType == WINDOW_BUFFER_SIZE_EVENT) {
            ev.key = Key::Resize;
            ev.w = rec[i].Event.WindowBufferSizeEvent.dwSize.X;
            ev.h = rec[i].Event.WindowBufferSizeEvent.dwSize.Y;
            return ev;
        }
        if (rec[i].EventType != KEY_EVENT) continue;
        if (!rec[i].Event.KeyEvent.bKeyDown) continue;

        const WORD vk = rec[i].Event.KeyEvent.wVirtualKeyCode;
        const char ch = rec[i].Event.KeyEvent.uChar.AsciiChar;
        const DWORD ctrl = rec[i].Event.KeyEvent.dwControlKeyState;

        if ((ctrl & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) && (vk == 'C' || vk == 'Q')) {
            ev.key = Key::CtrlC;
            return ev;
        }
        switch (vk) {
            case VK_UP:    ev.key = Key::Up; return ev;
            case VK_DOWN:  ev.key = Key::Down; return ev;
            case VK_PRIOR: ev.key = Key::PageUp; return ev;
            case VK_NEXT:  ev.key = Key::PageDown; return ev;
            case VK_HOME:  ev.key = Key::Home; return ev;
            case VK_END:   ev.key = Key::End; return ev;
            case VK_LEFT:  ev.key = Key::Left; return ev;
            case VK_RIGHT: ev.key = Key::Right; return ev;
            case VK_RETURN: ev.key = Key::Enter; return ev;
            case VK_ESCAPE: ev.key = Key::Esc; return ev;
            case VK_TAB:   ev.key = (ctrl & SHIFT_PRESSED) ? Key::Backspace : Key::Tab; return ev;
            case VK_BACK:  ev.key = Key::Backspace; return ev;
            case 0x56:     if (ctrl) { ev.key = Key::Paste; ev.text = sanitize_paste(read_clipboard_text()); return ev; } break;
            case VK_INSERT: if (ctrl & SHIFT_PRESSED) { ev.key = Key::Paste; ev.text = sanitize_paste(read_clipboard_text()); return ev; } break;
            default: break;
        }
        if (ch >= 32 && ch < 127) {
            ev.key = Key::Char;
            ev.ch = ch;
            return ev;
        }
    }
    return ev;
#else
    pollfd pfd{fd_, POLLIN, 0};
    if (poll(&pfd, 1, timeout_ms) <= 0) return ev;
    char buf[64];
    ssize_t n = ::read(fd_, buf, sizeof(buf));
    if (n <= 0) return ev;

    for (ssize_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(buf[i]);
        if (c == 0x1B) {
            if (i + 2 < n && buf[i + 1] == '[') {
                const char seq = buf[i + 2];
                i += 2;
                if (seq == 'A') { ev.key = Key::Up; return ev; }
                if (seq == 'B') { ev.key = Key::Down; return ev; }
                if (seq == 'C') { ev.key = Key::Right; return ev; }
                if (seq == 'D') { ev.key = Key::Left; return ev; }
                if (seq == 'Z') { ev.key = Key::Backspace; return ev; }
                continue;
            }
            ev.key = Key::Esc;
            return ev;
        }
        if (c == '\r' || c == '\n') { ev.key = Key::Enter; return ev; }
        if (c == 127 || c == 8) { ev.key = Key::Backspace; return ev; }
        if (c == 9) { ev.key = Key::Tab; return ev; }
        if (c == 3) { ev.key = Key::CtrlC; return ev; }
        if (c >= 32 && c < 127) { ev.key = Key::Char; ev.ch = char(c); return ev; }
    }
    return ev;
#endif
}

void ScreenManager::push(std::unique_ptr<Screen> s) {
    if (!stack_.empty()) stack_.back()->on_exit();
    stack_.push_back(std::move(s));
    stack_.back()->on_enter();
}

void ScreenManager::pop() {
    if (stack_.empty()) return;
    stack_.back()->on_exit();
    stack_.pop_back();
    if (!stack_.empty()) stack_.back()->on_enter();
}

void ScreenManager::replace(std::unique_ptr<Screen> s) {
    if (!stack_.empty()) {
        stack_.back()->on_exit();
        stack_.pop_back();
    }
    stack_.push_back(std::move(s));
    stack_.back()->on_enter();
}

void ScreenManager::flush() {
    if (queue_.empty()) return;
    std::vector<Op> ops;
    ops.swap(queue_);
    for (auto& op : ops) {
        switch (op.kind) {
            case Op::Kind::Push: push(std::move(op.screen)); break;
            case Op::Kind::Pop: pop(); break;
            case Op::Kind::Replace: replace(std::move(op.screen)); break;
        }
    }
}

namespace {

void query_terminal_size(int& w, int& h) {
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
        const int nw = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        const int nh = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
        if (nw > 0) w = nw;
        if (nh > 0) h = nh;
    }
#else
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        w = ws.ws_col;
        h = ws.ws_row;
    }
#endif
}

} // namespace

App::App(sniper::Config cfg, std::string config_path)
    : cfg_(std::move(cfg)), config_path_(std::move(config_path)),
      front_(80, 24), back_(80, 24),
      last_frame_(std::chrono::steady_clock::now()) {}

App::~App() {
    if (!script_mode_ && input_) input_.reset();
    if (script_mode_) return;
    std::cout << "\x1b[0m\x1b[?25h\x1b[?1049l";
    std::cout.flush();
}

int App::run() {
    if (script_mode_) {
        loop_scripted();
        return exit_code_;
    }
    loop();
    return exit_code_;
}

void App::loop_scripted() {
    query_terminal_size(width_, height_);
    if (const char* w = std::getenv("ICE_TUI_W")) width_ = std::atoi(w);
    if (const char* h = std::getenv("ICE_TUI_H")) height_ = std::atoi(h);
    width_ = std::clamp(width_, 60, 200);
    height_ = std::clamp(height_, 20, 60);
    front_.resize(width_, height_);
    back_.resize(width_, height_);

    const int total = script_.frames > 0 ? script_.frames : int(script_.keys.size()) + 2;
    size_t key_idx = 0;

    for (int frame = 0; frame < total && !should_exit_; ++frame) {
        if (Screen* s = screens_.top()) s->tick(0.5f);
        screens_.flush();

        if (key_idx < script_.keys.size()) {
            Event ev;
            const char k = script_.keys[key_idx++];
            switch (k) {
                case 1: ev.key = Key::Up; break;
                case 2: ev.key = Key::Down; break;
                case 3: ev.key = Key::Left; break;
                case 4: ev.key = Key::Right; break;
                case '\n': ev.key = Key::Enter; break;
                case 27: ev.key = Key::Esc; break;
                default: ev.key = Key::Char; ev.ch = k; break;
            }
            if (Screen* s = screens_.top()) s->handle(ev);
            screens_.flush();
        }

        back_.clear();
        if (Screen* s = screens_.top()) s->render(back_);
        front_.swap(back_);

        std::cout << "--- frame " << frame << " [" << width_ << "x" << height_ << "] "
                  << (screens_.top() ? screens_.top()->id() : "none") << " ---\n";
        dump_frame(std::cout);
        // Real time has to pass for network workers to report anything.
        if (script_.frame_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(script_.frame_ms));
        }
    }

    // Optional colour dump of the last frame for the preview renderer.
    if (const char* path = std::getenv("ICE_TUI_FRAME_JSON")) dump_frame_json(path);
}

void App::dump_frame_json(const char* path) const {
    std::ofstream out(path, std::ios::binary);
    if (!out) return;
    auto num = [](const Rgb& c) { return (int(c.r) << 16) | (int(c.g) << 8) | int(c.b); };
    out << "{\"w\":" << front_.w() << ",\"h\":" << front_.h() << ",\"cells\":[";
    bool first = true;
    for (int y = 0; y < front_.h(); ++y) {
        for (int x = 0; x < front_.w(); ++x) {
            const Cell& c = front_.at(x, y);
            if (!first) out << ',';
            first = false;
            const unsigned char ch = static_cast<unsigned char>(c.ch);
            out << "[";
            if (c.cp != 0) {
                std::string glyph;
                utf8_put(glyph, c.cp);
                out << '"' << glyph << '"';
            } else if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') {
                out << '"' << c.ch << '"';
            } else {
                out << ch;
            }
            out << ',' << num(c.fg) << ',' << num(c.bg) << ',' << (c.bold ? 1 : 0)
                << ',' << int(c.link) << "]";
        }
    }
    out << "]}";
}

void App::dump_frame(std::ostream& os) const {
    for (int y = 0; y < front_.h(); ++y) {
        std::string row;
        for (int x = 0; x < front_.w(); ++x) {
            const Cell& c = front_.at(x, y);
            if (c.cp != 0) utf8_put(row, c.cp);
            else row += c.ch;
        }
        while (!row.empty() && row.back() == ' ') row.pop_back();
        os << row << "\n";
    }
}

void App::loop() {
    using clock = std::chrono::steady_clock;
    const auto frame_budget = std::chrono::milliseconds(16); // ~60 fps

    query_terminal_size(width_, height_);
    front_.resize(width_, height_);
    back_.resize(width_, height_);

    // Alternate screen, no cursor, ground colour on every cell.
    std::cout << "\x1b[?1049h\x1b[?25l" << clear_with_ground() << "\x1b[H";
    std::cout.flush();
    input_ = std::make_unique<Input>();

    auto last_debug_check = clock::now();
    while (!should_exit_) {
        const auto frame_start = clock::now();
        const float dt = std::chrono::duration<float>(frame_start - last_frame_).count();
        last_frame_ = frame_start;

        // A debugger attached after startup is caught here, once a second.
        if (std::chrono::duration_cast<std::chrono::seconds>(frame_start - last_debug_check).count() >= 1) {
            last_debug_check = frame_start;
            harden::check_debugger();
        }

        Event ev = input_->poll(1);
        while (ev.key != Key::None) {
            if (ev.key == Key::CtrlC) {
                request_exit(130);
                break;
            }
            if (ev.key == Key::Resize) {
                int nw = ev.w, nh = ev.h;
                if (nw <= 0 || nh <= 0) query_terminal_size(nw, nh);
                if (nw > 0 && nh > 0 && (nw != width_ || nh != height_)) {
                    width_ = nw;
                    height_ = nh;
                    front_.resize(width_, height_);
                    back_.resize(width_, height_);
                    std::cout << clear_with_ground();
                    full_repaint_ = true;
                }
            } else if (Screen* s = screens_.top()) {
                s->handle(ev);
            }
            screens_.flush();
            ev = input_->poll(0);
        }

        if (should_exit_) break;
        if (screens_.empty()) {
            request_exit(0); // a screen popped the last entry without asking to quit
            break;
        }

        if (Screen* s = screens_.top()) s->tick(dt);
        screens_.flush(); // a tick can request a transition
        render();

        const auto spent = clock::now() - frame_start;
        if (spent < frame_budget) std::this_thread::sleep_for(frame_budget - spent);
    }
}

void App::render() {
    back_.clear();
    if (Screen* s = screens_.top()) s->render(back_);

    std::string out;
    if (full_repaint_) {
        // Diff against an empty frame so every cell, background included, is
        // written once instead of only the cells that differ from a blank slate.
        Frame none(0, 0);
        out = back_.diff(none);
        full_repaint_ = false;
    } else {
        out = back_.diff(front_);
    }
    if (!out.empty()) {
        std::cout << out;
        std::cout.flush();
    }
    front_.swap(back_);
}

} // namespace ice
