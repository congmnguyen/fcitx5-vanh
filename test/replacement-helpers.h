// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file replacement-helpers.h
 * @brief Shared key, focus and socket checks for headless replacement tests.
 */
#ifndef _TEST_REPLACEMENT_HELPERS_H_
#define _TEST_REPLACEMENT_HELPERS_H_

#include "engine.h"
#include "kb-socket-listener.h"
#include "test-input-context.h"

#include <ctime>
#include <fcitx-utils/event.h>
#include <string>
#include <string_view>

/// Send one press and check whether the engine consumed it.
inline bool sendKey(fcitx::LotusEngine& engine, const fcitx::InputMethodEntry& entry,
    TestInputContext& context, const fcitx::Key& key, bool requireAccepted) {
    fcitx::KeyEvent event(&context, key, false);
    engine.keyEvent(entry, event);
    if (event.accepted() == requireAccepted) {
        return true;
    }
    reportFailure("process key " + key.toString(),
        "accepted=" + std::to_string(static_cast<int>(requireAccepted)),
        "accepted=" + std::to_string(static_cast<int>(event.accepted())) +
            ", commits=" + std::to_string(context.commits().size()),
        "unexpected key outcome");
    return false;
}

inline bool sendKey(fcitx::LotusEngine& engine, const fcitx::InputMethodEntry& entry,
    TestInputContext& context, fcitx::KeySym symbol, bool requireAccepted) {
    return sendKey(engine, entry, context, fcitx::Key(symbol), requireAccepted);
}

/// Receive a nonempty Backspace or Select burst and keep its timing fields.
inline bool receiveReplacement(KbSocketListener& listener, KbMsg& msg, KbOp op,
    std::string_view meaning, std::string_view timeoutExpected = "request within 5000 ms") {
    if (!listener.receive(msg, meaning, timeoutExpected)) {
        return false;
    }
    if (msg.op == op && msg.count > 0) {
        return true;
    }
    reportFailure("receive replacement request",
        op == KbOp::Select ? "op=select, count > 0" : "op=backspace, count > 0",
        "op=" + std::to_string(static_cast<int>(msg.op)) + ", count=" + std::to_string(msg.count),
        meaning);
    return false;
}

/// Preserve commit boundaries in failure diagnostics.
inline std::string commitList(const TestInputContext& context) {
    std::string actual = "commits=";
    for (const auto& commit : context.commits()) {
        actual += "['" + commit + "']";
    }
    return actual;
}

/// Return the complete text when commit boundaries do not matter.
inline std::string commitText(const TestInputContext& context) {
    std::string text;
    for (const auto& commit : context.commits()) {
        text += commit;
    }
    return text;
}

/// Follow the frontend order on focus loss.
inline void loseFocus(
    fcitx::LotusEngine& engine, const fcitx::InputMethodEntry& entry, TestInputContext& context) {
    fcitx::InputContextEvent out(&context, fcitx::EventType::InputContextFocusOut);
    engine.deactivate(entry, out);
    engine.reset(entry, out);
    context.focusOut();
}

/// Activate the engine after focus returns.
inline void gainFocus(
    fcitx::LotusEngine& engine, const fcitx::InputMethodEntry& entry, TestInputContext& context) {
    context.focusIn();
    fcitx::InputContextEvent in(&context, fcitx::EventType::InputContextFocusIn);
    engine.activate(entry, in);
}

/// Run the event loop until the deferred commit timer has had a turn.
inline void pumpEventLoop(TestInstance& testInstance) {
    auto&      loop      = testInstance.instance.eventLoop();
    const auto exitTimer = loop.addTimeEvent(CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + 5000, 0,
        [&loop](fcitx::EventSourceTime*, uint64_t) {
            loop.exit();
            return false;
        });
    loop.exec();
}

/// Type at + s and wait for a two-character Select request.
inline bool startAtSacReplacement(fcitx::LotusEngine& engine, const fcitx::InputMethodEntry& entry,
    TestInputContext& context, KbSocketListener& listener, const char* meaning) {
    if (!sendKey(engine, entry, context, FcitxKey_a, false) ||
        !sendKey(engine, entry, context, FcitxKey_t, false) ||
        !sendKey(engine, entry, context, FcitxKey_s, true)) {
        return false;
    }
    KbMsg msg{};
    if (!listener.receive(msg, meaning)) {
        return false;
    }
    if (msg.op == KbOp::Select && msg.count == 2) {
        return true;
    }
    reportFailure("receive replacement request", "op=select, count=2",
        "op=" + std::to_string(static_cast<int>(msg.op)) + ", count=" + std::to_string(msg.count),
        meaning);
    return false;
}

#endif // _TEST_REPLACEMENT_HELPERS_H_
