// SPDX-License-Identifier: GPL-3.0-or-later
#include "replacement-helpers.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

int main() {
    configureTestPaths("fcitx5-vanh-smooth-buffered-key-replay");
    TestInstance       testInstance;
    fcitx::LotusEngine engine(&testInstance.instance);
    fcitx::RawConfig   config;
    config.setValueByPath("Mode", "Uinput (Smooth)");
    config.setValueByPath("InputMethod", "Telex");
    engine.setConfig(config);
    if (engine.config().mode.value() != fcitx::LotusMode::Smooth ||
        engine.config().inputMethod.value() != fcitx::InputMethodId::Telex) {
        reportFailure("configure Smooth/Telex", "mode=Smooth, input method=Telex",
            "configured mode or input method differs",
            "the replay test cannot exercise Smooth Telex behavior");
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

    // Marked password fields must see raw keys, including Telex sequences.
    context->setCapabilityFlags(fcitx::CapabilityFlag::Password);
    if (!sendKey(engine, entry, *context, FcitxKey_a, false) ||
        !sendKey(engine, entry, *context, FcitxKey_s, false) || !context->commits().empty()) {
        return 1;
    }
    context->setCapabilityFlags(fcitx::CapabilityFlags{});

    // Telex a, s changes the real Bamboo preedit a -> á. Smooth mode replaces
    // the old character through the kbSocket transport.
    if (!sendKey(engine, entry, *context, FcitxKey_a, false) ||
        !sendKey(engine, entry, *context, FcitxKey_s, true))
        return 1;
    KbMsg burst{};
    if (!receiveReplacement(listener, burst, KbOp::Backspace,
            "the initial Telex replacement request did not arrive"))
        return 1;

    if (!sendKey(engine, entry, *context, FcitxKey_x, true) || !context->commits().empty()) {
        reportFailure("buffer key x before deletion completes", "no immediate commits",
            "commits=" + std::to_string(context->commits().size()),
            "buffered key x was emitted before the first replacement completed");
        return 1;
    }
    for (size_t i = 0; i < burst.count; ++i) {
        if (!sendKey(engine, entry, *context, FcitxKey_BackSpace, false))
            return 1;
    }
    if (!sendKey(engine, entry, *context, FcitxKey_Pause, true))
        return 1;

    KbMsg replay{};
    if (!receiveReplacement(listener, replay, KbOp::Backspace,
            "buffered key was not replayed after deletion",
            "buffered x replay starts another replacement request within 5000 ms"))
        return 1;
    for (size_t i = 0; i < replay.count; ++i) {
        if (!sendKey(engine, entry, *context, FcitxKey_BackSpace, false))
            return 1;
    }
    if (!sendKey(engine, entry, *context, FcitxKey_Pause, true))
        return 1;

    const std::vector<std::string> expected{"á", "ã"};
    if (context->commits() != expected) {
        const auto actual  = commitList(*context);
        const auto meaning = "the buffered key replay did not produce the expected final commits; "
                             "first-backspaces=" +
            std::to_string(burst.count) + ", replay-backspaces=" + std::to_string(replay.count);
        reportFailure("verify final replay commits", "commits=['á']['ã']", actual, meaning);
        return 1;
    }
    // A cursor motion must follow the replacement and precede the next typed word.
    if (!sendKey(engine, entry, *context, FcitxKey_s, true) ||
        !receiveReplacement(listener, burst, KbOp::Backspace, "missing third replacement") ||
        !sendKey(engine, entry, *context, FcitxKey_Left, true) ||
        !sendKey(engine, entry, *context, FcitxKey_b, true) ||
        !sendKey(engine, entry, *context, FcitxKey_BackSpace, false) ||
        !sendKey(engine, entry, *context, FcitxKey_Pause, true)) {
        return 1;
    }
    if (!context->order().ends_with("cffc") || context->commits().back() != "b" ||
        context->forwarded().back().rawKey().sym() != FcitxKey_Left ||
        !context->forwarded().back().isRelease()) {
        std::fprintf(stderr, "Wrong navigation order: %s\n", context->order().c_str());
        return 1;
    }
    return 0;
}
