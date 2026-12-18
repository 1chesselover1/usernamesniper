// C++20 screens.hpp ICE (Windows x64) - screen factories and shared drawing
#pragma once

#include "config.hpp"
#include "tui.hpp"

#include <memory>
#include <string>

namespace ice {

std::unique_ptr<Screen> make_boot_screen(App& app);
std::unique_ptr<Screen> make_first_run_screen(App& app);
std::unique_ptr<Screen> make_main_menu(App& app);
std::unique_ptr<Screen> make_targets_screen(App& app);
std::unique_ptr<Screen> make_combo_screen(App& app);
std::unique_ptr<Screen> make_settings_screen(App& app);
std::unique_ptr<Screen> make_running_screen(App& app);

// Drawing helpers shared across screens
void fill_rect(Frame& f, int x, int y, int w, int h, const Cell& c);
void draw_box(Frame& f, int x, int y, int w, int h, const Rgb& border, const Rgb& bg,
              const char* title = nullptr);
void draw_text(Frame& f, int x, int y, const std::string& text, const Rgb& fg, bool bold = false);
void draw_text_trunc(Frame& f, int x, int y, int max_w, const std::string& text,
                     const Rgb& fg, bool bold = false);
void draw_hline(Frame& f, int x, int y, int w, const Rgb& color, char ch = ' ');
// Draws text carrying the invite link (OSC 8, opens ice::kLink on click).
void draw_link(Frame& f, int x, int y, const std::string& text, const Rgb& fg, bool bold = false);
Rgb lerp_color(const Rgb& a, const Rgb& b, float t);

} // namespace ice
