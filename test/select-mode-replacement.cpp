// SPDX-License-Identifier: GPL-3.0-or-later
//
// Select mode: a replacement is delivered as a Shift+Left selection request on
// the keyboard socket instead of a backspace stream. The engine commits the
// replacement once all echoed left arrows have arrived, the intermediate arrows
// pass through so the app can extend the selection, and no arrow is replayed
// afterwards.
#include "fcitx-utils/keysym.h"
#include "replacement-helpers.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

int main() {
    configureTestPaths("fcitx5-vanh-select-mode-replacement");
    TestInstance       testInstance;
    fcitx::LotusEngine engine(&testInstance.instance);
    fcitx::RawConfig   config;
    config.setValueByPath("Mode", "Uinput (Select)");
    config.setValueByPath("InputMethod", "Telex");
    engine.setConfig(config);
    if (engine.config().mode.value() != fcitx::LotusMode::Select ||
        engine.config().inputMethod.value() != fcitx::InputMethodId::Telex) {
        reportFailure("configure Select/Telex", "mode=Select, input method=Telex",
            "configured mode or input method differs",
            "the select test cannot exercise Select mode Telex behavior");
        return 1;
    }

    KbSocketListener listener;
    if (!listener.valid())
        return 1;
    auto context = std::make_unique<TestInputContext>(&testInstance.instance);
    context->focusIn();
    fcitx::InputMethodEntry  entry("vanh", "Vanh", "vi", "vanh");
    fcitx::InputContextEvent focus(context.get(), fcitx::EventType::InputContextFocusIn);
    engine.activate(entry, focus);
    context->resetPreeditUpdateCount();

    // Telex a, s changes the Bamboo preedit a -> á. Select mode must ask the
    // uinput server to select the old character(s) instead of sending backspaces.
    if (!sendKey(engine, entry, *context, FcitxKey_a, false) ||
        !sendKey(engine, entry, *context, FcitxKey_s, true))
        return 1;
    KbMsg burst{};
    if (!receiveReplacement(listener, burst, KbOp::Select,
            "the initial Telex replacement did not request a selection"))
        return 1;

    // A key typed while the selection is in flight must not commit immediately.
    if (!sendKey(engine, entry, *context, FcitxKey_x, true) || !context->commits().empty()) {
        reportFailure("buffer key x before the selection completes", "no immediate commits",
            commitList(*context), "buffered key x was emitted before the selection completed");
        return 1;
    }

    // Echoed Shift and left arrows pass through so the compositor holds Shift and the app can
    // extend the selection; Pause finishes and commits the replacement.
    if (!sendKey(engine, entry, *context, FcitxKey_Shift_L, false))
        return 1;
    for (size_t i = 0; i < burst.count; ++i) {
        if (!sendKey(engine, entry, *context, FcitxKey_Left, false))
            return 1;
    }
    if (!sendKey(engine, entry, *context, FcitxKey_Delete, false))
        return 1;
    if (!sendKey(engine, entry, *context, FcitxKey_Pause, true))
        return 1;
    const std::vector<std::string> afterFirst{"á"};
    if (context->commits() != afterFirst) {
        reportFailure("verify commit after the last left arrow", "commits=['á']",
            commitList(*context) + ", selects=" + std::to_string(burst.count),
            "the replacement was not committed exactly once when the selection completed");
        return 1;
    }

    // The buffered x is replayed after the commit and starts a second selection.
    // No left arrow is replayed: only one new request arrives and it matches the
    // count the replacement needs.
    KbMsg replay{};
    if (!receiveReplacement(listener, replay, KbOp::Select,
            "buffered key was not replayed after the selection completed",
            "buffered x replay starts another selection request within 5000 ms"))
        return 1;
    if (!sendKey(engine, entry, *context, FcitxKey_Shift_L, false))
        return 1;
    for (size_t i = 0; i < replay.count; ++i) {
        if (!sendKey(engine, entry, *context, FcitxKey_Left, false))
            return 1;
    }
    if (!sendKey(engine, entry, *context, FcitxKey_Delete, false))
        return 1;
    if (!sendKey(engine, entry, *context, FcitxKey_Pause, true))
        return 1;

    const std::vector<std::string> expected{"á", "ã"};
    if (context->commits() != expected) {
        reportFailure("verify final replay commits", "commits=['á']['ã']",
            commitList(*context) + ", first-selects=" + std::to_string(burst.count) +
                ", replay-selects=" + std::to_string(replay.count),
            "the buffered key replay did not produce the expected final commits, or a left arrow "
            "was replayed");
        return 1;
    }
    return 0;
}
