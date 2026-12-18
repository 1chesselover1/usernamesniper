// C++20 screens.cpp ICE (Windows x64) - screens and drawing
#include "screens.hpp"

#include "brand.hpp"
#include "clock.hpp"
#include "notify.hpp"
#include "names_stream.hpp"
#include "platform.hpp"
#include "registry.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ice {

void fill_rect(Frame& f, int x, int y, int w, int h, const Cell& c) {
    for (int yy = 0; yy < h; ++yy) {
        const int py = y + yy;
        if (py < 0 || py >= f.h()) continue;
        for (int xx = 0; xx < w; ++xx) {
            const int px = x + xx;
            if (px < 0 || px >= f.w()) continue;
            f.at(px, py) = c;
        }
    }
}

void draw_text(Frame& f, int x, int y, const std::string& text, const Rgb& fg, bool bold) {
    if (y < 0 || y >= f.h()) return;
    size_t i = 0;
    int col = 0;
    while (i < text.size()) {
        const uint32_t cp = utf8_next(text, i);
        const int px = x + col++;
        if (px < 0 || px >= f.w()) continue;
        Cell& c = f.at(px, y);
        if (cp < 128) {
            c.ch = char(cp);
            c.cp = 0;
        } else {
            c.cp = cp;
        }
        c.fg = fg;
        c.bold = bold;
    }
}

void draw_text_trunc(Frame& f, int x, int y, int max_w, const std::string& text, const Rgb& fg, bool bold) {
    if (y < 0 || y >= f.h() || max_w <= 0) return;
    const int cols = int(utf8_columns(text));
    const bool cut = cols > max_w;
    const int n = std::min(cols, max_w);
    size_t i = 0;
    for (int col = 0; col < n && i < text.size(); ++col) {
        const uint32_t cp = utf8_next(text, i);
        const int px = x + col;
        if (px < 0 || px >= f.w()) continue;
        Cell& c = f.at(px, y);
        if (cp < 128) {
            c.ch = char(cp);
            c.cp = 0;
        } else {
            c.cp = cp;
        }
        c.fg = fg;
        c.bold = bold;
    }
    if (cut) {
        const int px = x + max_w - 1;
        if (px >= 0 && px < f.w()) {
            Cell& c = f.at(px, y);
            c.ch = '>';
            c.cp = 0;
        }
    }
}

void draw_hline(Frame& f, int x, int y, int w, const Rgb& color, char ch) {
    if (y < 0 || y >= f.h()) return;
    for (int i = 0; i < w; ++i) {
        const int px = x + i;
        if (px < 0 || px >= f.w()) continue;
        f.at(px, y).ch = ch;
        f.at(px, y).fg = color;
    }
}

void draw_link(Frame& f, int x, int y, const std::string& text, const Rgb& fg, bool bold) {
    draw_text(f, x, y, text, fg, bold);
    if (y < 0 || y >= f.h()) return;
    const int cols = int(utf8_columns(text));
    for (int i = 0; i < cols; ++i) {
        const int px = x + i;
        if (px >= 0 && px < f.w()) f.at(px, y).link = 1; // invite url, see tui.cpp
    }
}

void draw_box(Frame& f, int x, int y, int w, int h, const Rgb& border, const Rgb& bg, const char* title) {
    if (w < 4 || h < 3) return;
    Cell bgc;
    bgc.bg = bg;
    fill_rect(f, x, y, w, h, bgc);

    auto put = [&](int px, int py, char ch) {
        if (px < 0 || px >= f.w() || py < 0 || py >= f.h()) return;
        Cell& c = f.at(px, py);
        c.ch = ch;
        c.fg = border;
        c.bg = bg;
    };

    put(x, y, '+'); put(x + w - 1, y, '+');
    put(x, y + h - 1, '+'); put(x + w - 1, y + h - 1, '+');
    for (int i = 1; i < w - 1; ++i) { put(x + i, y, '-'); put(x + i, y + h - 1, '-'); }
    for (int i = 1; i < h - 1; ++i) { put(x, y + i, '|'); put(x + w - 1, y + i, '|'); }

    if (title && *title) {
        const std::string t = std::string(" ") + title + " ";
        if (int(t.size()) <= w - 4) {
            draw_text(f, x + 2, y, t, palette::text_muted, false);
            for (int i = 0; i < int(t.size()); ++i) f.at(x + 2 + i, y).bg = bg;
        }
    }
}

Rgb lerp_color(const Rgb& a, const Rgb& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return Rgb(uint8_t(a.r + (b.r - a.r) * t),
               uint8_t(a.g + (b.g - a.g) * t),
               uint8_t(a.b + (b.b - a.b) * t));
}

namespace {

// Secrets render as a run of '*': a paste is visible (by its length) without
// putting the token or webhook on screen where a screen share would leak it.
std::string mask_secret(const std::string& s) {
    if (s.empty()) return {};
    return std::string(s.size(), '*');
}

std::string join_names(const std::vector<std::string>& names) {
    std::string s;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) s += ", ";
        s += names[i];
    }
    return s;
}

void split_names(const std::string& s, std::vector<std::string>* out) {
    out->clear();
    std::string cur;
    for (char c : s) {
        if (c == ',' || c == ';' || c == ' ') {
            if (!cur.empty()) { out->push_back(cur); cur.clear(); }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out->push_back(cur);
}

std::string join_platforms(const sniper::Config& cfg) {
    size_t n = 0;
    const sniper::PlatformSpec* specs = sniper::all_platforms(&n);
    std::vector<std::string> on;
    for (size_t i = 0; i < n; ++i) {
        if (specs[i].kind == sniper::ProbeKind::Unsupported) continue;
        if (cfg.wants(specs[i].id)) on.push_back(specs[i].label);
    }
    std::string s;
    const size_t shown = std::min<size_t>(on.size(), 4);
    for (size_t i = 0; i < shown; ++i) {
        if (i) s += ", ";
        s += on[i];
    }
    if (on.size() > shown) s += " +" + std::to_string(on.size() - shown) + " more";
    return s;
}

std::vector<std::string> wrap_text(const char* text, int width) {
    std::vector<std::string> out;
    if (!text || width < 8) return out;
    std::string line;
    std::string word;
    auto flush_word = [&]() {
        if (word.empty()) return;
        if (!line.empty() && int(line.size() + 1 + word.size()) > width) {
            out.push_back(line);
            line.clear();
        }
        if (!line.empty()) line += ' ';
        line += word;
        word.clear();
    };
    for (const char* p = text; *p; ++p) {
        if (*p == ' ') flush_word();
        else word += *p;
    }
    flush_word();
    if (!line.empty()) out.push_back(line);
    return out;
}

std::string fmt_time_hms(int64_t unix_ns) {
    const std::time_t t = std::time_t(unix_ns / 1000000000LL);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

// Local wall-clock stamp for a hit: "YYYY-MM-DD HH:MM:SS".
std::string fmt_stamp(std::time_t t) {
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900,
                  tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

// Keep cfg.platforms in registry order so saved configs read the same way.
void canonicalise_platforms(sniper::Config& cfg) {
    size_t n = 0;
    const sniper::PlatformSpec* specs = sniper::all_platforms(&n);
    std::vector<std::string> out;
    for (size_t i = 0; i < n; ++i) {
        if (cfg.wants(specs[i].id)) out.push_back(specs[i].id);
    }
    cfg.platforms = out;
}

void save_cfg(App& app) {
    if (app.config_path().empty()) return;
    std::string err;
    sniper::save_config(app.config_path(), app.config(), &err);
}

} // namespace

class BootScreen : public Screen {
public:
    explicit BootScreen(App& app) : app_(app) {}
    std::string id() const override { return "boot"; }
    void on_enter() override {
        reveal_.restart();
        hold_.restart();
        reveal_.duration_s = 0.7f;
        hold_.duration_s = 0.35f;
    }
    void tick(float dt) override {
        reveal_.tick(dt);
        if (reveal_.done()) hold_.tick(dt);
        if (hold_.done()) app_.screens().later_replace(make_first_run_screen(app_));
    }
    void render(Frame& f) override {
        static const char* kLogo[5] = {
            "###  ### #####",
            " #  #   #     ",
            " #  #   ####  ",
            " #  #   #     ",
            "###  ### #####",
        };
        const int cx = f.w() / 2;
        const int cy = f.h() / 2 - 3;
        const float p = easing::out_expo(reveal_.progress);
        const int rows = int(p * 5.0f + 0.999f);
        for (int i = 0; i < std::min(rows, 5); ++i) {
            const float row_p = std::clamp(p * 5.0f - i, 0.0f, 1.0f);
            const Rgb c = lerp_color(palette::ice_dim, palette::ice, row_p);
            draw_text(f, cx - 7, cy + i, kLogo[i], c, true);
        }
        if (reveal_.done()) {
            const float tp = easing::out_cubic(hold_.progress);
            const Rgb tc = lerp_color(palette::text_dim, palette::text_muted, tp);
            const std::string l1 = kShort;
            draw_text(f, cx - int(l1.size()) / 2, cy + 7, l1, tc);
            const std::string l2 = kInvitePair;
            draw_link(f, cx - int(l2.size()) / 2, cy + 8, l2, palette::ice_dim);
        }
    }
    bool handle(const Event&) override { return true; }
private:
    App& app_;
    Anim reveal_{0.0f, 0.7f};
    Anim hold_{0.0f, 0.35f};
};

std::unique_ptr<Screen> make_boot_screen(App& app) { return std::make_unique<BootScreen>(app); }

class FirstRunScreen : public Screen {
public:
    explicit FirstRunScreen(App& app) : app_(app) {}
    std::string id() const override { return "first-run"; }

    void on_enter() override {
        step_ = Step::Choose;
        pick_ = Pick::Token;
        buffer_.clear();
        flash_.clear();
        flash_s_ = 0.0f;
        cursor_.restart();
        cursor_.duration_s = 1.0f;
    }

    void tick(float dt) override {
        if (!cursor_.done()) cursor_.tick(dt);
        if (flash_s_ > 0.0f) {
            flash_s_ -= dt;
            if (flash_s_ <= 0.0f) flash_.clear();
        }
        if (step_ == Step::Sending && send_ && send_->done.load()) {
            result_ = send_->r;
            step_ = Step::Done;
        }
    }

    void render(Frame& f) override {
        Cell bg;
        bg.bg = palette::bg_deep;
        fill_rect(f, 0, 0, f.w(), f.h(), bg);

        const std::string inv = kDiscord;
        draw_link(f, f.w() - int(inv.size()) - 2, 1, inv, palette::ice_dim);

        const int bx = 2, bw = f.w() - 4;
        const int top = 3, bottom = f.h() - 2;
        if (bw < 40 || bottom - top < 12) {
            draw_text(f, 2, 3, "window too small for first run", palette::amber);
            return;
        }
        // Box hugs its content so the choose step is not a mostly empty frame.
        const int want = step_ == Step::Choose ? 10 : step_ == Step::Input ? 15 : 16;
        const int bh = std::min(bottom - top, want);
        draw_box(f, bx, top, bw, bh, palette::border_dim, palette::bg_surface, "first run");

        const int x = bx + 4;
        const int inner = bw - 8;

        if (step_ == Step::Choose) {
            draw_text(f, x, top + 2, "How should ICE reach you?", palette::ice, true);
            draw_text(f, x, top + 3, "Both are optional. Change either later in Settings.",
                      palette::text_muted);

            static const char* kLabel[3] = {"Token", "Webhook", "Skip"};
            static const char* kWhat[3] = {
                "claim a free name and watch on your own limit",
                "post an alert to a Discord channel",
                "watch only, no alerts",
            };
            for (int i = 0; i < 3; ++i) {
                const int y = top + 5 + i;
                const bool on = (int(pick_) == i);
                std::string what = kWhat[i];
                if ((i == 0 && !app_.config().token.empty()) ||
                    (i == 1 && !app_.config().webhook_url.empty())) {
                    what += " - saved";
                }
                draw_text(f, x, y, on ? ">" : " ", on ? palette::ice : palette::text_dim, true);
                draw_text(f, x + 2, y, kLabel[i], on ? palette::ice : palette::text_primary, on);
                draw_text_trunc(f, x + 12, y, inner - 12, what,
                                on ? palette::text_primary : palette::text_muted);
            }
        } else if (step_ == Step::Input) {
            const bool token = (pick_ == Pick::Token);
            draw_text(f, x, top + 2, token ? "Discord token" : "Discord webhook URL", palette::ice, true);
            const char* hint = token
                ? "Stored in config.json on this machine. Sent only to discord.com."
                : "Channel settings, Integrations, Webhooks, Copy Webhook URL.";
            int y = top + 3;
            for (const auto& line : wrap_text(hint, inner)) {
                if (y >= top + 6) break;
                draw_text(f, x, y++, line, palette::text_muted);
            }

            const int fy = top + 7;
            draw_box(f, bx + 3, fy, bw - 6, 3, palette::border_focus, palette::bg_raised);
            const int maxw = bw - 12;
            std::string shown = mask_secret(buffer_);
            if (int(shown.size()) > maxw) shown = shown.substr(shown.size() - maxw);
            draw_text(f, bx + 5, fy + 1, shown, palette::text_primary);
            if (!cursor_.done() || cursor_.progress < 0.5f) {
                draw_text(f, bx + 5 + int(shown.size()), fy + 1, "_", palette::ice);
            }
            if (!buffer_.empty()) {
                const std::string count = std::to_string(buffer_.size()) + " characters stored";
                draw_text_trunc(f, bx + 5, fy + 3, maxw, count, palette::text_dim);
            }
            draw_text(f, x, top + 12, "Enter save   Esc back   Ctrl+V paste", palette::text_dim);
            if (!flash_.empty()) draw_text(f, x, top + 13, flash_, palette::amber, true);
        } else if (step_ == Step::Sending) {
            draw_text(f, x, top + 2, "saving webhook and sending a test alert", palette::ice, true);
            const int dots = int(cursor_.progress * 3.0f) + 1;
            draw_text(f, x, top + 3, std::string(size_t(dots), '.'), palette::ice_dim);
        } else {
            const bool ok = result_.ok;
            std::string line = ok ? "webhook saved. test alert accepted"
                                  : "webhook saved. test alert failed: " + result_.error;
            draw_text_trunc(f, x, top + 2, inner, line, ok ? palette::green : palette::amber, true);
            draw_text(f, x, top + 4, "what it looks like in your channel:", palette::text_muted);
            draw_preview(f, bx + 4, top + 5, std::min(inner - 2, 68));
            draw_text(f, x, top + 14, "Enter continue", palette::text_dim);
        }

        const int fy = f.h() - 1;
        if (step_ == Step::Choose) {
            draw_text(f, 2, fy, "W/S move   Enter select   Esc skip", palette::text_dim);
        } else if (step_ == Step::Done) {
            draw_text(f, 2, fy, "Enter continue   Esc continue", palette::text_dim);
        }
    }

    bool handle(const Event& e) override {
        if (step_ == Step::Sending) return true;

        if (step_ == Step::Done) {
            if (e.key == Key::Enter || e.key == Key::Esc ||
                (e.key == Key::Char && (e.ch == 'q' || e.ch == 'Q'))) {
                finish();
            }
            return true;
        }

        if (step_ == Step::Input) {
            if (e.key == Key::Esc) {
                step_ = Step::Choose;
                buffer_.clear();
                flash_.clear();
                return true;
            }
            if (e.key == Key::Enter) {
                submit();
                return true;
            }
            if (e.key == Key::Backspace) {
                if (!buffer_.empty()) buffer_.pop_back();
                return true;
            }
            if (e.key == Key::Paste) {
                buffer_ += e.text;
                if (buffer_.size() > 400) buffer_.resize(400);
                return true;
            }
            if (e.key == Key::Char && uint8_t(e.ch) >= 32 && buffer_.size() < 400) {
                buffer_.push_back(e.ch);
                return true;
            }
            return true;
        }

        if (e.key == Key::Up || (e.key == Key::Char && (e.ch == 'w' || e.ch == 'W'))) {
            pick_ = Pick((int(pick_) + 2) % 3);
            return true;
        }
        if (e.key == Key::Down || (e.key == Key::Char && (e.ch == 's' || e.ch == 'S'))) {
            pick_ = Pick((int(pick_) + 1) % 3);
            return true;
        }
        if (e.key == Key::Enter) {
            if (pick_ == Pick::Skip) {
                finish();
            } else {
                step_ = Step::Input;
                // Prefill the saved value so Enter re-tests it instead of retyping.
                buffer_ = pick_ == Pick::Token ? app_.config().token : app_.config().webhook_url;
                flash_.clear();
                cursor_.restart();
            }
            return true;
        }
        if (e.key == Key::Esc) {
            finish();
            return true;
        }
        return true;
    }

private:
    enum class Step { Choose, Input, Sending, Done };
    enum class Pick { Token = 0, Webhook = 1, Skip = 2 };

    struct SendState {
        std::atomic<int> done{0};
        sniper::WebhookResult r;
    };

    void set_flash(const std::string& msg) {
        flash_ = msg;
        flash_s_ = 4.0f;
    }

    void draw_preview(Frame& f, int x, int y, int w) {
        if (w < 34) w = 34;
        draw_box(f, x, y, w, 9, palette::border_dim, palette::bg_raised);
        int row = y + 1;
        draw_link(f, x + 2, row++, "discord.gg/icereborn", palette::ice_dim);
        draw_text_trunc(f, x + 2, row++, w - 4, "Username Available - @frost", palette::ice, true);
        for (const auto& line : wrap_text(
                 "Test alert. The monitored username frost is now available on Discord.",
                 w - 4)) {
            if (row >= y + 8) break;
            draw_text_trunc(f, x + 2, row++, w - 4, line, palette::text_muted);
        }
        draw_text_trunc(f, x + 2, row++, w - 4,
                        "platform: Discord    username: @frost    status: Available",
                        palette::text_muted);
        draw_text_trunc(f, x + 2, row++, w - 4,
                        std::string("footer: ICE Reborn \xE2\x80\xA2 Username Sniper"),
                        palette::text_dim);
        draw_link(f, x + 2, row++, "button: Join ICE Reborn", palette::ice);
    }

    void finish() {
        save_cfg(app_);
        app_.screens().later_replace(make_main_menu(app_));
    }

    void submit() {
        std::string v = buffer_;
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
        size_t lead = 0;
        while (lead < v.size() && (v[lead] == ' ' || v[lead] == '\t')) ++lead;
        v = v.substr(lead);

        if (v.empty()) {
            set_flash(pick_ == Pick::Token ? "paste a token first" : "paste a webhook url first");
            return;
        }

        auto& cfg = app_.config();
        if (pick_ == Pick::Token) {
            std::string t;
            t.reserve(v.size());
            for (char c : v)
                if (c != ' ' && c != '\t' && c != '\r' && c != '\n') t += c;
            // A Discord user token is one long base64 blob; nothing inside it
            // is whitespace, so anything that remains after stripping spaces is
            // safe to store. Require a sane length so a half-pasted token is
            // caught before it's saved.
            if (t.size() < 40) {
                set_flash("that does not look like a token");
                return;
            }
            cfg.token = t;
            save_cfg(app_);
            app_.screens().later_replace(make_main_menu(app_));
            return;
        }

        std::string url;
        url.reserve(v.size());
        for (char c : v)
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n') url += c;
        url = sniper::normalize_webhook(url);
        if (!sniper::webhook_url_valid(url)) {
            set_flash("that does not look like a webhook url");
            return;
        }
        cfg.webhook_url = url;
        save_cfg(app_);

        auto st = std::make_shared<SendState>();
        send_ = st;
        step_ = Step::Sending;
        std::thread([st, url]() {
            st->r = sniper::notify_test(url);
            st->done.store(1);
        }).detach();
    }

    App& app_;
    Step step_ = Step::Choose;
    Pick pick_ = Pick::Token;
    std::string buffer_;
    std::string flash_;
    float flash_s_ = 0.0f;
    Anim cursor_{0.0f, 1.0f};
    std::shared_ptr<SendState> send_;
    sniper::WebhookResult result_;
};

std::unique_ptr<Screen> make_first_run_screen(App& app) {
    return std::make_unique<FirstRunScreen>(app);
}

class MainMenuScreen : public Screen {
public:
    explicit MainMenuScreen(App& app) : app_(app) {
        items_ = {"Start watching", "Names & platforms", "Combo names", "Settings", "Quit"};
    }
    std::string id() const override { return "menu"; }

    void on_enter() override {
        selected_ = 0;
        focus_ = 0;
        flash_.clear();
        flash_t_ = 0.0f;
    }

    void tick(float dt) override {
        if (flash_t_ > 0.0f) {
            flash_t_ -= dt;
            if (flash_t_ <= 0.0f) flash_.clear();
        }
    }

    void render(Frame& f) override {
        Cell bg;
        bg.bg = palette::bg_deep;
        fill_rect(f, 0, 0, f.w(), f.h(), bg);

        const std::string link = kDiscord;
        draw_link(f, f.w() - int(link.size()) - 2, 1, link, palette::ice_dim);

        const int top = 3;
        const int bottom = f.h() - 2;
        const int lw = 34;
        draw_box(f, 1, top, lw, bottom - top, focus_ == 0 ? palette::border_focus : palette::border_dim,
                 palette::bg_surface, "menu");
        for (size_t i = 0; i < items_.size(); ++i) {
            const int y = top + 2 + int(i);
            const bool sel = i == selected_;
            const bool focused = sel && focus_ == 0;
            if (focused) {
                Cell row;
                row.bg = palette::bg_raised;
                fill_rect(f, 2, y, lw - 2, 1, row);
            }
            const Rgb fg = sel ? palette::ice : palette::text_primary;
            draw_text_trunc(f, 4, y, lw - 6, items_[i], fg, sel);
            if (sel) {
                f.at(2, y).ch = '>';
                f.at(2, y).fg = palette::ice;
                f.at(2, y).bg = focused ? palette::bg_raised : palette::bg_surface;
            }
        }

        const int rx = lw + 3;
        const int rw = f.w() - rx - 1;
        draw_box(f, rx, top, rw, bottom - top, focus_ == 1 ? palette::border_focus : palette::border_dim,
                 palette::bg_surface, "current setup");

        const auto& cfg = app_.config();
        int y = top + 2;
        auto section = [&](const char* label) {
            if (y > top + 2) y++;
            if (y >= bottom - 1) return;
            draw_text(f, rx + 2, y, label, palette::text_dim);
            const int llen = int(std::strlen(label));
            const int line_w = rw - 5 - llen;
            if (line_w > 0) draw_hline(f, rx + 3 + llen, y, line_w, palette::border_dim, '-');
            y++;
        };
        auto kv = [&](const char* k, const std::string& v, const Rgb& vc) {
            if (y >= bottom - 1) return;
            draw_text(f, rx + 3, y, k, palette::text_muted);
            draw_text_trunc(f, rx + 16, y, rw - 18, v, vc);
            y++;
        };

        section("what");
        kv("names", cfg.names.empty() ? "not set" : join_names(cfg.names),
           cfg.names.empty() ? palette::amber : palette::ice);
        kv("platforms", cfg.platforms.empty() ? "not set" : join_platforms(cfg),
           cfg.platforms.empty() ? palette::amber : palette::text_primary);
        section("how");
        kv("interval", std::to_string(cfg.watch_interval_ms) + " ms", palette::text_primary);
        kv("claims", std::to_string(cfg.claim_attempts), palette::text_primary);
        kv("token", cfg.token.empty() ? "watch only" : "set",
           cfg.token.empty() ? palette::text_muted : palette::green);
        kv("webhook", cfg.webhook_url.empty() ? "none" : "set",
           cfg.webhook_url.empty() ? palette::text_dim : palette::green);
        {
            const sniper::ComboSpec& cs = cfg.combo;
            std::string combo;
            if (!cs.enabled) {
                combo = "off";
            } else {
                combo = std::to_string(cs.len_min);
                if (cs.len_max != cs.len_min) combo += "-" + std::to_string(cs.len_max);
                combo += " chars, ";
                combo += cs.limit == 0 ? "whole space" : std::to_string(cs.limit) + " names";
            }
            kv("combo", combo, cs.enabled ? palette::ice : palette::text_muted);
        }
        kv("ntp", cfg.ntp ? "on" : "off", cfg.ntp ? palette::green : palette::amber);
        kv("drop at", cfg.scheduled_unix_ns > 0 ? fmt_time_hms(cfg.scheduled_unix_ns) : "unset",
           cfg.scheduled_unix_ns > 0 ? palette::amber : palette::text_dim);

        {
            const int ry = bottom - 3;
            const bool have_names = !cfg.names.empty() || cfg.combo.enabled;
            const bool have_plats = !sniper::resolve_platforms(cfg).empty();
            std::string ready;
            Rgb rc = palette::green;
            if (!have_names) { ready = "add a name or turn on combo"; rc = palette::amber; }
            else if (!have_plats) { ready = "tick a platform to start"; rc = palette::amber; }
            else { ready = "press Enter to start watching"; }
            if (ry > top + 2) draw_text_trunc(f, rx + 3, ry, rw - 4, ready, rc, true);
        }

        const int fy = f.h() - 1;
        draw_text(f, 2, fy, "W/S move   A/D panel   Enter select   Esc quit", palette::text_dim);
        if (!flash_.empty()) {
            draw_text(f, std::max(2, f.w() - int(flash_.size()) - 2), fy, flash_, palette::amber, true);
        }
    }

    bool handle(const Event& e) override {
        if (e.key == Key::Up || (e.key == Key::Char && (e.ch == 'w' || e.ch == 'W'))) {
            selected_ = (selected_ + items_.size() - 1) % items_.size();
            return true;
        }
        if (e.key == Key::Down || (e.key == Key::Char && (e.ch == 's' || e.ch == 'S'))) {
            selected_ = (selected_ + 1) % items_.size();
            return true;
        }
        if (e.key == Key::Left || (e.key == Key::Char && (e.ch == 'a' || e.ch == 'A'))) {
            focus_ = 0;
            return true;
        }
        if (e.key == Key::Right || (e.key == Key::Char && (e.ch == 'd' || e.ch == 'D'))) {
            focus_ = 1;
            return true;
        }
        if (e.key == Key::Enter) {
            if (focus_ == 1) {
                app_.screens().later_push(make_targets_screen(app_));
                return true;
            }
            switch (selected_) {
                case 0: start(); break;
                case 1: app_.screens().later_push(make_targets_screen(app_)); break;
                case 2: app_.screens().later_push(make_combo_screen(app_)); break;
                case 3: app_.screens().later_push(make_settings_screen(app_)); break;
                case 4: app_.request_exit(0); break;
            }
            return true;
        }
        if (e.key == Key::Esc || (e.key == Key::Char && (e.ch == 'q' || e.ch == 'Q'))) {
            app_.request_exit(0);
            return true;
        }
        return false;
    }

    void start() {
        const auto& cfg = app_.config();
        if (cfg.names.empty() && !cfg.combo.enabled) {
            flash_ = "type a name or turn on combo";
            flash_t_ = 2.0f;
            app_.screens().later_push(make_targets_screen(app_));
            return;
        }
        if (sniper::resolve_platforms(cfg).empty()) {
            flash_ = "pick at least one platform";
            flash_t_ = 2.0f;
            app_.screens().later_push(make_targets_screen(app_));
            return;
        }
        app_.screens().later_push(make_running_screen(app_));
    }

private:
    App& app_;
    std::vector<std::string> items_;
    size_t selected_ = 0;
    int focus_ = 0;
    std::string flash_;
    float flash_t_ = 0.0f;
};

std::unique_ptr<Screen> make_main_menu(App& app) { return std::make_unique<MainMenuScreen>(app); }

class TargetsScreen : public Screen {
public:
    explicit TargetsScreen(App& app) : app_(app) {
        sniper::all_platforms(&nplatforms_);
        specs_ = sniper::all_platforms(nullptr);
    }
    std::string id() const override { return "targets"; }

    void on_enter() override {
        editing_ = false;
        buffer_.clear();
        flash_.clear();
        flash_t_ = 0.0f;
        cursor_.restart();
        cursor_.duration_s = 1.0f;
        on_names_ = true;
        prow_ = 0;
        pcol_ = 0;
    }

    void tick(float dt) override {
        if (!cursor_.done()) cursor_.tick(dt);
        if (flash_t_ > 0.0f) {
            flash_t_ -= dt;
            if (flash_t_ <= 0.0f) flash_.clear();
        }
    }

    void render(Frame& f) override {
        Cell bg;
        bg.bg = palette::bg_deep;
        fill_rect(f, 0, 0, f.w(), f.h(), bg);

        draw_text(f, 2, 1, "Names & platforms", palette::ice, true);

        const int ny = 3;
        if (on_names_) {
            Cell row;
            row.bg = palette::bg_raised;
            fill_rect(f, 2, ny, f.w() - 4, 1, row);
            f.at(2, ny).ch = '>';
            f.at(2, ny).fg = palette::ice;
            f.at(2, ny).bg = palette::bg_raised;
        }
        draw_text(f, 4, ny, "names", on_names_ ? palette::ice : palette::text_muted, on_names_);
        std::string names = editing_ ? buffer_ : join_names(app_.config().names);
        if (editing_ && cursor_.progress < 0.5f) names += "_";
        if (names.empty() && !editing_) names = "(none yet, press Enter to type)";
        draw_text_trunc(f, 12, ny, f.w() - 16, names,
                        editing_ ? palette::ice : (names.empty() ? palette::text_dim : palette::text_primary),
                        editing_);

        const int top = 5;
        const int rows = int((nplatforms_ + 1) / 2);
        const int box_h = rows + 2;
        draw_box(f, 1, top, f.w() - 2, box_h, palette::border_dim, palette::bg_surface, "platforms");

        const int col_w = (f.w() - 4) / 2;
        for (size_t i = 0; i < nplatforms_; ++i) {
            const int r = int(i / 2), c = int(i % 2);
            const int x = 2 + c * col_w;
            const int y = top + 1 + r;
            const bool sel = !on_names_ && r == prow_ && c == pcol_;
            const bool on = app_.config().wants(specs_[i].id);
            const bool na = specs_[i].kind == sniper::ProbeKind::Unsupported;

            if (sel) {
                Cell row;
                row.bg = palette::bg_raised;
                fill_rect(f, x, y, col_w, 1, row);
            }
            const std::string box = na ? "[n/a] " : (on ? "[x] " : "[ ] ");
            const std::string label = box + specs_[i].label;
            const Rgb fg = na ? palette::text_dim
                              : (sel ? palette::ice : (on ? palette::text_primary : palette::text_muted));
            draw_text_trunc(f, x + 2, y, col_w - 4, label, fg, sel || on);
            if (sel) {
                f.at(x, y).ch = '>';
                f.at(x, y).fg = palette::ice;
                f.at(x, y).bg = palette::bg_raised;
            }
        }

        const int note_y = top + box_h + 1;
        if (!on_names_) {
            const auto& sp = specs_[size_t(prow_) * 2 + size_t(pcol_)];
            const std::string what = (sp.note && *sp.note) ? sp.note
                                     : sp.can_claim ? "can claim" : "watch only";
            draw_text_trunc(f, 3, note_y, f.w() - 6, std::string(sp.label) + ": " + what,
                            palette::text_muted);
        } else {
            draw_text_trunc(f, 3, note_y, f.w() - 6,
                            "names are shared across every ticked platform", palette::text_dim);
        }

        const int fy = f.h() - 1;
        if (editing_) {
            draw_text(f, 2, fy, "Enter save   Esc cancel   Backspace delete   Ctrl+V paste", palette::text_dim);
        } else if (on_names_) {
            draw_text(f, 2, fy, "Enter edit names   S down to platforms   Esc back", palette::text_dim);
        } else {
            draw_text(f, 2, fy, "W/S move   A/D column   Space toggle   Esc back", palette::text_dim);
        }
        if (!flash_.empty()) {
            draw_text(f, std::max(2, f.w() - int(flash_.size()) - 2), fy, flash_, flash_color_, true);
        }
    }

    bool handle(const Event& e) override {
        if (editing_) {
            if (e.key == Key::Esc) { editing_ = false; buffer_.clear(); return true; }
            if (e.key == Key::Enter) {
                split_names(buffer_, &app_.config().names);
                editing_ = false;
                save_cfg(app_);
                set_flash("saved");
                return true;
            }
            if (e.key == Key::Backspace) { if (!buffer_.empty()) buffer_.pop_back(); return true; }
            if (e.key == Key::Paste) { buffer_ += e.text; return true; }
            if (e.key == Key::Char) { buffer_.push_back(e.ch); return true; }
            return true;
        }

        const int rows = int((nplatforms_ + 1) / 2);
        if (e.key == Key::Up || (e.key == Key::Char && (e.ch == 'w' || e.ch == 'W'))) {
            if (on_names_) return true;
            if (prow_ == 0) { on_names_ = true; return true; }
            prow_--;
            clamp_col();
            return true;
        }
        if (e.key == Key::Down || (e.key == Key::Char && (e.ch == 's' || e.ch == 'S'))) {
            if (on_names_) { on_names_ = false; prow_ = 0; clamp_col(); return true; }
            if (prow_ + 1 < rows) prow_++;
            clamp_col();
            return true;
        }
        if (e.key == Key::Left || (e.key == Key::Char && (e.ch == 'a' || e.ch == 'A'))) {
            if (!on_names_ && pcol_ > 0) pcol_ = 0;
            return true;
        }
        if (e.key == Key::Right || (e.key == Key::Char && (e.ch == 'd' || e.ch == 'D'))) {
            if (!on_names_ && pcol_ < 1) { pcol_ = 1; clamp_col(); }
            return true;
        }
        if (e.key == Key::Char && e.ch == ' ') {
            if (!on_names_) toggle();
            return true;
        }
        if (e.key == Key::Enter) {
            if (on_names_) {
                editing_ = true;
                buffer_ = join_names(app_.config().names);
                cursor_.restart();
            } else {
                toggle();
            }
            return true;
        }
        if (e.key == Key::Esc || (e.key == Key::Char && (e.ch == 'q' || e.ch == 'Q'))) {
            app_.screens().later_pop();
            return true;
        }
        return false;
    }

private:
    void clamp_col() {
        const size_t idx = size_t(prow_) * 2 + size_t(pcol_);
        if (idx >= nplatforms_) pcol_ = 0;
    }

    void toggle() {
        const auto& sp = specs_[size_t(prow_) * 2 + size_t(pcol_)];
        if (sp.kind == sniper::ProbeKind::Unsupported) {
            set_flash("rednote has no public name lookup");
            return;
        }
        auto& cfg = app_.config();
        if (cfg.wants(sp.id)) {
            cfg.platforms.erase(std::remove(cfg.platforms.begin(), cfg.platforms.end(), sp.id),
                                cfg.platforms.end());
        } else {
            cfg.platforms.push_back(sp.id);
        }
        canonicalise_platforms(cfg);
        save_cfg(app_);
    }

    void set_flash(const std::string& s) { flash_ = s; flash_t_ = 1.6f; }

    App& app_;
    const sniper::PlatformSpec* specs_ = nullptr;
    size_t nplatforms_ = 0;
    bool on_names_ = true;
    int prow_ = 0, pcol_ = 0;
    bool editing_ = false;
    std::string buffer_;
    std::string flash_;
    Rgb flash_color_ = palette::amber;
    float flash_t_ = 0.0f;
    Anim cursor_{0.0f, 1.0f};
};

std::unique_ptr<Screen> make_targets_screen(App& app) {
    return std::make_unique<TargetsScreen>(app);
}

// Combo search: walk every name of length len_min..len_max over a charset,
// optionally capped at `limit` names (0 = the whole space, i.e. infinite)
// starting at `offset`. The right pane previews the stream and scrolls.
class ComboScreen : public Screen {
public:
    explicit ComboScreen(App& app) : app_(app) {
        labels_ = {"enable", "min length", "max length", "charset", "prefix", "suffix",
                   "how many", "start at"};
    }
    std::string id() const override { return "combo"; }

    void on_enter() override {
        editing_ = false;
        buffer_.clear();
        flash_.clear();
        flash_t_ = 0.0f;
        cursor_.restart();
        cursor_.duration_s = 1.0f;
        preview_scroll_ = 0;
    }

    void tick(float dt) override {
        if (!cursor_.done()) cursor_.tick(dt);
        if (flash_t_ > 0.0f) {
            flash_t_ -= dt;
            if (flash_t_ <= 0.0f) flash_.clear();
        }
    }

    void render(Frame& f) override {
        Cell bg;
        bg.bg = palette::bg_deep;
        fill_rect(f, 0, 0, f.w(), f.h(), bg);

        draw_text(f, 2, 1, "Combo names", palette::ice, true);

        static const char* kHints[] = {
            "Build names from every combination of the charset below. Turn it on, pick lengths and how many to check, then start.",
            "Shortest name length. 2 gives names like aa, ab, ac ...",
            "Longest name length. Set it equal to min length for a single length (2 and 2 = every 2-letter name).",
            "Characters to combine. Lowercase a-z plus 0-9 and _ is the Discord safe default.",
            "Text put in front of every generated name. Usually empty.",
            "Text put after every generated name. Usually empty.",
            "How many names to check this run. 0 means the whole space (an endless run on large lengths).",
            "Skip this many names before starting. Use it to resume an interrupted run.",
        };

        const int top = 3;
        const int bottom = f.h() - 2;
        const int box_h = bottom - top;
        const int lw = std::min(52, std::max(34, f.w() - 30));
        draw_box(f, 1, top, lw, box_h, palette::border_dim, palette::bg_surface, "combo");

        const int value_x = 18;
        const int value_w = lw - value_x - 1;

        int y = top + 2;
        for (size_t i = 0; i < labels_.size(); ++i) {
            const bool sel = i == field_;
            const bool edit = sel && editing_;
            if (y >= bottom - 1) break;

            if (sel) {
                Cell row;
                row.bg = palette::bg_raised;
                fill_rect(f, 2, y, lw - 2, 1, row);
            }
            draw_text(f, 4, y, labels_[i], sel ? palette::ice : palette::text_muted, sel);

            std::string val = edit ? buffer_ : value_of(i);
            if (edit && cursor_.progress < 0.5f) val += "_";
            draw_text_trunc(f, value_x, y, value_w, val,
                            edit ? palette::ice : (sel ? palette::text_primary : palette::text_muted),
                            sel);
            if (sel) {
                f.at(2, y).ch = '>';
                f.at(2, y).fg = palette::ice;
                f.at(2, y).bg = palette::bg_raised;
            }
            y++;
        }
        // Action row
        {
            const size_t i = labels_.size();
            const bool sel = i == field_;
            if (sel) {
                Cell row;
                row.bg = palette::bg_raised;
                fill_rect(f, 2, y, lw - 2, 1, row);
            }
            draw_text(f, 4, y, "start checking", sel ? palette::ice : palette::text_primary, true);
            if (sel) {
                f.at(2, y).ch = '>';
                f.at(2, y).fg = palette::ice;
                f.at(2, y).bg = palette::bg_raised;
            }
        }

        const int rx = lw + 3;
        const int rw = f.w() - rx - 1;
        draw_box(f, rx, top, rw, box_h, palette::border_dim, palette::bg_surface, "preview");

        // Preview uses an enabled copy so names show even before it is switched on.
        sniper::ComboSpec spec = app_.config().combo;
        spec.enabled = true;
        sniper::NameStream stream(spec);
        const uint64_t total = stream.total();
        const bool endless = total >= 1000000000000ULL;

        int ry = top + 2;
        {
            std::string count = endless ? "huge (" + std::to_string(total) + ")"
                                        : std::to_string(total);
            draw_text_trunc(f, rx + 2, ry++, rw - 4,
                            "total " + count + (app_.config().combo.enabled ? "" : "  (combo is off)"),
                            palette::text_muted);
            if (app_.config().combo.limit > 0) {
                draw_text_trunc(f, rx + 2, ry++, rw - 4,
                                "this run checks " + std::to_string(stream.total()) + " names",
                                palette::text_muted);
            }
            draw_hline(f, rx + 2, ry++, rw - 4, palette::border_dim, '-');
        }

        const int list_h = bottom - ry - 6;
        const uint64_t base = stream.offset();
        if (stream.empty()) {
            draw_text(f, rx + 2, ry, "no names: check the charset and lengths", palette::amber);
        } else {
            if (preview_scroll_ > 0) {
                const uint64_t done = uint64_t(preview_scroll_);
                if (done > total) preview_scroll_ = int(std::min<uint64_t>(total, uint64_t(1 << 30)));
            }
            int shown = 0;
            for (int i = 0; i < list_h; ++i) {
                const uint64_t idx = base + uint64_t(preview_scroll_) + uint64_t(i);
                std::string name;
                if (!stream.at(idx, &name)) break;
                char num[32];
                std::snprintf(num, sizeof num, "%6llu  ", (unsigned long long)(idx - base + 1));
                draw_text(f, rx + 2, ry + i, num, palette::text_dim);
                draw_text_trunc(f, rx + 11, ry + i, rw - 13, name, palette::ice, i == 0);
                shown++;
            }
            if (shown == 0 && preview_scroll_ > 0) {
                preview_scroll_ = 0;
            }
        }

        // Hint for the selected row, wrapped into the space under the preview.
        {
            const char* hint = field_ < labels_.size()
                ? kHints[field_]
                : "Start a combo run: every generated name is checked on each selected platform.";
            int hy = bottom - 6;
            for (const auto& line : wrap_text(hint, rw - 6)) {
                if (hy >= bottom - 2) break;
                draw_text_trunc(f, rx + 2, hy++, rw - 4, line, palette::text_dim);
            }
            draw_text_trunc(f, rx + 2, bottom - 2, rw - 4,
                            "PgUp/PgDn scroll   row " + std::to_string(preview_scroll_ + 1),
                            palette::text_muted);
        }

        const int fy = f.h() - 1;
        if (editing_) {
            draw_text(f, 2, fy, "Enter commit   Esc cancel   Backspace delete   Ctrl+V paste",
                      palette::text_dim);
        } else {
            draw_text(f, 2, fy, "W/S move   A/D adjust   Enter edit/toggle   R start   Esc back",
                      palette::text_dim);
        }
        if (!flash_.empty()) {
            draw_text(f, std::max(2, f.w() - int(flash_.size()) - 2), fy, flash_, palette::amber, true);
        }
    }

    bool handle(const Event& e) override {
        if (editing_) {
            if (e.key == Key::Esc) { editing_ = false; buffer_.clear(); return true; }
            if (e.key == Key::Enter) { commit(buffer_); editing_ = false; buffer_.clear(); return true; }
            if (e.key == Key::Backspace) { if (!buffer_.empty()) buffer_.pop_back(); return true; }
            if (e.key == Key::Paste) { buffer_ += e.text; return true; }
            if (e.key == Key::Char && uint8_t(e.ch) >= 32) { buffer_.push_back(e.ch); return true; }
            return true;
        }
        const size_t nrows = labels_.size();
        if (e.key == Key::Up || (e.key == Key::Char && (e.ch == 'w' || e.ch == 'W'))) {
            field_ = (field_ + nrows - 1) % (nrows + 1);
            return true;
        }
        if (e.key == Key::Down || (e.key == Key::Char && (e.ch == 's' || e.ch == 'S'))) {
            field_ = (field_ + 1) % (nrows + 1);
            return true;
        }
        if (e.key == Key::Left || (e.key == Key::Char && (e.ch == 'a' || e.ch == 'A'))) {
            adjust(-1);
            return true;
        }
        if (e.key == Key::Right || (e.key == Key::Char && (e.ch == 'd' || e.ch == 'D'))) {
            adjust(+1);
            return true;
        }
        if (e.key == Key::PageUp || (e.key == Key::Char && (e.ch == 'k' || e.ch == 'K'))) {
            preview_scroll_ = std::max(0, preview_scroll_ - 10);
            return true;
        }
        if (e.key == Key::PageDown || (e.key == Key::Char && (e.ch == 'j' || e.ch == 'J'))) {
            preview_scroll_ += 10;
            return true;
        }
        if (e.key == Key::Home) { preview_scroll_ = 0; return true; }
        if (e.key == Key::Enter) {
            if (field_ >= nrows) { start(); return true; }
            if (field_ == 0) { adjust(+1); return true; }
            if (field_ == 3 || field_ == 4 || field_ == 5) {
                editing_ = true;
                buffer_ = value_of(field_);
                cursor_.restart();
                return true;
            }
            if (field_ == 6 || field_ == 7) {
                editing_ = true;
                buffer_ = value_of(field_);
                cursor_.restart();
                return true;
            }
            if (field_ == 1 || field_ == 2) {
                editing_ = true;
                buffer_ = value_of(field_);
                cursor_.restart();
                return true;
            }
            return true;
        }
        if (e.key == Key::Char && (e.ch == 'r' || e.ch == 'R')) { start(); return true; }
        if (e.key == Key::Esc || (e.key == Key::Char && (e.ch == 'q' || e.ch == 'Q'))) {
            app_.screens().later_pop();
            return true;
        }
        return false;
    }

private:
    std::string value_of(size_t i) const {
        const auto& c = app_.config().combo;
        switch (i) {
            case 0: return c.enabled ? "on" : "off";
            case 1: return std::to_string(c.len_min);
            case 2: return std::to_string(c.len_max);
            case 3: return c.charset;
            case 4: return c.prefix.empty() ? "(none)" : c.prefix;
            case 5: return c.suffix.empty() ? "(none)" : c.suffix;
            case 6: return c.limit == 0 ? "0 (whole space)" : std::to_string(c.limit);
            case 7: return std::to_string(c.offset);
        }
        return {};
    }

    void commit(const std::string& v) {
        auto& c = app_.config().combo;
        if (field_ == 1 || field_ == 2) {
            const int n = std::clamp(std::atoi(v.c_str()), 1, 8);
            if (field_ == 1) {
                c.len_min = n;
                if (c.len_max < c.len_min) c.len_max = c.len_min;
            } else {
                c.len_max = n;
                if (c.len_min > c.len_max) c.len_min = c.len_max;
            }
            save_cfg(app_);
            set_flash("saved");
            return;
        }
        if (field_ == 3) {
            std::string s;
            for (char ch : v) {
                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') s.push_back(ch);
            }
            if (s.empty()) { set_flash("charset cannot be empty"); return; }
            c.charset = s;
            save_cfg(app_);
            set_flash("saved");
            return;
        }
        if (field_ == 4) { c.prefix = v; save_cfg(app_); set_flash("saved"); return; }
        if (field_ == 5) { c.suffix = v; save_cfg(app_); set_flash("saved"); return; }
        if (field_ == 6) {
            c.limit = uint64_t(std::strtoull(v.c_str(), nullptr, 10));
            save_cfg(app_);
            set_flash(c.limit == 0 ? "whole space" : "saved");
            return;
        }
        if (field_ == 7) {
            c.offset = uint64_t(std::strtoull(v.c_str(), nullptr, 10));
            save_cfg(app_);
            set_flash("saved");
            return;
        }
        set_flash("saved");
    }

    void adjust(int dir) {
        auto& c = app_.config().combo;
        const size_t nrows = labels_.size();
        if (field_ >= nrows) return;
        switch (field_) {
            case 0: c.enabled = !c.enabled; break;
            case 1: c.len_min = std::clamp(c.len_min + dir, 1, 8);
                    if (c.len_max < c.len_min) c.len_max = c.len_min; break;
            case 2: c.len_max = std::clamp(c.len_max + dir, 1, 8);
                    if (c.len_min > c.len_max) c.len_min = c.len_max; break;
            case 6:
                if (dir > 0) c.limit = c.limit == 0 ? 1 : c.limit * 10;
                else c.limit = c.limit <= 1 ? 0 : c.limit / 10;
                break;
            case 7:
                c.offset = (dir > 0) ? c.offset + 1 : (c.offset > 0 ? c.offset - 1 : 0);
                break;
            default: return;
        }
        save_cfg(app_);
        set_flash("saved");
    }

    void start() {
        auto& c = app_.config().combo;
        if (c.charset.empty()) { set_flash("charset is empty"); return; }
        if (c.len_max < c.len_min) std::swap(c.len_min, c.len_max);
        c.enabled = true;
        sniper::NameStream stream(app_.config().combo);
        if (stream.empty()) { set_flash("nothing to check"); return; }
        if (sniper::resolve_platforms(app_.config()).empty()) {
            set_flash("pick a platform first");
            app_.screens().later_push(make_targets_screen(app_));
            return;
        }
        save_cfg(app_);
        app_.screens().later_push(make_running_screen(app_));
    }

    void set_flash(const std::string& s) {
        flash_ = s;
        flash_t_ = 1.6f;
    }

    App& app_;
    std::vector<std::string> labels_;
    size_t field_ = 0;
    bool editing_ = false;
    std::string buffer_;
    std::string flash_;
    float flash_t_ = 0.0f;
    int preview_scroll_ = 0;
    Anim cursor_{0.0f, 1.0f};
};

std::unique_ptr<Screen> make_combo_screen(App& app) {
    return std::make_unique<ComboScreen>(app);
}

class SettingsScreen : public Screen {
public:
    explicit SettingsScreen(App& app) : app_(app) {
        labels_ = {
            "interval ms", "claim attempts", "claim retry ms", "token",
            "webhook", "ntp", "drop time ns",
        };
    }
    std::string id() const override { return "settings"; }

    void on_enter() override {
        editing_ = false;
        buffer_.clear();
        flash_.clear();
        flash_t_ = 0.0f;
        cursor_.restart();
        cursor_.duration_s = 1.0f;
    }

    void tick(float dt) override {
        if (!cursor_.done()) cursor_.tick(dt);
        if (flash_t_ > 0.0f) {
            flash_t_ -= dt;
            if (flash_t_ <= 0.0f) flash_.clear();
        }
    }

    void render(Frame& f) override {
        Cell bg;
        bg.bg = palette::bg_deep;
        fill_rect(f, 0, 0, f.w(), f.h(), bg);

        draw_text(f, 2, 1, "Settings", palette::ice, true);

        static const char* kHints[] = {
            "Milliseconds between checks. 60000 stays inside the anonymous rate limit.",
            "Tries before giving up on a free name. 8 covers a lost race.",
            "Milliseconds between claim tries. 200 spaces a burst.",
            "Discord user token. Enables claiming. Empty means watch only.",
            "Discord webhook URL. Alerts post here. Empty turns alerts off.",
            "Sync the clock over SNTP before a scheduled drop.",
            "Release time in unix nanoseconds. 0 turns it off.",
        };

        const int top = 3;
        const int bottom = f.h() - 2;
        const int box_h = bottom - top;
        const int lw = std::min(46, std::max(30, f.w() - 34));
        draw_box(f, 1, top, lw, box_h, palette::border_dim, palette::bg_surface, "fields");

        const int value_x = 20;
        const int value_w = lw - value_x - 1;

        int y = top + 2;
        for (size_t i = 0; i < labels_.size(); ++i) {
            const bool sel = i == field_;
            const bool edit = sel && editing_;
            if (y >= bottom - 1) break;

            if (sel) {
                Cell row;
                row.bg = palette::bg_raised;
                fill_rect(f, 2, y, lw - 2, 1, row);
            }
            draw_text(f, 4, y, labels_[i], sel ? palette::ice : palette::text_muted, sel);

            const bool secret = (i == 3 || i == 4);
            std::string val = edit ? buffer_ : value_of(i);
            if (secret && !val.empty()) val = mask_secret(val);
            if (val.empty()) val = "not set";
            if (edit && cursor_.progress < 0.5f) val += "_";
            draw_text_trunc(f, value_x, y, value_w, val,
                            edit ? palette::ice : (sel ? palette::text_primary : palette::text_muted), sel);
            if (sel) {
                f.at(2, y).ch = '>';
                f.at(2, y).fg = palette::ice;
                f.at(2, y).bg = palette::bg_raised;
            }
            y++;
        }

        const int rx = lw + 3;
        const int rw = f.w() - rx - 1;
        draw_box(f, rx, top, rw, box_h, palette::border_dim, palette::bg_surface, labels_[field_].c_str());

        const int text_w = rw - 6;
        const auto lines = wrap_text(kHints[field_], text_w);
        int ry = top + 2;
        for (const auto& line : lines) {
            if (ry >= bottom - 5) break;
            draw_text(f, rx + 3, ry, line, palette::text_primary);
            ry++;
        }

        if (field_ == 3 || field_ == 4) {
            const auto& c = app_.config();
            const std::string& v = (field_ == 3) ? c.token : c.webhook_url;
            const std::string note = v.empty()
                ? std::string("not set")
                : std::to_string(v.size()) + " characters stored (shown as " +
                      mask_secret(v).substr(0, std::min<size_t>(v.size(), 12)) + ")";
            if (ry < bottom - 6) draw_text_trunc(f, rx + 3, ry++, rw - 6, note, palette::text_muted);
        }

        ry = bottom - 4;
        draw_hline(f, rx + 2, ry, rw - 4, palette::border_dim, '-');
        draw_link(f, rx + 3, ry + 1, kDiscord, palette::ice_dim);
        draw_link(f, rx + 3, ry + 2, kLink, palette::text_dim);

        const int fy = f.h() - 1;
        if (editing_) {
            draw_text(f, 2, fy, "Enter commit   Esc cancel   Backspace delete   Ctrl+V paste", palette::text_dim);
        } else {
            draw_text(f, 2, fy, "W/S move   A/D adjust   Enter edit   Esc back", palette::text_dim);
        }
        if (!flash_.empty()) {
            draw_text(f, std::max(2, f.w() - int(flash_.size()) - 2), fy, flash_, flash_color_, true);
        }
    }

    bool handle(const Event& e) override {
        if (editing_) {
            if (e.key == Key::Esc) { editing_ = false; buffer_.clear(); return true; }
            if (e.key == Key::Enter) {
                commit(buffer_);
                editing_ = false;
                buffer_.clear();
                return true;
            }
            if (e.key == Key::Backspace) { if (!buffer_.empty()) buffer_.pop_back(); return true; }
            if (e.key == Key::Paste) { buffer_ += e.text; return true; }
            if (e.key == Key::Char) { buffer_.push_back(e.ch); return true; }
            return true;
        }
        if (e.key == Key::Up || (e.key == Key::Char && (e.ch == 'w' || e.ch == 'W'))) {
            field_ = (field_ + labels_.size() - 1) % labels_.size();
            return true;
        }
        if (e.key == Key::Down || (e.key == Key::Char && (e.ch == 's' || e.ch == 'S'))) {
            field_ = (field_ + 1) % labels_.size();
            return true;
        }
        if (e.key == Key::Left || (e.key == Key::Char && (e.ch == 'a' || e.ch == 'A'))) {
            adjust(-1);
            return true;
        }
        if (e.key == Key::Right || (e.key == Key::Char && (e.ch == 'd' || e.ch == 'D'))) {
            adjust(+1);
            return true;
        }
        if (e.key == Key::Enter) {
            if (field_ == 5) { adjust(+1); return true; }
            editing_ = true;
            buffer_ = value_of(field_);
            cursor_.restart();
            return true;
        }
        if (e.key == Key::Esc || (e.key == Key::Char && (e.ch == 'q' || e.ch == 'Q'))) {
            app_.screens().later_pop();
            return true;
        }
        return false;
    }

private:
    std::string value_of(size_t i) const {
        const auto& c = app_.config();
        switch (i) {
            case 0: return std::to_string(c.watch_interval_ms);
            case 1: return std::to_string(c.claim_attempts);
            case 2: return std::to_string(c.claim_retry_ms);
            case 3: return c.token;
            case 4: return c.webhook_url;
            case 5: return c.ntp ? "on" : "off";
            case 6: return std::to_string(c.scheduled_unix_ns);
        }
        return {};
    }

    void commit(const std::string& v) {
        auto& c = app_.config();
        switch (field_) {
            case 0: c.watch_interval_ms = std::max(250, std::atoi(v.c_str())); break;
            case 1: c.claim_attempts = std::max(1, std::atoi(v.c_str())); break;
            case 2: c.claim_retry_ms = std::max(0, std::atoi(v.c_str())); break;
            case 3: {
                std::string t = v;
                while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
                c.token = t;
                break;
            }
            case 4: {
                const std::string u = sniper::normalize_webhook(v);
                if (!u.empty() && !sniper::webhook_url_valid(u)) {
                    set_flash("not a webhook url", palette::amber);
                    return;
                }
                c.webhook_url = u;
                break;
            }
            case 6: c.scheduled_unix_ns = std::max<long long>(0, std::atoll(v.c_str())); break;
            default: return;
        }
        save_cfg(app_);
        set_flash("saved");
    }

    void adjust(int dir) {
        auto& c = app_.config();
        switch (field_) {
            case 0: c.watch_interval_ms = std::clamp(c.watch_interval_ms + dir * 5000, 5000, 3600000); break;
            case 1: c.claim_attempts = std::clamp(c.claim_attempts + dir, 1, 64); break;
            case 2: c.claim_retry_ms = std::clamp(c.claim_retry_ms + dir * 50, 0, 5000); break;
            case 5: c.ntp = !c.ntp; break;
            default: return;
        }
        save_cfg(app_);
    }

    void set_flash(const std::string& s, const Rgb& color = palette::green) {
        flash_ = s;
        flash_color_ = color;
        flash_t_ = 1.6f;
    }

    App& app_;
    std::vector<std::string> labels_;
    size_t field_ = 0;
    bool editing_ = false;
    std::string buffer_;
    std::string flash_;
    Rgb flash_color_ = palette::green;
    float flash_t_ = 0.0f;
    Anim cursor_{0.0f, 1.0f};
};

std::unique_ptr<Screen> make_settings_screen(App& app) {
    return std::make_unique<SettingsScreen>(app);
}

// Runs against name[0], then name[1], ... and once a name is taken it moves
// to the next one, so sniper boxes are drained in order and nothing is
// re-probed after a claim or a hit. index == names.size() means the whole
// list is drained.
struct RunState {
    sniper::Config cfg;
    sniper::NameStream combo; // owns whether combo mode is on and its cursor

    std::atomic<bool> stop{false};
    std::atomic<bool> pause{false};
    std::atomic<int> mode{0}; // 0 names list, 1 combo

    struct Line { std::string text; Rgb color; };
    std::mutex log_mu;
    std::vector<Line> log;

    struct Job {
        std::string platform;
        std::string name;
    };
    // queue of (platform, name) to probe; the stream controller pulls from it
    std::vector<Job> queue;
    std::mutex queue_mu;
    size_t queue_head = 0;

    // hits and claims, newest first
    struct Hit { std::string platform; std::string name; std::string when; };
    std::mutex hits_mu;
    std::vector<Hit> hits;

    int width = 0, height = 0;
    int scroll = 0;        // rows scrolled up in the hits list
    int log_scroll = 0;    // rows scrolled up in the log

    void push(const std::string& s, const Rgb& c) {
        std::lock_guard<std::mutex> lk(log_mu);
        log.push_back({s, c});
        if (log.size() > 600) log.erase(log.begin(), log.begin() + 150);
    }
    void add_hit(const std::string& platform, const std::string& name) {
        std::lock_guard<std::mutex> lk(hits_mu);
        hits.push_back({platform, name, fmt_stamp(std::time(nullptr))});
        if (hits.size() > 1000) hits.erase(hits.begin(), hits.begin() + 500);
    }
};

// One worker walks the shared queue: grab the next (platform, name), probe it,
// log the result, and when it's free try to claim. Claimed names move to the
// hits list; taken names just advance. The combo cursor feeds fresh names when
// the queue runs dry.
void run_worker(const std::shared_ptr<RunState>& st, sniper::Clock clk) {
    while (!st->stop.load(std::memory_order_relaxed)) {
        if (st->pause.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            continue;
        }

        RunState::Job j;
        {
            std::lock_guard<std::mutex> lk(st->queue_mu);
            if (st->queue_head > 512) {
                st->queue.erase(st->queue.begin(), st->queue.begin() + std::ptrdiff_t(st->queue_head));
                st->queue_head = 0;
            }
            if (st->queue_head >= st->queue.size()) {
                // feed from the combo stream if enabled
                if (st->mode.load(std::memory_order_relaxed) == 1 && !st->combo.empty()) {
                    std::string name;
                    if (st->combo.at(st->combo.offset(), &name)) {
                        for (const auto& p : sniper::resolve_platforms(st->cfg)) {
                            st->queue.push_back({p, name});
                        }
                        st->combo.skip(1);
                    }
                }
                if (st->queue_head >= st->queue.size()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    continue;
                }
            }
            j = st->queue[st->queue_head++];
        }

        auto p = sniper::make_platform(st->cfg, j.platform);
        if (!p) {
            st->push("[" + j.platform + "] " + j.name + " no probe", palette::red);
            continue;
        }

        std::string err;
        if (!p->init(&err)) {
            st->push("[" + j.platform + "] " + j.name + " init: " + err, palette::red);
            continue;
        }

        if (st->cfg.scheduled_unix_ns > 0) {
            p->warm();
            clk.sleep_until_unix(st->cfg.scheduled_unix_ns, 3000);
            if (st->stop.load(std::memory_order_relaxed)) return;
        }

        err.clear();
        const sniper::Availability a = p->probe(j.name, &err);

        if (a == sniper::Availability::Free) {
            st->push("[" + j.platform + "] " + j.name + " free", palette::green);
            sniper::notify(st->cfg, "free", j.name, j.platform);
            if (st->cfg.claim_on_free && p->can_claim()) {
                bool claimed = false;
                for (int i = 0; i < st->cfg.claim_attempts && !st->stop.load(std::memory_order_relaxed); ++i) {
                    err.clear();
                    if (p->claim(j.name, &err)) {
                        claimed = true;
                        break;
                    }
                    st->push("[" + j.platform + "] " + j.name + " claim " +
                             std::to_string(i + 1) + ": " + err, palette::amber);
                    std::this_thread::sleep_for(std::chrono::milliseconds(st->cfg.claim_retry_ms));
                }
                if (claimed) {
                    st->push("[" + j.platform + "] " + j.name + " claimed", palette::green);
                    sniper::notify(st->cfg, "claimed", j.name, j.platform);
                    st->add_hit(j.platform, j.name);
                } else {
                    st->push("[" + j.platform + "] " + j.name + " claim exhausted", palette::amber);
                }
            }
        } else if (a == sniper::Availability::Taken) {
            // silent drain of taken names
        } else if (a == sniper::Availability::Blocked) {
            if (!err.empty()) st->push("[" + j.platform + "] " + j.name + " " + err, palette::amber);
        } else if (!err.empty()) {
            st->push("[" + j.platform + "] " + j.name + " " + err, palette::amber);
        }
    }
}

class RunningScreen : public Screen {
public:
    explicit RunningScreen(App& app) : app_(app), st_(std::make_shared<RunState>()) {
        st_->cfg = app_.config();
        st_->combo = sniper::NameStream(st_->cfg.combo);
        st_->mode.store(st_->cfg.combo.enabled ? 1 : 0, std::memory_order_relaxed);
    }
    ~RunningScreen() override { st_->stop.store(true); }

    std::string id() const override { return "running"; }

    void on_enter() override {
        sniper::Clock base;
        std::string err;
        if (st_->cfg.ntp) {
            const int64_t off = sniper::sntp_offset_ns(st_->cfg.ntp_host, 1500, &err);
            if (off != 0) {
                base.set_offset_ns(off);
                st_->push("clock synced (" + std::to_string(off / 1000000LL) + " ms)", palette::text_dim);
            } else {
                st_->push("ntp failed: " + err + " (local clock)", palette::amber);
            }
        }
        st_->queue.clear();
        st_->queue_head = 0;
        if (st_->mode.load(std::memory_order_relaxed) == 0) {
            const auto platforms = sniper::resolve_platforms(st_->cfg);
            for (const auto& p : platforms) {
                for (const auto& n : st_->cfg.names) {
                    st_->queue.push_back({p, n});
                }
            }
        }
        for (int i = 0; i < 4; ++i) {
            std::thread([st = st_, base]() { run_worker(st, base); }).detach();
        }
    }

    void tick(float dt) override {
        (void)dt;
        std::lock_guard<std::mutex> lk(st_->log_mu);
        lines_ = st_->log;
        std::lock_guard<std::mutex> hk(st_->hits_mu);
        hits_ = st_->hits;
    }

    void render(Frame& f) override {
        Cell bg;
        bg.bg = palette::bg_deep;
        fill_rect(f, 0, 0, f.w(), f.h(), bg);

        const bool combo = st_->mode.load(std::memory_order_relaxed) == 1;
        draw_text(f, 2, 1, "Running", palette::ice, true);
        if (combo) {
            const std::string total = st_->combo.total() >= 1000000000000ULL
                                          ? std::string("endless")
                                          : std::to_string(st_->combo.total());
            const bool finished = st_->combo.done() >= st_->combo.total();
            draw_text(f, 12, 1, "combo " + std::to_string(st_->combo.done()) + "/" + total,
                      finished ? palette::green : palette::text_muted);
        } else {
            draw_text(f, 12, 1, std::to_string(st_->queue.size()) + " checks", palette::text_muted);
        }
        if (st_->pause.load(std::memory_order_relaxed)) {
            draw_text(f, 24, 1, "paused", palette::amber, true);
        } else if (combo && st_->combo.done() >= st_->combo.total()) {
            draw_text(f, 24, 1, "done", palette::green, true);
        } else {
            draw_text(f, 24, 1, "live", palette::green);
        }

        const int top = 3;
        const int bottom = f.h() - 2;
        const int lw = std::max(26, f.w() / 2 - 4);

        draw_box(f, 1, top, lw, bottom - top, palette::border_dim, palette::bg_surface,
                 combo ? "hits" : "targets");

        // Hits and claims, newest first, scrollable. Taken names advance the
        // stream silently so the list only holds things worth reading.
        const int visible_rows = bottom - top - 3;
        const int total_rows = int(hits_.size());
        if (st_->scroll < 0) st_->scroll = 0;
        if (total_rows > visible_rows && st_->scroll > total_rows - visible_rows) {
            st_->scroll = total_rows - visible_rows;
        }
        const int start = st_->scroll;
        for (int i = 0; i < visible_rows; ++i) {
            const int src = total_rows - 1 - (start + i);
            if (src < 0) break;
            const int y = top + 2 + i;
            const auto& h = hits_[src];
            const int sw = 10;
            const std::string label = "[" + h.platform + "] " + h.name;
            draw_text_trunc(f, 3, y, lw - 4 - sw, label, palette::ice, true);
            draw_text_trunc(f, lw - 2 - sw, y, sw, h.when.substr(11, 8), palette::text_dim);
        }
        if (total_rows > visible_rows) {
            draw_text(f, 3, bottom - 2,
                      "scroll W/S PgUp/PgDn   " + std::to_string(total_rows - visible_rows) + " hidden",
                      palette::text_dim);
        }

        const int rx = lw + 3;
        const int rw = f.w() - rx - 1;
        draw_box(f, rx, top, rw, bottom - top, palette::border_dim, palette::bg_surface, "log");

        const int lvisible = bottom - top - 4;
        const int start_line = lines_.size() > size_t(lvisible)
                                   ? int(lines_.size()) - lvisible
                                   : 0;
        int ly = top + 2;
        for (int i = start_line; i < int(lines_.size()); ++i) {
            if (ly >= bottom - 1) break;
            draw_text_trunc(f, rx + 2, ly, rw - 4, lines_[i].text, lines_[i].color);
            ly++;
        }

        draw_text(f, 2, f.h() - 1,
                  combo ? "Space pause   W/S scroll   Esc stop and exit"
                        : "Space pause   Esc stop and exit",
                  palette::text_dim);
    }

    bool handle(const Event& e) override {
        if (e.key == Key::Char && e.ch == ' ') {
            st_->pause.store(!st_->pause.load(std::memory_order_relaxed),
                             std::memory_order_relaxed);
            return true;
        }
        if (e.key == Key::PageUp || (e.key == Key::Char && (e.ch == 'k' || e.ch == 'K'))) {
            st_->scroll = std::max(0, st_->scroll - 5);
            return true;
        }
        if (e.key == Key::PageDown || (e.key == Key::Char && (e.ch == 'j' || e.ch == 'J'))) {
            st_->scroll += 5;
            return true;
        }
        if (e.key == Key::Up || (e.key == Key::Char && (e.ch == 'w' || e.ch == 'W'))) {
            st_->scroll = std::max(0, st_->scroll - 1);
            return true;
        }
        if (e.key == Key::Down || (e.key == Key::Char && (e.ch == 's' || e.ch == 'S'))) {
            st_->scroll += 1;
            return true;
        }
        if (e.key == Key::Home) {
            st_->scroll = 0;
            return true;
        }
        if (e.key == Key::Esc || (e.key == Key::Char && (e.ch == 'q' || e.ch == 'Q'))) {
            st_->stop.store(true);
            app_.request_exit(0);
            return true;
        }
        return false;
    }

private:
    App& app_;
    std::shared_ptr<RunState> st_;
    std::vector<RunState::Line> lines_;
    std::vector<RunState::Hit> hits_;
};

std::unique_ptr<Screen> make_running_screen(App& app) {
    return std::make_unique<RunningScreen>(app);
}

} // namespace ice
