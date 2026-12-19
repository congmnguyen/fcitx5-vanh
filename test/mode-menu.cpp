// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file mode-menu.cpp
 * @brief Verify that menu shortcuts apply the same per-app rule as selecting a row.
 */
#include "engine.h"
#include "test-input-context.h"
#include "utils.h"

#include <cstdio>
#include <string>
#include <vector>

int main() {
    configureTestPaths("fcitx5-vanh-mode-menu");
    TestInstance       testInstance;
    fcitx::LotusEngine engine(&testInstance.instance);
    fcitx::RawConfig   config;
    config.setValueByPath("Mode", "Preedit");
    config.setValueByPath("ShowModeDefault", "False");
    config.setValueByPath("ShortcutOff", "r");
    config.setValueByPath("ModeOrder", "Off,Preedit");
    engine.setConfig(config);

    TestInputContext context(&testInstance.instance);
    context.focusIn();
    fcitx::InputMethodEntry  entry("vanh", "Vanh", "vi", "vanh");
    fcitx::InputContextEvent focus(&context, fcitx::EventType::InputContextFocusIn);
    engine.activate(entry, focus);

    const auto press = [&](fcitx::KeySym key) {
        fcitx::KeyEvent event(&context, fcitx::Key(key), false);
        engine.keyEvent(entry, event);
        if (!event.accepted()) {
            std::fprintf(stderr, "FAIL menu rejected key %s\n", event.key().toString().c_str());
        }
        return event.accepted();
    };

    // The hidden Default row still has shortcut r. Off owns it in the visible menu.
    if (!press(FcitxKey_grave) || !press(FcitxKey_r)) {
        return 1;
    }
    engine.activate(entry, focus);
    if (currentMode() != fcitx::LotusMode::Off) {
        std::fprintf(stderr, "FAIL Off shortcut did not persist across activation\n");
        return 1;
    }

    // A manually edited config can give two visible rows the same shortcut.
    // Default comes first here, so it must win and restore the global mode.
    config.setValueByPath("ShowModeDefault", "True");
    config.setValueByPath("ModeOrder", "Default,Off");
    engine.setConfig(config);
    if (!press(FcitxKey_grave) || !press(FcitxKey_r) ||
        currentMode() != fcitx::LotusMode::Preedit) {
        std::fprintf(stderr, "FAIL first visible row did not win the shortcut conflict\n");
        return 1;
    }

    // Move r back to Default. It must clear the rule, even after the global mode changes.
    config.setValueByPath("ShortcutOff", "e");
    engine.setConfig(config);
    if (!press(FcitxKey_grave) || !press(FcitxKey_e) || !press(FcitxKey_grave) ||
        !press(FcitxKey_r)) {
        return 1;
    }
    config.setValueByPath("Mode", "Surrounding Text");
    engine.setConfig(config);
    engine.activate(entry, focus);
    if (currentMode() != fcitx::LotusMode::SurroundingText) {
        std::fprintf(stderr, "FAIL Default shortcut left an app rule behind\n");
        return 1;
    }

    // Pressing the menu hotkey twice types the character without changing the mode.
    if (!press(FcitxKey_grave) || !press(FcitxKey_grave) ||
        context.commits() != std::vector<std::string>{"`"} ||
        currentMode() != fcitx::LotusMode::SurroundingText) {
        std::fprintf(stderr, "FAIL repeated menu hotkey did not type a literal grave\n");
        return 1;
    }
    return 0;
}
