// SPDX-License-Identifier: GPL-3.0-or-later
//
// Chromium's address bar autocompletes inline. A BackSpace burst spends its first key collapsing that
// selection, so Lotus delivers the burst with Shift+Left instead. Everything that follows must be
// driven by the burst that was sent, not by the configured mode:
//   - the Delete echo has to reach the application, otherwise the suggestion survives (dđ);
//   - a key buffered during the burst carries the synthetic Shift, so the replay must strip it as
//     long as the physical Shift is not held.
#include "replacement-helpers.h"

#include <cstdio>
#include <memory>
#include <string>

namespace {

    // Types "d" + "d" on the address bar and completes the Select burst. When `bufferedKey` is not
    // empty it is typed while the burst runs and must be replayed after the commit.
    bool runAddressBarReplacement(fcitx::Instance* instance, fcitx::LotusEngine& engine,
        const fcitx::InputMethodEntry& entry, KbSocketListener& listener,
        const std::string& program, bool setUrlCapability, bool setAtspiAddressBar,
        std::optional<fcitx::Key> bufferedKey) {
        engine.setLikeAddressBarChromiumForTest(setAtspiAddressBar);
        auto context = std::make_unique<TestInputContext>(instance, program);
        if (setUrlCapability) {
            context->setCapabilityFlags(fcitx::CapabilityFlag::Url);
        }
        context->focusIn();
        fcitx::InputContextEvent focus(context.get(), fcitx::EventType::InputContextFocusIn);
        engine.activate(entry, focus);

        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_d), false))
            return false;
        context->surroundingText().setText("docs.google.com", 1, 15);
        context->updateSurroundingText();
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_d), true))
            return false;

        KbMsg msg{};
        if (!listener.receive(msg, "the address bar replacement did not start"))
            return false;
        if (msg.op != KbOp::Select) {
            reportFailure("address bar burst", "op=select",
                "op=" + std::to_string(static_cast<int>(msg.op)),
                "the address bar must use the selection path");
            return false;
        }
        if (msg.count != 1) {
            reportFailure("address bar select count", "count=1",
                "count=" + std::to_string(msg.count),
                "select mode must not add autofill backspace compensation");
            return false;
        }
        // The injected Shift must reach the compositor; swallowing it drops Shift from Left so
        // Chromium collapses the autocomplete selection instead of extending it over 'd'.
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Shift_L), false)) {
            reportFailure("injected Shift reaches the compositor", "accepted=false",
                "accepted=true",
                "swallowing Shift strips it from Left and leaves the old character behind (dđ)");
            return false;
        }
        for (size_t i = 0; i < msg.count; ++i) {
            if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Left), false))
                return false;
        }
        if (bufferedKey.has_value() && !sendKey(engine, entry, *context, *bufferedKey, true))
            return false;
        // The Delete echo must reach the application: the addon leaves the event unaccepted (the app
        // drops the autocomplete selection); a swallowed echo means the old character survives (dđ).
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Delete), false)) {
            reportFailure("Delete echo reaches the application", "accepted=false", "accepted=true",
                "the app could not drop the autocomplete selection, so the old character survives "
                "(dđ)");
            return false;
        }
        fcitx::KeyEvent shiftUp(
            context.get(), fcitx::Key(FcitxKey_Shift_L, fcitx::KeyState::Shift), true);
        engine.keyEvent(entry, shiftUp);
        if (shiftUp.accepted()) {
            reportFailure("injected Shift release reaches the compositor", "accepted=false",
                "accepted=true", "Shift release must not be swallowed");
            return false;
        }
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Pause), true))
            return false;

        const std::string expected = bufferedKey.has_value() ? "đn" : "đ";
        if (commitText(*context) != expected) {
            reportFailure(bufferedKey.has_value() ?
                    "buffered key replayed without the synthetic Shift" :
                    "commit after the address bar replacement",
                expected, commitText(*context),
                "the address bar replacement produced the wrong text");
            return false;
        }
        return true;
    }

    // Non-Chromium URL fields relayed through gnome-shell (e.g. Firefox) keep Backspace + autofill
    // compensation rather than switching to Chromium's Select path.
    bool runNonChromiumGnomeUrlBar(fcitx::Instance* instance, fcitx::LotusEngine& engine,
        const fcitx::InputMethodEntry& entry, KbSocketListener& listener) {
        engine.setLikeAddressBarChromiumForTest(false);
        auto context = std::make_unique<TestInputContext>(instance, "gnome-shell");
        context->setCapabilityFlags(fcitx::CapabilityFlag::Url);
        context->focusIn();
        fcitx::InputContextEvent focus(context.get(), fcitx::EventType::InputContextFocusIn);
        engine.activate(entry, focus);

        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_d), false))
            return false;
        context->surroundingText().setText("docs.google.com", 1, 15);
        context->updateSurroundingText();
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_d), true))
            return false;

        KbMsg msg{};
        if (!listener.receive(msg, "non-Chromium URL bar replacement did not start"))
            return false;
        if (msg.op != KbOp::Backspace || msg.count != 2) {
            reportFailure("non-Chromium URL bar burst", "op=backspace, count=2",
                "op=" + std::to_string(static_cast<int>(msg.op)) +
                    ", count=" + std::to_string(msg.count),
                "non-Chromium URL bars must keep Backspace with autofill compensation");
            return false;
        }
        for (size_t i = 0; i < msg.count; ++i) {
            if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_BackSpace), false))
                return false;
        }
        if (!sendKey(engine, entry, *context, fcitx::Key(FcitxKey_Pause), true))
            return false;
        if (commitText(*context) != "đ") {
            reportFailure("non-Chromium URL bar commit", "đ", commitText(*context),
                "the replacement produced the wrong text");
            return false;
        }
        return true;
    }

} // namespace

int main() {
    configureTestPaths("fcitx5-vanh-chromium-address-bar");
    TestInstance       testInstance;
    fcitx::LotusEngine engine(&testInstance.instance);
    fcitx::RawConfig   config;
    config.setValueByPath("Mode", "Uinput (Smooth)");
    config.setValueByPath("InputMethod", "Telex");
    engine.setConfig(config);

    KbSocketListener listener;
    if (!listener.valid())
        return 1;

    fcitx::InputMethodEntry entry("vanh", "Vanh", "vi", "vanh");

    if (!runAddressBarReplacement(
            &testInstance.instance, engine, entry, listener, "chromium", true, false, std::nullopt))
        return 1;
    // A key typed during the burst is replayed with the synthetic Shift stripped.
    if (!runAddressBarReplacement(&testInstance.instance, engine, entry, listener, "chromium", true,
            false, fcitx::Key(FcitxKey_N, fcitx::KeyState::Shift)))
        return 1;
    // GNOME Wayland relays Chromium through gnome-shell, where ic->program() is "gnome-shell".
    // AT-SPI Omnibox detection must still trigger Select without adding autofill compensation.
    if (!runAddressBarReplacement(&testInstance.instance, engine, entry, listener, "gnome-shell",
            false, true, std::nullopt))
        return 1;
    if (!runNonChromiumGnomeUrlBar(&testInstance.instance, engine, entry, listener))
        return 1;

    std::printf("vanh chromium address bar: all checks passed\n");
    return 0;
}
