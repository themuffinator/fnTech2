/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include "console_model.hpp"
#include "osk_layout.hpp"
#include "rml_runtime.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>

#include <functional>
#include <memory>
#include <string>

namespace fntech2::ui {

struct ResolvedThemeTokens;

/*
 * Retained in-game pull-down console (dedicated "fntech2_console" Rml::Context)
 * and retained on-screen keyboard (dedicated "fntech2_osk" Rml::Context).
 *
 * Isolating console and OSK into their own RmlUi contexts ensures:
 * - Zero focus-stealing from focused <input> elements inside the menu context
 * - Clean single-pass z-order rendering (menu -> console -> OSK)
 * - Independent dirty-tracking (0.00 layout passes/frame at rest)
 */
class RetainedConsoleOsk {
public:
    using BeginEndRenderFn = std::function<void()>;
    using LookupDescFn = std::function<std::string(const std::string &cvar_name)>;
    using PromptFamilyFn = std::function<std::string()>;

    RetainedConsoleOsk(const HostCallbacks &host,
                       BeginEndRenderFn begin_render,
                       BeginEndRenderFn end_render,
                       LookupDescFn lookup_cvar_desc,
                       PromptFamilyFn get_prompt_family);
    ~RetainedConsoleOsk();

    RetainedConsoleOsk(const RetainedConsoleOsk &) = delete;
    RetainedConsoleOsk &operator=(const RetainedConsoleOsk &) = delete;

    void Init(int width, int height, float dp_ratio, Rml::Context *menu_context);
    void Shutdown();
    void Resize(int width, int height, float dp_ratio);
    void SyncFromCvars();
    void ReloadTheme();
    void OnMenuClosed();
    void SetHudNotifyInsets(int left_dp, int top_dp, bool suppress = false);

    /* Per-frame evaluation of OSK ownership & animations */
    void Tick(double now_sec, bool menu_open);

    /* Retained console rendering & interaction */
    bool RenderConsole();
    bool IsConsoleActive() const;
    void OnConsoleOpenStateChanged(bool open);
    bool OnConsoleKeyEvent(int rml_key, int modifiers, bool down, GamepadButton pad_btn);
    bool OnConsoleMouseButton(int button, bool down);
    bool OnConsoleMouseWheel(float delta_y);
    void OnConsoleCharEvent(uint32_t codepoint);
    void OnConsoleMouseMove(int x, int y);
    void OnConsoleMouseLeave();
    bool OnConsoleEscape();
    void ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y);
    std::string FormatConsoleReport() const;

    /* Retained on-screen keyboard rendering & interaction */
    void RenderOsk(bool menu_open);
    bool RenderPointer(bool menu_open, bool in_window, const ResolvedThemeTokens &theme);
    bool IsOskActive() const;
    bool IsOskServingConsole() const;
    bool OnOskGamepadKey(GamepadButton pad_btn, bool down);
    bool OnOskMouseMove(int x, int y);
    bool OnOskMouseButton(int button, bool down);
    bool OnOskMouseWheel(float delta_y);
    bool IsPointerOverOsk() const;
    std::string ExecOskCommand(const std::string &verb, int arg_index);

    /* Diagnostics for native unit tests */
    uint32_t ConsoleLayoutPasses() const;
    uint32_t OskLayoutPasses() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fntech2::ui
