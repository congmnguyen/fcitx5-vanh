// SPDX-License-Identifier: GPL-3.0-or-later
#include "kb-socket-listener.h"
#include "engine.h"
#include "test-input-context.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace {

    bool receiveBackspaceRequest(KbSocketListener& listener, size_t& count, const char* meaning,
        const char* timeoutExpected = "request within 5000 ms") {
        KbMsg msg{};
        if (!listener.receive(msg, meaning, timeoutExpected))
            return false;
        if (msg.op != KbOp::Backspace || msg.count <= 0) {
            reportFailure("receive replacement request", "op=backspace, count > 0",
                "op=" + std::to_string(static_cast<int>(msg.op)) +
                    ", count=" + std::to_string(msg.count),
                meaning);
            return false;
        }
        count = msg.count;
        return true;
    }

    bool send(fcitx::LotusEngine& engine, const fcitx::InputMethodEntry& entry,
        TestInputContext& context, fcitx::KeySym symbol, bool requireAccepted) {
        fcitx::KeyEvent event(&context, fcitx::Key(symbol), false);
        engine.keyEvent(entry, event);
        if (event.accepted() != requireAccepted) {
            reportFailure("process key " + std::to_string(symbol),
                "accepted=" + std::to_string(static_cast<int>(requireAccepted)),
                "accepted=" + std::to_string(static_cast<int>(event.accepted())) +
                    ", commits=" + std::to_string(context.commits().size()),
                "Smooth buffered-key handling accepted or rejected the key unexpectedly");
            return false;
        }
        return true;
    }

} // namespace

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
    if (!send(engine, entry, *context, FcitxKey_a, false) ||
        !send(engine, entry, *context, FcitxKey_s, false) || !context->commits().empty()) {
        return 1;
    }
    context->setCapabilityFlags(fcitx::CapabilityFlags{});

    // Telex a, s changes the real Bamboo preedit a -> á. Smooth mode replaces
    // the old character through the kbSocket transport.
    if (!send(engine, entry, *context, FcitxKey_a, false) ||
        !send(engine, entry, *context, FcitxKey_s, true))
        return 1;
    size_t backspaces = 0;
    if (!receiveBackspaceRequest(
            listener, backspaces, "the initial Telex replacement request did not arrive"))
        return 1;

    if (!send(engine, entry, *context, FcitxKey_x, true) || !context->commits().empty()) {
        reportFailure("buffer key x before deletion completes", "no immediate commits",
            "commits=" + std::to_string(context->commits().size()),
            "buffered key x was emitted before the first replacement completed");
        return 1;
    }
    for (size_t i = 0; i < backspaces; ++i) {
        if (!send(engine, entry, *context, FcitxKey_BackSpace, false))
            return 1;
    }
    if (!send(engine, entry, *context, FcitxKey_Pause, true))
        return 1;

    size_t replayBackspaces = 0;
    if (!receiveBackspaceRequest(listener, replayBackspaces,
            "buffered key was not replayed after deletion",
            "buffered x replay starts another replacement request within 5000 ms"))
        return 1;
    for (size_t i = 0; i < replayBackspaces; ++i) {
        if (!send(engine, entry, *context, FcitxKey_BackSpace, false))
            return 1;
    }
    if (!send(engine, entry, *context, FcitxKey_Pause, true))
        return 1;

    const std::vector<std::string> expected{"á", "ã"};
    if (context->commits() != expected) {
        std::string actual = "commits=";
        for (const auto& commit : context->commits())
            actual += "['" + commit + "']";
        const auto meaning = "the buffered key replay did not produce the expected final commits; "
                             "first-backspaces=" +
            std::to_string(backspaces) + ", replay-backspaces=" + std::to_string(replayBackspaces);
        reportFailure("verify final replay commits", "commits=['á']['ã']", actual, meaning);
        return 1;
    }
    // A cursor motion must follow the replacement and precede the next typed word.
    if (!send(engine, entry, *context, FcitxKey_s, true) ||
        !receiveBackspaceRequest(listener, backspaces, "missing third replacement") ||
        !send(engine, entry, *context, FcitxKey_Left, true) ||
        !send(engine, entry, *context, FcitxKey_b, true) ||
        !send(engine, entry, *context, FcitxKey_BackSpace, false) ||
        !send(engine, entry, *context, FcitxKey_Pause, true)) {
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
