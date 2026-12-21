// SPDX-License-Identifier: GPL-3.0-or-later
//
// In Select mode the uinput server holds a synthetic Shift for its Shift+Left selection, so a key
// typed during the replacement carries a Shift bit nobody pressed. Sample the physical keys
// at key-down.
#include "replacement-helpers.h"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {

    // One Select replacement of "a" -> "á" with `key` buffered after the single Left echo, i.e. in
    // the window where the old push-time rule kept the synthetic Shift. `holdShift` presses the
    // physical Shift while the replacement is in flight, which must keep the capital.
    bool runCase(fcitx::Instance* instance, fcitx::LotusEngine& engine,
        const fcitx::InputMethodEntry& entry, KbSocketListener& listener, bool holdShift,
        const std::string& expected, bool release = false, bool both = false) {
        auto context = std::make_unique<TestInputContext>(instance);
        context->focusIn();
        fcitx::InputContextEvent focus(context.get(), fcitx::EventType::InputContextFocusIn);
        engine.activate(entry, focus);

        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_a), false) ||
            !sendKey(engine, entry, *context, fcitx::Key(FcitxKey_s), true))
            return false;

        KbMsg msg{};
        if (!listener.receive(msg, "the Telex replacement request did not arrive"))
            return false;
        if (msg.op != KbOp::Select || msg.count != 1) {
            reportFailure("receive replacement request", "op=select, count=1",
                "op=" + std::to_string(static_cast<int>(msg.op)) +
                    ", count=" + std::to_string(msg.count),
                "the Select replacement did not start as expected");
            return false;
        }
        // Modifiers must pass through while deleting so the compositor applies the injected Shift
        // to the following Left echo.
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Shift_L), false)) {
            return false;
        }
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Left),
                false)) { // counted echo, still deleting
            return false;
        }
        if (holdShift &&
            !sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Shift_L), false)) {
            return false;
        }
        auto releaseShift = [&](fcitx::KeySym sym) {
            fcitx::KeyEvent up(context.get(), fcitx::Key(sym, fcitx::KeyState::Shift), true);
            engine.keyEvent(entry, up);
        };
        if (both) {
            if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Shift_R), false)) {
                return false;
            }
            releaseShift(FcitxKey_Shift_L);
        }
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_N, fcitx::KeyState::Shift),
                true)) { // buffered while deleting
            return false;
        }
        if (release) {
            releaseShift(both ? FcitxKey_Shift_R : FcitxKey_Shift_L);
        }
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Delete), false)) {
            return false;
        }
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Pause),
                true)) { // anchor finishes the replacement
            return false;
        }

        const std::string actual = commitText(*context);
        if (actual != expected) {
            reportFailure(holdShift ? "replay with the physical Shift held" :
                                      "replay with only the synthetic Shift",
                expected, "'" + actual + "'",
                "the buffered key was replayed with the wrong Shift decision");
            return false;
        }
        return true;
    }

} // namespace

int main() {
    configureTestPaths("fcitx5-vanh-select-modifier-replay");
    TestInstance       testInstance;
    fcitx::LotusEngine engine(&testInstance.instance);
    fcitx::RawConfig   config;
    config.setValueByPath("Mode", "Uinput (Select)");
    config.setValueByPath("InputMethod", "Telex");
    engine.setConfig(config);

    KbSocketListener listener;
    if (!listener.valid())
        return 1;

    fcitx::InputMethodEntry entry("vanh", "Vanh", "vi", "vanh");

    // Case 1: only the server's synthetic Shift is down -> the replayed 'N' must stay lowercase.
    if (!runCase(&testInstance.instance, engine, entry, listener, false, "án"))
        return 1;

    // Case 2: the user really holds Shift -> the capital must survive the replay.
    if (!runCase(&testInstance.instance, engine, entry, listener, true, "áN"))
        return 1;

    if (!runCase(&testInstance.instance, engine, entry, listener, true, "áN", true) ||
        !runCase(&testInstance.instance, engine, entry, listener, true, "áN", true, true)) {
        return 1;
    }

    std::printf("vanh select modifier replay: all checks passed\n");
    return 0;
}
