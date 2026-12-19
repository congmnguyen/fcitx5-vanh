// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file status-icon.cpp
 * @brief Verify tray icon selection independently of application colour preferences.
 */

#include "engine.h"
#include "test-input-context.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

#include <fcitx/event.h>
#include <fcitx/inputmethodentry.h>

int main(int argc, char** argv) {
    const auto args  = std::span(argv, static_cast<std::size_t>(argc));
    const bool gnome = args.size() > 1 && std::string_view(args[1]) == "gnome";
    configureTestPaths(gnome ? "fcitx5-vanh-status-icon-gnome" : "fcitx5-vanh-status-icon-other");
    setenv("XDG_CURRENT_DESKTOP", gnome ? "ubuntu:GNOME" : "XFCE", 1);
    // A deterministic dark application preference must not decide the colour
    // of GNOME's independently themed panel. Other desktops keep this probe.
    setenv("GTK_THEME", "Adwaita:dark", 1);

    TestInstance            testInstance;
    fcitx::LotusEngine      engine(&testInstance.instance);
    TestInputContext        context(&testInstance.instance);
    fcitx::InputMethodEntry entry("vanh", "Vanh", "vi", "vanh");
    context.focusIn();
    bool ok = true;

    // Fresh installs default to monochrome outline icons that match the desktop panel.
    {
        fcitx::InputContextEvent focus(&context, fcitx::EventType::InputContextFocusIn);
        engine.activate(entry, focus);
        const std::string expected = gnome ? "fcitx-vanh-default-symbolic" : "fcitx-vanh-default";
        const auto        actual   = engine.subModeIcon(entry, context);
        if (actual != expected) {
            std::fprintf(
                stderr, "FAIL default: expected %s, got %s\n", expected.c_str(), actual.c_str());
            ok = false;
        }
    }

    const std::array<std::array<const char*, 2>, 3> modes{
        {
            {"Preedit", "fcitx-vanh"},
            {"OFF", "fcitx-vanh-off"},
            {"Emoji Picker", "fcitx-vanh-emoji"},
        },
    };
    for (const auto& [mode, base] : modes) {
        for (const auto* theme : {"Auto", "Light", "Dark"}) {
            for (const bool lotusIcons : {false, true}) {
                fcitx::RawConfig config;
                config.setValueByPath("Mode", mode);
                config.setValueByPath("IconTheme", theme);
                config.setValueByPath("UseVanhIcons", lotusIcons ? "True" : "False");
                engine.setConfig(config);
                fcitx::InputContextEvent focus(&context, fcitx::EventType::InputContextFocusIn);
                engine.activate(entry, focus);

                std::string expected = base;
                if (!lotusIcons) {
                    if (std::string_view(theme) == "Light") {
                        expected += "-default-black";
                    } else if (gnome && std::string_view(theme) == "Auto") {
                        expected += "-default-symbolic";
                    } else {
                        expected += "-default";
                    }
                }
                const auto actual = engine.subModeIcon(entry, context);
                if (actual != expected) {
                    std::fprintf(stderr, "FAIL %s/%s/%s: expected %s, got %s\n", mode, theme,
                        lotusIcons ? "Vanh" : "text", expected.c_str(), actual.c_str());
                    ok = false;
                }
            }
        }
    }
    return ok ? 0 : 1;
}
