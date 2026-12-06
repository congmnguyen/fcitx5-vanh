/*
 * SPDX-FileCopyrightText: 2022-2022 CSSlayer <wengxt@gmail.com>
 * SPDX-FileCopyrightText: 2025 Võ Ngô Hoàng Thành <thanhpy2009@gmail.com>
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ  <nhktmdzhg@gmail.com>
 * SPDX-FileCopyrightText: 2026 kimxuanhong <kimxuanhong@outlook.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */
#include "state.h"
#include "engine.h"
#include "fcitx-text.h"
#include "log.h"
#include "utils.h"

#include "input_method.h"
#include "utf8.h"

#include <cassert>
#include <cstddef>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputpanel.h>
#include <fcitx/userinterface.h>

#include <algorithm>
#include <string>

namespace fcitx {
    namespace {
        constexpr int     kMaxScanLength         = 15;
        constexpr int64_t kReplacementAckSlackMs = 200;
        constexpr int     kMinDelayMs            = 1;
        constexpr int     kMaxDelayMs            = 1000;
        /// Modifiers a revert key is matched on
        const KeyStates kRevertMods{
            KeyState::Ctrl, KeyState::Alt, KeyState::Shift, KeyState::Super};

        /// Delay of a uinput burst: the app rule when set, else the configured default.
        uint32_t ruleDelay(int rule, int fallback) {
            return static_cast<uint32_t>(
                std::clamp(rule > 0 ? rule : fallback, kMinDelayMs, kMaxDelayMs));
        }

        /// Space, tab, newline, carriage return, null, or punctuation/symbols (: ; < = > ? @).
        bool isWordBreak(uint32_t ucs4) {
            return ucs4 == ' ' || ucs4 == '\t' || ucs4 == '\n' || ucs4 == '\r' || ucs4 == 0 ||
                (ucs4 >= 58 && ucs4 <= 64);
        }

        /// The key that types a shifted symbol when Shift is not held.
        KeySym unshiftKeySym(KeySym sym) {
            if (sym >= FcitxKey_A && sym <= FcitxKey_Z) {
                return static_cast<KeySym>(sym + (FcitxKey_a - FcitxKey_A));
            }
            switch (sym) {
                case FcitxKey_asciitilde:
                    return FcitxKey_grave;
                case FcitxKey_exclam:
                    return FcitxKey_1;
                case FcitxKey_at:
                    return FcitxKey_2;
                case FcitxKey_numbersign:
                    return FcitxKey_3;
                case FcitxKey_dollar:
                    return FcitxKey_4;
                case FcitxKey_percent:
                    return FcitxKey_5;
                case FcitxKey_asciicircum:
                    return FcitxKey_6;
                case FcitxKey_ampersand:
                    return FcitxKey_7;
                case FcitxKey_asterisk:
                    return FcitxKey_8;
                case FcitxKey_parenleft:
                    return FcitxKey_9;
                case FcitxKey_parenright:
                    return FcitxKey_0;
                case FcitxKey_underscore:
                    return FcitxKey_minus;
                case FcitxKey_plus:
                    return FcitxKey_equal;
                case FcitxKey_braceleft:
                    return FcitxKey_bracketleft;
                case FcitxKey_braceright:
                    return FcitxKey_bracketright;
                case FcitxKey_bar:
                    return FcitxKey_backslash;
                case FcitxKey_colon:
                    return FcitxKey_semicolon;
                case FcitxKey_quotedbl:
                    return FcitxKey_apostrophe;
                case FcitxKey_less:
                    return FcitxKey_comma;
                case FcitxKey_greater:
                    return FcitxKey_period;
                case FcitxKey_question:
                    return FcitxKey_slash;
                default:
                    return sym;
            }
        }
    } // namespace

    LotusState::LotusState(LotusEngine* engine, InputContext* ic) :
        engine_(*engine), ic_(*ic), emoji_(engine_, ic_, lastCommitTime_),
        surrounding_(
            engine_, ic_, lastCommitTime_, [this](std::u32string_view shown, DiffPart diff) {
                switchToUinput(shown);
                performReplacement(diff);
            }) {
        setEngine();
    }

    void LotusState::setEngine() {
        if (engine_.config().inputMethod.value() == lotus::InputMethodId::Custom) {
            std::unordered_map<std::string, std::string> definition;
            for (const auto& keymap : *engine_.customKeymap().customKeymap) {
                definition.emplace(*keymap.key, *keymap.value);
            }
            // Go's NewCustomEngine parsed the custom definition and left spell checking off.
            lotusEngine_ =
                std::make_shared<lotus::KeyProcessor>(lotus::parseInputMethod(definition), false);
        } else {
            lotusEngine_ = std::make_shared<lotus::KeyProcessor>(
                lotus::cachedInputMethod(engine_.config().inputMethod.value()), true);
        }
        lotusEngine_->setMacroTable(engine_.macroTable());
        lotusEngine_->setDictionary(engine_.dictionary());
        setOption();
        resetMacroSkip();
    }

    void LotusState::setOption() {
        const auto& config = engine_.config();
        lotusEngine_->setOptions({
            .autoNonVnRestore    = *config.autoNonVnRestore,
            .ddFreeStyle         = *config.ddFreeStyle,
            .englishRestore      = *config.englishRestore,
            .macroEnabled        = *config.enableMacro,
            .autoCapitalizeMacro = *config.capitalizeMacro,
            .spellCheckWithDicts = *config.spellCheck,
            .modernStyle         = *config.modernStyle,
            .freeMarking         = *config.freeMarking,
            .outputCharset       = *config.outputCharset,
            .w2u                 = *config.w2u,
            .bracketTransform    = *config.bracketTransform,
            .timeFormat          = *config.timeFormat,
            .dateFormat          = *config.dateFormat,
        });
        lotusEngine_->setLearned(engine_.learned());
    }

    bool LotusState::isDbus() const {
        return getFrontendName(&ic_) == "dbus";
    }

    uint32_t LotusState::configuredPostDelay() const {
        return ruleDelay(appRuleSetting_.postDelay, *engine_.config().defaultPostDelay);
    }

    void LotusState::clearWord(bool forgetContext) {
        hasHistory_ = false;
        lotusEngine_->reset();
        if (forgetContext) {
            lotusEngine_->forgetContext();
        }
        oldPreBuffer_.clear();
    }

    void LotusState::startDeleting(UinputPhase phase) {
        uinputPhase_ = phase;
        engine_.setDeletingContext(&ic_);
    }

    void LotusState::stopReplacement() {
        expectedBackspaces_    = 0;
        currentBackspaceCount_ = 0;
        replacementDeadlineMs_ = 0;
        realSelect_            = false;
        uinputPhase_           = UinputPhase::Idle;
        engine_.clearDeletingContext(&ic_);
    }

    void LotusState::sendKbMsg(
        KbOp op, size_t count, uint32_t preDelay, uint32_t interval, uint32_t postDelay) {
        engine_.kbSender().send({
            .op        = op,
            .count     = count,
            .preDelay  = preDelay,
            .interval  = interval,
            .postDelay = postDelay,
        });
    }

    void LotusState::cancelPendingUinput() {
        if (!isDeleting()) {
            return;
        }
        sendKbMsg(KbOp::Cancel, 0, 0, 0, 0);
        LOTUS_INFO("Cancel the burst still pending on the uinput server");
    }

    void LotusState::abortPendingUinputReplacement() {
        if (!isDeleting()) {
            return;
        }
        cancelPendingUinput();
        // The server finishes the selection on Cancel, so the old text is always
        // fully removed: stash the replacement text for the refocus commit.
        stashedCommit_      = pendingCommitString_;
        stashedNewWord_     = oldPreBuffer_;
        uinputAbortTimeMs_  = nowMs();
        uinputAbortPending_ = !stashedCommit_.empty() || !bufferedKeys_.empty();
        pendingCommitString_.clear();
        stopReplacement();
        deletionInterruptedAt_  = 0;
        returnAfterReplacement_ = false;
        oldPreBuffer_.clear();
        hasHistory_   = false;
        deferCommits_ = isDbus();
    }

    bool LotusState::isAutofillCertain() {
        const auto& s = ic_.surroundingText();
        if (!s.isValid() || oldPreBuffer_.empty() || isChromium_) {
            return false;
        }
        const std::string_view text       = s.text();
        const unsigned int     cursor     = s.cursor();
        const unsigned int     anchor     = s.anchor();
        const size_t           buffLen    = oldPreBuffer_.length();
        const size_t           rangeStart = cursor >= buffLen ? cursor - buffLen : 0;
        const size_t           windowEnd  = cursor + buffLen;

        // Single pass over UTF-8 bytes to locate cursor, anchor, and the local window around the
        // cursor without decoding the whole document to UTF-32.
        size_t textLen    = 0;
        size_t rangeByte  = text.size();
        size_t cursorByte = text.size();
        size_t anchorByte = text.size();
        size_t windowByte = text.size();
        for (size_t i = 0; i < text.size(); ++i) {
            if ((static_cast<unsigned char>(text[i]) & 0xC0U) != 0x80U) {
                if (textLen == rangeStart) {
                    rangeByte = i;
                }
                if (textLen == cursor) {
                    cursorByte = i;
                }
                if (textLen == anchor) {
                    anchorByte = i;
                }
                if (textLen == windowEnd) {
                    windowByte = i;
                }
                ++textLen;
            }
        }

        // Surrounding text can lag behind IME state, so confirm oldPreBuffer_ is still near the
        // cursor before trusting it.
        const std::u32string window =
            lotus::utf8::decode(text.substr(rangeByte, windowByte - rangeByte));
        const size_t localCursor = cursor - rangeStart;
        const bool   sameprefix  = window.rfind(oldPreBuffer_, localCursor) != std::u32string::npos;

        // Browser autofill/autocomplete suggestion: the selection extends from the cursor
        // (common address bar behavior).
        if (cursor < anchor) {
            if (!sameprefix) {
                return false;
            }
            // A newline in the selection means a multiline editor (AI ghost text), not a
            // single-line URL/Search bar.
            const size_t p = text.find('\n', cursorByte);
            return p == std::string_view::npos || p >= anchorByte;
        }
        if (textLen == cursor) {
            realTextLen_ = static_cast<unsigned int>(textLen);
            return false;
        }
        // Gecko/Firefox: if buffLen > textLen, surrounding text is stale (async update race)
        if (buffLen > textLen) {
            return false;
        }
        // Heuristic: rapid text growth in a single-line context. Applied only when no newline is
        // present after the cursor to distinguish from AI text in editors.
        if (textLen > cursor + 1 && cursor == realTextLen_ &&
            text.find('\n', cursorByte) == std::string_view::npos && sameprefix) {
            return true;
        }
        realTextLen_ = std::max(realTextLen_, cursor);
        return false;
    }

    void LotusState::handlePreeditMode(KeyEvent& keyEvent, KeySym currentSym) {
        const uint32_t keyVal = engineKeyValue(currentSym);
        // Enter: the word in the preedit is decided as at a word break (an English word last on a
        // line is committed as its keys), then Enter goes on to the app.
        if (currentSym == FcitxKey_Return && !keyEvent.key().hasModifier()) {
            lotusEngine_->endWord();
            LOTUS_DEBUG("Preedit: Enter ends the word");
        } else if (lotusEngine_->processKey(keyVal,
                       lotus::keyStatesFromBits(
                           static_cast<uint32_t>(keyEvent.rawKey().states())))) {
            keyEvent.filterAndAccept();
        } else {
            LOTUS_DEBUG("Preedit: key not processed, forwarding (sym=" +
                std::to_string(currentSym) + ", keyVal=" + std::to_string(keyVal) + ")");
        }
        lotus::fcitx_text::commit(&ic_, lotusEngine_->takeCommit(), lastCommitTime_);
        ic_.inputPanel().reset();
        const std::u32string preeditText = lotusEngine_->preedit();
        if (!preeditText.empty()) {
            const Text text = lotus::fcitx_text::toText(preeditText);
            if (ic_.capabilityFlags().test(CapabilityFlag::Preedit)) {
                ic_.inputPanel().setClientPreedit(text);
            } else {
                ic_.inputPanel().setPreedit(text);
            }
        }
        ic_.updatePreedit();
        ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
    }

    void LotusState::performReplacement(DiffPart diffPart) {
        // WA for libreoffice (issue #162)
        // force use deleteSurroundingText func
        if (isLibreoffice_) {
            surrounding_.replace(diffPart.deletedPart, diffPart.addedPart);
            return;
        }
        const uint32_t commitMs =
            ruleDelay(appRuleSetting_.commitInterval, *engine_.config().defaultCommitInterval);
        const uint32_t interval = ruleDelay(
            appRuleSetting_.backspaceInterval, *engine_.config().defaultBackspaceInterval);
        uint32_t preDelay = 0;
        if (lastCommitTime_.time_since_epoch().count() > 0) {
            const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lastCommitTime_)
                                       .count();
            if (std::cmp_less(elapsedMs, commitMs)) {
                preDelay = static_cast<uint32_t>(commitMs - elapsedMs);
            }
        }
        LOTUS_INFO( // NOLINT
            "Perform replacement: " + lotus::utf8::encode(diffPart.deletedPart) + " -> " +
            lotus::utf8::encode(diffPart.addedPart));
        currentBackspaceCount_     = 0;
        pendingCommitString_       = diffPart.addedPart;
        expectedBackspaces_        = diffPart.deletedPart.size();
        const bool autofillCertain = isAutofillCertain();
        if (currentMode() != LotusMode::SuperSmooth && autofillCertain) {
            ++expectedBackspaces_;
        }
        const bool addressBar = isChromium_ &&
            (ic_.capabilityFlags().test(CapabilityFlag::Url) || engine_.isLikeAddressBarChromium());
        realSelect_ = (currentMode() == LotusMode::Select && !autofillCertain) ||
            (isUinputMode(currentMode()) && addressBar);
        lastSelect_ = realSelect_;
        startDeleting();

        const uint32_t post     = configuredPostDelay();
        const auto     injectMs = static_cast<int64_t>(expectedBackspaces_) * interval;
        replacementDeadlineMs_  = nowMs() + preDelay + injectMs + post + kReplacementAckSlackMs;
        replacementEchoGrace_   = static_cast<int64_t>(interval) + post + kReplacementAckSlackMs;
        // Select mode: the uinput server selects with Shift+Left instead. The trigger-key
        // compensation above still applies because the last echoed Left is swallowed; autofill
        // compensation does not.
        const std::string count = std::to_string(expectedBackspaces_);
        sendKbMsg(realSelect_ ? KbOp::Select : KbOp::Backspace, expectedBackspaces_, preDelay,
            interval, post);
        LOTUS_INFO((realSelect_ ? "Send select of " + count + " characters" :
                                  "Send " + count + " backspaces"));
    }

    bool LotusState::forwardSpecialKey(KeyEvent& keyEvent, KeySym& currentSym) {
        if (keyEvent.key().isCursorMove() || currentSym == FcitxKey_Tab ||
            currentSym == FcitxKey_KP_Tab || currentSym == FcitxKey_ISO_Left_Tab ||
            currentSym == FcitxKey_Escape || keyEvent.key().hasModifier()) {
            stopReplacement();
            pendingCommitString_.clear();
            returnAfterReplacement_ = false;
            clearWord(true);
            keyEvent.forward();
            return true;
        }
        if (currentSym == FcitxKey_Delete) {
            lotusEngine_->forgetContext();
            keyEvent.forward();
            return true;
        }
        if (currentSym >= FcitxKey_KP_0 && currentSym <= FcitxKey_KP_9) {
            currentSym = static_cast<KeySym>(FcitxKey_0 + (currentSym - FcitxKey_KP_0));
            return false;
        }
        static constexpr std::pair<KeySym, KeySym> kKeypadKeys[] = {
            {FcitxKey_KP_Add, FcitxKey_plus},
            {FcitxKey_KP_Subtract, FcitxKey_minus},
            {FcitxKey_KP_Divide, FcitxKey_slash},
            {FcitxKey_KP_Multiply, FcitxKey_asterisk},
            {FcitxKey_KP_Decimal, FcitxKey_period},
            {FcitxKey_KP_Enter, FcitxKey_Return},
            {FcitxKey_KP_Equal, FcitxKey_equal},
            {FcitxKey_KP_Space, FcitxKey_space},
        };
        for (const auto& [keypad, plain] : kKeypadKeys) {
            if (currentSym == keypad) {
                currentSym = plain;
                break;
            }
        }
        return false;
    }

    void LotusState::handleUinputMode(KeyEvent& keyEvent, KeySym currentSym) {
        if (forwardSpecialKey(keyEvent, currentSym)) {
            return;
        }
        engine_.kbSender().ensureConnected();

        if (isBackspace(currentSym)) {
            hasHistory_ = true;
            lotusEngine_->processKey(FcitxKey_BackSpace, {});
            oldPreBuffer_ = lotusEngine_->preedit();
            keyEvent.forward();
            return;
        }

        if (currentSym == FcitxKey_Return) {
            // Enter waits for the replacement and then reaches the app as a forwarded key, or,
            // with the dbus frontend (fcitx5-gtk drops forwarded keys in GTK4 apps such as
            // Ghostty), typed by the uinput server. Without either the word can only be replaced
            // through the surrounding text, which reaches the app before the Enter passed
            // through now.
            const bool canForward =
                !isDbus() || (engine_.kbSender().connected() && engine_.uinputTypesReturn());
            const bool surrounding = ic_.capabilityFlags().test(CapabilityFlag::SurroundingText) &&
                ic_.surroundingText().isValid();
            if (canForward || surrounding) {
                // the word may also rewrite the ones before it, as at a space
                lotusEngine_->setRewriteAllowed(true);
                if (!oldPreBuffer_.empty() && lotusEngine_->endWord()) {
                    const std::u32string commitStr = lotusEngine_->takeCommit();
                    // outlives the views of diffPart
                    const std::u32string shown =
                        lotusEngine_->takeRewrittenBefore() + oldPreBuffer_;
                    const DiffPart diffPart = compareAndSplitU32(shown, commitStr);
                    clearWord(true);
                    if (diffPart.deletedPart.empty() && (diffPart.addedPart.empty() || !isDbus())) {
                        // nothing to delete: Enter follows the commit on the same channel
                        lotus::fcitx_text::commit(&ic_, diffPart.addedPart, lastCommitTime_);
                        keyEvent.forward();
                    } else if (diffPart.deletedPart.empty() && canForward) {
                        // dbus: a commit made while the app's own Enter passes was seen to lose
                        // the Enter in Ghostty; the Enter follows the commit through the uinput
                        // server.
                        commitBatch_ += diffPart.addedPart;
                        keyEvent.filterAndAccept();
                        deferCommits_ = true;
                        sendReturn();
                    } else if (!canForward) {
                        // Only when the text before the cursor is the word shown (surrounding
                        // text can be stale).
                        if (surrounding_.appShows(diffPart.deletedPart)) {
                            surrounding_.replace(diffPart.deletedPart, diffPart.addedPart);
                        }
                        keyEvent.forward();
                    } else if (!engine_.kbSender().connected()) {
                        keyEvent.forward(); // no way to delete the shown word: keep it
                    } else {
                        // The uinput Backspaces arrive later than a forwarded key would: Enter
                        // waits for the replacement and is sent after its commit (see the echo
                        // handling in keyEvent).
                        returnAfterReplacement_ = true;
                        performReplacement(diffPart);
                        keyEvent.filterAndAccept();
                        LOTUS_INFO(
                            "Restore before Enter: " + lotus::utf8::encode(diffPart.deletedPart) +
                            " -> " + lotus::utf8::encode(diffPart.addedPart));
                    }
                    return;
                }
            }
            clearWord(true);
            keyEvent.forward();
            return;
        }

        const uint32_t keyCodePoint = Key::keySymToUnicode(currentSym);
        if (keyCodePoint == 0U) {
            keyEvent.forward();
            return;
        }
        const std::u32string keyText(1, static_cast<char32_t>(keyCodePoint));
        processUinputTextKey(currentSym, keyEvent.rawKey().states(), keyText, &keyEvent);
    }

    bool LotusState::processUinputTextKey(
        KeySym sym, KeyStates states, std::u32string_view keyText, KeyEvent* liveEvent) {
        lotusEngine_->setRewriteAllowed(true);
        const bool processed = lotusEngine_->processKey(
            engineKeyValue(sym), lotus::keyStatesFromBits(static_cast<uint32_t>(states)));

        const std::u32string commitStr = lotusEngine_->takeCommit();
        if (!commitStr.empty()) {
            // English restore may rewrite the words before ("thí makes" -> "this makes").
            // DiffPart holds views: the text it splits must outlive it.
            const std::u32string shown    = lotusEngine_->takeRewrittenBefore() + oldPreBuffer_;
            const DiffPart       diffPart = compareAndSplitU32(shown, commitStr);
            bool                 replacementStarted = false;
            if (!diffPart.deletedPart.empty()) {
                if (liveEvent != nullptr) {
                    performReplacement(diffPart);
                    liveEvent->filterAndAccept();
                } else {
                    flushCommitBatch();
                    performReplacement(diffPart);
                }
                replacementStarted = true;
            } else if (liveEvent != nullptr) {
                const bool wasAutoCapitalized = sym != liveEvent->rawKey().sym();
                if (!diffPart.addedPart.empty() &&
                    (keyText != diffPart.addedPart || wasAutoCapitalized)) {
                    lotus::fcitx_text::commit(&ic_, diffPart.addedPart, lastCommitTime_);
                    liveEvent->filterAndAccept();
                } else {
                    liveEvent->forward();
                }
            } else {
                commitBatch_ += diffPart.addedPart;
            }
            clearWord();
            return replacementStarted;
        }

        if (!processed) {
            if (liveEvent != nullptr) {
                if (lotusEngine_->preedit().empty()) {
                    clearWord();
                    liveEvent->forward();
                }
            } else {
                commitBatch_ += keyText;
            }
            return false;
        }

        hasHistory_ = true;
        ++realTextLen_;
        const std::u32string preeditStr = lotusEngine_->preedit();
        const DiffPart       diffPart   = compareAndSplitU32(oldPreBuffer_, preeditStr);
        if (diffPart.deletedPart.empty()) {
            if (diffPart.addedPart.empty()) {
                if (liveEvent != nullptr) {
                    liveEvent->forward();
                }
                return false;
            }
            oldPreBuffer_ = preeditStr;
            if (liveEvent != nullptr) {
                const bool wasAutoCapitalized = sym != liveEvent->rawKey().sym();
                if (wasAutoCapitalized || diffPart.addedPart != keyText) {
                    lotus::fcitx_text::commit(&ic_, diffPart.addedPart, lastCommitTime_);
                    liveEvent->filterAndAccept();
                } else {
                    liveEvent->forward();
                }
            } else {
                commitBatch_ += diffPart.addedPart;
            }
            return false;
        }

        if (!engine_.kbSender().connected()) {
            if (liveEvent != nullptr) {
                LOTUS_ERROR("Cannot connect to uinput server, commit rawkey");
                const std::string rawKey = liveEvent->key().toString();
                if (!rawKey.empty()) {
                    ic_.commitString(rawKey);
                }
            } else {
                commitBatch_ += keyText;
            }
            return false;
        }
        if (liveEvent != nullptr) {
            liveEvent->filterAndAccept();
        } else {
            flushCommitBatch();
        }
        performReplacement(diffPart);
        oldPreBuffer_ = preeditStr;
        return true;
    }

    bool LotusState::sendReturn() {
        returnAfterReplacement_ = false;
        flushCommitBatch();
        if (!isDbus() || !engine_.kbSender().connected() || !engine_.uinputTypesReturn()) {
            ic_.forwardKey(Key(FcitxKey_Return), false);
            ic_.forwardKey(Key(FcitxKey_Return), true);
            return false;
        }
        // fcitx5-gtk drops forwarded keys in GTK4 apps (Ghostty): the uinput server types the
        // Enter instead. It comes back through the app's IM after the commit just sent on the
        // same D-Bus connection, so it lands after the word; keys typed meanwhile stay buffered
        // until the anchor that follows it.
        const uint32_t post    = configuredPostDelay();
        currentBackspaceCount_ = 0;
        expectedBackspaces_    = 0;
        pendingCommitString_.clear();
        realSelect_            = false;
        replacementDeadlineMs_ = nowMs() + post + kReplacementAckSlackMs;
        replacementEchoGrace_  = post + kReplacementAckSlackMs;
        startDeleting(UinputPhase::WaitingReturnEcho);
        if (deferredCommitPending_) {
            returnAfterDeferredCommit_ = true; // the commit goes first, see scheduleDeferredCommit
        } else {
            sendKbMsg(KbOp::Return, 1, 0, 0, post);
            LOTUS_INFO("Send Return through the uinput server");
        }
        return true;
    }

    bool LotusState::handleRevertKey(KeyEvent& keyEvent) {
        // Matched on the raw key: Key::normalize() drops Shift from Shift+BackSpace.
        const auto matches = [&](const Key& k) {
            return k.sym() == keyEvent.rawKey().sym() &&
                (keyEvent.rawKey().states() & kRevertMods) == (k.states() & kRevertMods);
        };
        if (std::ranges::none_of(*engine_.config().revertKey, matches) || isDeleting()) {
            return false;
        }
        const bool uinput      = isUinputMode(currentMode()) && !shouldUseSurroundingText();
        const bool surrounding = !uinput &&
            ic_.capabilityFlags().test(CapabilityFlag::SurroundingText) &&
            ic_.surroundingText().isValid();
        if ((!uinput && !surrounding) || (uinput && !oldPreBuffer_.empty()) ||
            !lotusEngine_->revertLastSwitch()) {
            return false;
        }
        const std::u32string after    = lotusEngine_->takeCommit();
        const std::u32string before   = lotusEngine_->takeRewrittenBefore();
        const DiffPart       diffPart = compareAndSplitU32(before, after);
        if (uinput) {
            if (!engine_.kbSender().connected()) {
                return false;
            }
            if (keyEvent.rawKey().states().testAny(kRevertMods)) {
                pendingRevert_.emplace(before, after);
            } else {
                performReplacement(diffPart);
            }
        } else {
            surrounding_.replace(diffPart.deletedPart, diffPart.addedPart);
            surrounding_.invalidate(true);
        }
        engine_.saveLearned();
        LOTUS_INFO("Revert: " + lotus::utf8::encode(before) + " -> " + lotus::utf8::encode(after));
        keyEvent.filterAndAccept();
        return true;
    }

    void LotusState::switchToUinput(std::u32string_view shown) {
        surrounding_.setBroken(true);
        if (lotusEngine_->preedit() != surrounding_.word()) {
            lotusEngine_->reset();
            lotusEngine_->rebuildFromText(surrounding_.word());
        }
        oldPreBuffer_ = shown; // before the invalidation clears surrounding_.word()
        surrounding_.invalidate(true);
        hasHistory_ = true;
    }

    void LotusState::handleSurroundingText(KeyEvent& keyEvent, KeySym currentSym) {
        if (forwardSpecialKey(keyEvent, currentSym)) {
            surrounding_.invalidate(true);
            return;
        }
        const bool  supported   = ic_.capabilityFlags().test(CapabilityFlag::SurroundingText);
        const auto& surrounding = ic_.surroundingText();
        if (!supported || !surrounding.isValid()) {
            LOTUS_WARN(
                (supported ? "Surrounding text is invalid" : "Surrounding text not supported"));
            surrounding_.invalidate(true);
            keyEvent.forward();
            return;
        }

        if (isBackspace(keyEvent.rawKey().sym())) {
            lotusEngine_->reset();
            if (surrounding_.known() && !surrounding_.word().empty()) {
                surrounding_.popBack();
            } else {
                surrounding_.invalidate(true);
                lotusEngine_->forgetContext();
            }
            keyEvent.forward();
            return;
        }

        std::u32string oldWord;
        bool           keepEngine = false;
        if (surrounding_.known() && (surrounding_.softResetAt() == 0 || surrounding_.held())) {
            // No reset since our last key: our own record of the word is authoritative. The app's
            // surrounding text lags behind when typing fast, and rebuilding from it then deletes
            // or keeps the wrong characters.
            oldWord = surrounding_.word();
            // Keep the engine's own key history when it still matches, so a word break sees the
            // keys actually typed ("more"), not a rebuild of the text ("moer").
            keepEngine = !oldWord.empty() && lotusEngine_->preedit() == oldWord;
        } else {
            // First key, or the app reset/refocused (it may have changed the text): trust the app,
            // which re-sends its text on focus/reset. Only the slice before the cursor (at most
            // kMaxScanLength code points) is decoded.
            const std::string& text   = surrounding.text();
            const unsigned int cursor = std::min(surrounding.anchor(), surrounding.cursor());
            if (cursor > 0 && cursor <= lotus::utf8::length(text)) {
                auto       startIter = utf8::nextNChar(text.begin(), cursor);
                const auto endIter   = startIter;
                for (int scanCount = 0; startIter != text.begin() && scanCount < kMaxScanLength;
                    ++scanCount) {
                    auto prev = startIter;
                    --prev;
                    while (prev != text.begin() &&
                        ((static_cast<unsigned char>(*prev) & 0xC0U) == 0x80)) {
                        --prev;
                    }
                    if (isWordBreak(utf8::getChar(prev, text.end()))) {
                        break;
                    }
                    startIter = prev;
                }
                oldWord = lotus::utf8::decode(std::string(startIter, endIter));
            }
            if (surrounding_.known() && oldWord != surrounding_.word()) {
                LOTUS_DEBUG("Surrounding reseed: tracked '" +
                    lotus::utf8::encode(surrounding_.word()) + "' app '" +
                    lotus::utf8::encode(oldWord) + "'");
            }
            // The app kept what a deletion should have removed (Apple Notes on the web): use the
            // uinput server for this field, starting from the word it shows, so the next
            // replacement also repairs it.
            if (surrounding_.known() && isUinputMode(currentMode()) &&
                !surrounding_.word().empty() && oldWord.size() > surrounding_.word().size() &&
                oldWord.ends_with(surrounding_.word())) {
                LOTUS_INFO("Surrounding: the app drops deletions, use uinput");
                switchToUinput(oldWord);
                handleUinputMode(keyEvent, currentSym);
                return;
            }
        }
        surrounding_.clearSoftReset();

        if (!keepEngine) {
            lotusEngine_->reset();
            if (!oldWord.empty()) {
                lotusEngine_->rebuildFromText(oldWord);
            }
        }

        const bool           passKey = surrounding_.canPassKey(currentSym, keyEvent.rawKey().sym());
        const std::u32string keyText(1, static_cast<char32_t>(Key::keySymToUnicode(currentSym)));
        lotusEngine_->setRewriteAllowed(true);
        if (currentSym == FcitxKey_Return) {
            // Enter after a word: restore it like a word break would ("... is" + Enter, not "í"),
            // through the same channel as the Enter that follows.
            if (!oldWord.empty() && lotusEngine_->endWord()) {
                const std::u32string committed = lotusEngine_->takeCommit();
                // outlives the views of diffPart
                const std::u32string shown    = lotusEngine_->takeRewrittenBefore() + oldWord;
                const DiffPart       diffPart = compareAndSplitU32(shown, committed);
                surrounding_.replace(diffPart.deletedPart, diffPart.addedPart);
            }
            std::u32string heldDeleted;
            std::u32string heldAdded;
            if (isUinputMode(currentMode()) && engine_.kbSender().connected() &&
                surrounding_.takeUnsyncedHeldForEnter(heldDeleted, heldAdded)) {
                // The app has not reported the text this edit deletes (e.g. Messenger, xterm.js):
                // fall back to uinput and send Enter after the replacement instead of dropping it.
                LOTUS_INFO("Surrounding: Enter before app sync, use uinput");
                switchToUinput(surrounding_.word());
                returnAfterReplacement_ = true;
                performReplacement({.deletedPart = heldDeleted, .addedPart = heldAdded});
                clearWord(true);
                keyEvent.filterAndAccept();
                return;
            }
            lotusEngine_->reset();
            lotusEngine_->forgetContext();
            surrounding_.invalidate(true);
            surrounding_.sendHeldEdit(); // the restore, before the Enter
            return;
        }
        const bool processed = lotusEngine_->processKey(engineKeyValue(currentSym),
            lotus::keyStatesFromBits(static_cast<uint32_t>(keyEvent.rawKey().states())));

        if (!processed) {
            // Word break (space, punctuation...) or a key the engine doesn't take.
            lotusEngine_->reset();
            surrounding_.clearWord();
            // Elsewhere printable keys go through the same channel as replacements (commit), so a
            // passed key and a following deleteSurroundingText never reach the app out of order.
            const uint32_t cp = keyText[0];
            if (keyEvent.rawKey().states().testAny(KeyStates{KeyState::Ctrl, KeyState::Alt,
                    KeyState::Super, KeyState::Hyper, KeyState::Meta}) ||
                cp < 0x20 || cp == 0x7F) {
                surrounding_.invalidate(true);
                keyEvent.forward();
                return;
            }
            if (passKey) {
                keyEvent.forward();
                return;
            }
            surrounding_.replace({}, keyText);
            keyEvent.filterAndAccept();
            return;
        }

        const std::u32string committed = lotusEngine_->takeCommit();
        const std::u32string preedit   = lotusEngine_->preedit();
        const std::u32string newWord   = committed + preedit;
        if (!committed.empty()) {
            lotusEngine_->reset();
        }
        // English restore may rewrite the words before ("thí makes" -> "this makes").
        oldWord = lotusEngine_->takeRewrittenBefore() + oldWord;

        const DiffPart diffPart = compareAndSplitU32(oldWord, newWord);
        const bool     passed =
            passKey && diffPart.deletedPart.empty() && diffPart.addedPart == keyText;
        if (!passed) {
            surrounding_.replace(diffPart.deletedPart, diffPart.addedPart);
        }
        LOTUS_DEBUG("Surrounding: '" + lotus::utf8::encode(oldWord) + "' -> '" +
            lotus::utf8::encode(newWord) + "' del=" + std::to_string(diffPart.deletedPart.size()));

        // Keep only the part after the last word break as the tracked word. After a commit that is
        // the engine's own preedit: the engine also breaks words at characters this tracker keeps
        // ("~/.config/fcitx5/profile", "max_tokens"), and a tracked word longer than the preedit
        // made the next key rebuild the engine from the text, losing the keys typed.
        std::u32string tracked = committed.empty() ? newWord : preedit;
        for (size_t i = tracked.size(); i > 0; --i) {
            if (isWordBreak(static_cast<uint32_t>(tracked[i - 1]))) {
                tracked.erase(0, i);
                break;
            }
        }
        surrounding_.setWord(std::move(tracked));
        if (!passed) {
            keyEvent.filterAndAccept();
        }
    }

    void LotusState::handleOffModeMacro(KeyEvent& keyEvent, KeySym currentSym) {
        if (forwardSpecialKey(keyEvent, currentSym)) {
            return;
        }
        engine_.kbSender().ensureConnected();

        if (isBackspace(currentSym)) {
            lotusEngine_->processKey(FcitxKey_BackSpace, {});
            oldPreBuffer_ = lotusEngine_->preedit();
            keyEvent.forward();
            return;
        }

        if (currentSym == FcitxKey_Return) {
            if (!oldPreBuffer_.empty()) {
                lotusEngine_->reset();
                oldPreBuffer_.clear();
            }
            keyEvent.forward();
            return;
        }

        const uint32_t       keyCodePoint = Key::keySymToUnicode(currentSym);
        const std::u32string keyText      = keyCodePoint != 0U ?
                 std::u32string(1, static_cast<char32_t>(keyCodePoint)) :
                 std::u32string{};
        const bool           processed    = lotusEngine_->processKey(engineKeyValue(currentSym),
                         lotus::keyStatesFromBits(static_cast<uint32_t>(keyEvent.rawKey().states())));

        const std::u32string commitStr = lotusEngine_->takeCommit();
        if (processed && !commitStr.empty()) {
            // Without a macro the engine only confirms the typed text: forward the trigger key.
            if (commitStr != oldPreBuffer_ + keyText) {
                LOTUS_INFO("Macro expansion: '" + lotus::utf8::encode(oldPreBuffer_) + "' -> '" +
                    lotus::utf8::encode(commitStr) + "'");
                // Try uinput replacement first, fallback to deleteSurroundingText, then plain
                // commit
                if (engine_.kbSender().connected() && !oldPreBuffer_.empty()) {
                    performReplacement({.deletedPart = oldPreBuffer_, .addedPart = commitStr});
                } else {
                    const bool canDelete =
                        ic_.capabilityFlags().test(CapabilityFlag::SurroundingText) &&
                        ic_.surroundingText().isValid();
                    surrounding_.replace(canDelete ? oldPreBuffer_ : U"", commitStr);
                }
                keyEvent.filterAndAccept();
            } else {
                keyEvent.forward();
            }
            oldPreBuffer_.clear();
            hasHistory_ = false;
            return;
        }

        if (processed) {
            // Engine processed the key (building shadow state)
            oldPreBuffer_ = lotusEngine_->preedit();
        } else if (!commitStr.empty()) {
            // Engine committed old text but didn't process the new key
            oldPreBuffer_.clear();
            hasHistory_ = false;
        } else if (!oldPreBuffer_.empty()) {
            lotusEngine_->reset();
            oldPreBuffer_.clear();
        }
        keyEvent.forward();
    }

    void LotusState::keyEvent(KeyEvent& keyEvent) {
        assert(lotusEngine_);
        const KeySym rawSym = keyEvent.rawKey().sym();
        // fcitx5 exposes modifiers only per key event, so the addon keeps the running Shift
        // state itself to answer "is Shift held right now" at replay time. Known limitation: a
        // single boolean tracks both Shift keys; releasing either clears it.
        if (rawSym == FcitxKey_Shift_L || rawSym == FcitxKey_Shift_R) {
            shiftHeld_ = !keyEvent.isRelease();
        }
        // The revert waits for the last modifier to go up (a release carries the state before
        // it), or goes first before another key.
        const bool revertNow = keyEvent.isRelease() ?
            !(keyEvent.rawKey().states() & kRevertMods & ~Key::keySymToStates(rawSym)) :
            !keyEvent.rawKey().isModifier();
        if (pendingRevert_ && revertNow) {
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access): pendingRevert_ is checked above
            const auto [before, after] = *std::exchange(pendingRevert_, std::nullopt);
            performReplacement(compareAndSplitU32(before, after));
        }
        if (currentMode() == LotusMode::Preedit) {
            if (keyEvent.rawKey().check(FcitxKey_Shift_L) ||
                keyEvent.rawKey().check(FcitxKey_Shift_R)) {
                return;
            }
        } else {
            if (keyEvent.rawKey().isModifier() && !isDeleting()) {
                shortcuts_.handleModifierForMacroSkip(keyEvent,
                    engine_.config().macroSkipTriggerModifier.value(),
                    *engine_.config().enableMacro, *lotusEngine_);
                return;
            }
            shortcuts_.cancelModifierTap();
        }
        if (keyEvent.isRelease()) {
            return;
        }
        // A key typed before the deferred commit went out would reach the app first ("ái" as
        // "iá"): it is replayed right after the commit.
        if (deferredCommitPending_ && !Key::keySymToUTF8(rawSym).empty()) {
            bufferedKeys_.push({.sym = rawSym, .state = keyEvent.rawKey().states()});
            keyEvent.filterAndAccept();
            return;
        }
        if (surrounding_.held()) {
            const bool surroundPath = currentMode() == LotusMode::SurroundingText ||
                (isUinputMode(currentMode()) && shouldUseSurroundingText());
            surrounding_.flushHeldIfNeeded(rawSym, keyEvent.rawKey().states(), surroundPath);
        }

        if (!engine_.kbSender().connected()) {
            LOTUS_WARN("Cannot connect to uinput server, reconnecting....");
            engine_.kbSender().ensureConnected();
        }
        finishOverdueReplacement();

        if (!isDeleting() && engine_.consumeMouseClicked()) {
            surrounding_.invalidate(true);
            surrounding_.setBroken(false);
            clearAllBuffers();
        }

        if (uinputAbortPending_) {
            uinputAbortPending_ = false;
            // Stale abort: the context stayed away too long, likely a real application switch.
            const bool stale = uinputAbortTimeMs_ != 0 && nowMs() - uinputAbortTimeMs_ > 2000;
            if (stale) {
                LOTUS_INFO("Drop the replacement aborted at focus out: it went stale");
            }
            const bool restore = !stale && !stashedCommit_.empty();
            if (restore) {
                // The server-side Cancel finished the selection: the replacement text belongs at
                // the cursor.
                commitBatch_ += stashedCommit_;
                oldPreBuffer_ = stashedNewWord_;
                hasHistory_   = !stashedNewWord_.empty();
            } else {
                // Nothing to put back; the buffered keys replay as fresh input.
                stashedCommit_.clear();
                stashedNewWord_.clear();
                uinputAbortTimeMs_ = 0;
                clearWord();
            }
            deferCommits_ = isDbus();
            if (!bufferedKeys_.empty()) {
                replayBufferedKeys();
            }
            flushCommitBatch();
            if (restore) {
                LOTUS_INFO("Commit the replacement text aborted at focus out");
            }
        }

        KeySym currentSym = rawSym;
        // Shortcuts must not change sentence capitalization state. Ignore the side effects of the
        // backspaces of an automated replacement.
        if (*engine_.config().autoCapitalizeAfterPunctuation && currentMode() != LotusMode::Off &&
            !keyEvent.key().hasModifier() && !(isDeleting() && isBackspace(currentSym)) &&
            currentSym != FcitxKey_Pause) {
            shortcuts_.applyAutoCapitalize(keyEvent, currentSym);
        }

        if (isDeleting()) {
            // In Select mode the uinput server emits Shift+Left, so the echoed Left presses are
            // the selection signal. The final one is swallowed so the app only sees the count it
            // should select.
            const bool isPause = currentSym == FcitxKey_Pause;
            if (isBackspace(currentSym) || isPause ||
                (realSelect_ && currentSym == FcitxKey_Left)) {
                if (!isPause && realTextLen_ > 0) {
                    --realTextLen_;
                }
                if (!isPause) {
                    // Re-arm the deadline so a slow burst is never abandoned. The echo reaches the
                    // app to clear autofill/old text or extend the selection. Only the anchor
                    // closes the burst: some GTK apps forward a backspace twice.
                    currentBackspaceCount_ =
                        std::min(currentBackspaceCount_ + 1, expectedBackspaces_);
                    replacementDeadlineMs_ = nowMs() + replacementEchoGrace_;
                    return;
                }
                // The anchor closes the burst even if echoes are lost: wait for the app to
                // settle, commit the pending replacement string, swallow the final echo and
                // replay buffered keys.
                commitBatch_ += pendingCommitString_;
                pendingCommitString_.clear();
                deferCommits_ = isDbus();
                stopReplacement();
                keyEvent.filterAndAccept();
                if (returnAfterReplacement_ && sendReturn()) {
                    return; // the buffered keys follow the Enter's anchor
                }
                flushAndReplay();
            } else if (uinputPhase_ == UinputPhase::WaitingReturnEcho &&
                currentSym == FcitxKey_Return) {
                // The Enter the uinput server typed: let it through and wait for its anchor.
                uinputPhase_ = UinputPhase::WaitingReturnAnchor;
            } else if (realSelect_ && currentSym == FcitxKey_Delete) {
                keyEvent.forward();
            } else {
                // Buffer incoming keys during the short uinput replacement burst to prevent them
                // from interfering with backspaces and the pending commit. Some non-text keys may
                // be consumed during this window. Forwarding them immediately could change the
                // cursor before replacement completes. This is a known limitation of the
                // fast-typing buffer. The modifier is not decided here: at press time the echo
                // counter is a racy proxy for the uinput server's Shift hold in Select mode. The
                // raw event is buffered and the modifier is chosen when the key is popped for
                // replay, see replayBufferedKeys().
                if (!Key::keySymToUTF8(currentSym).empty()) {
                    LOTUS_WARN("Typing so fast, add key to queue");
                    bufferedKeys_.push({.sym = currentSym, .state = keyEvent.rawKey().states()});
                }
                keyEvent.filterAndAccept();
            }
            return;
        }

        if (currentMode() != LotusMode::Off && currentMode() != LotusMode::Emoji &&
            handleRevertKey(keyEvent)) {
            return;
        }

        if (currentMode() != LotusMode::Off) {
            if (const auto match = shortcuts_.checkDoubleKey(keyEvent, currentSym,
                    *engine_.config().doubleSpaceToPeriod,
                    *engine_.config().doubleHyphenToEmDash)) {
                keyEvent.filterAndAccept();
                if (currentMode() == LotusMode::SurroundingText) {
                    surrounding_.replace(
                        match->replacement.deletedPart, match->replacement.addedPart);
                } else {
                    performReplacement(match->replacement);
                }
                LOTUS_INFO(match->logMsg);
                if (match->endsSentence && *engine_.config().autoCapitalizeAfterPunctuation) {
                    shortcuts_.markSentenceEnd();
                }
                return;
            }
        }

        // English restore may rewrite earlier words only where committed text can be deleted;
        // handleUinputMode and handleSurroundingText allow it.
        lotusEngine_->setRewriteAllowed(false);
        switch (currentMode()) {
            case LotusMode::Smooth:
            case LotusMode::SuperSmooth:
            case LotusMode::Select: {
                if (!shouldUseSurroundingText()) {
                    handleUinputMode(keyEvent, currentSym);
                    break;
                }
                // The app reports the text around the cursor (browsers, GTK text fields): replace
                // through the input method protocol instead of injected Backspaces, so deletion
                // and commit travel together and cannot race or be dropped.
                if (!oldPreBuffer_.empty()) {
                    clearWord();
                }
                handleSurroundingText(keyEvent, currentSym);
                break;
            }
            case LotusMode::SurroundingText:
                handleSurroundingText(keyEvent, currentSym);
                break;
            case LotusMode::Preedit:
                handlePreeditMode(keyEvent, currentSym);
                break;
            case LotusMode::Emoji:
                emoji_.handleKey(keyEvent);
                break;
            default: {
                if (*engine_.config().enableMacroInOffMode && *engine_.config().enableMacro) {
                    handleOffModeMacro(keyEvent, currentSym);
                }
                break;
            }
        }

        // Re-enable macro when the current word ends (engine preedit empty).
        shortcuts_.syncMacroSkip(
            lotusEngine_->preedit().empty(), *engine_.config().enableMacro, *lotusEngine_);
    }

    void LotusState::finishOverdueReplacement() {
        if (replacementDeadlineMs_ == 0 || nowMs() < replacementDeadlineMs_) {
            return;
        }
        replacementDeadlineMs_ = 0;
        if (!isDeleting()) {
            return;
        }

        cancelPendingUinput();
        LOTUS_WARN("Replacement ack timed out, finishing without the remaining backspace echoes");
        commitBatch_ += pendingCommitString_;
        pendingCommitString_.clear();
        if (uinputPhase_ == UinputPhase::WaitingReturnEcho) {
            // The server typed no Enter (an older server without KbOp::Return): forwarding is all
            // that is left, which GTK4 apps drop.
            engine_.setUinputTypesReturn(false);
            LOTUS_WARN("No Return from the uinput server (older than the addon?), forwarding it");
            ic_.forwardKey(Key(FcitxKey_Return), false);
            ic_.forwardKey(Key(FcitxKey_Return), true);
        }
        deletionInterruptedAt_ = 0;
        stopReplacement();
        const bool returned = returnAfterReplacement_ && sendReturn();
        clearWord();
        if (returned) {
            return;
        }
        deferCommits_ = isDbus();
        flushAndReplay();
    }

    bool LotusState::shouldUseSurroundingText() const {
        if (!*engine_.config().autoSurroundingText) {
            return false;
        }
        // Never switch path while an injected replacement is still in flight.
        if (isDeleting() || surrounding_.broken()) {
            return false;
        }
        // GNOME Shell / Mutter <= 46 aborts the session (meta-wayland-text-input.c:
        // assertion failed: before >= start) if a text-input-v3 app clears or shortens its
        // buffer while delete_surrounding_text is in flight over D-Bus.
        if (ic_.program() == "gnome-shell" && engine_.hasUnsafeGnomeSurroundingText()) {
            LOTUS_DEBUG("Auto surrounding: GNOME Shell < 47, use uinput");
            return false;
        }
        const auto flags = ic_.capabilityFlags();
        // Terminals and other apps that never send their text stay on uinput.
        const auto& surrounding = ic_.surroundingText();
        if (!flags.test(CapabilityFlag::SurroundingText) || !surrounding.isValid()) {
            return false;
        }
        // Password fields: let the uinput path (and its own guards) decide.
        if (flags.test(CapabilityFlag::Password) || flags.test(CapabilityFlag::Sensitive)) {
            return false;
        }
        // Chromium address bar: inline autocomplete keeps a selection after the cursor, and
        // deleteSurroundingText first eats that selection, leaving one character too many
        // ("chans" -> "chaán"). The uinput path already handles it with Select.
        if (flags.test(CapabilityFlag::Url) || engine_.isLikeAddressBarChromium()) {
            LOTUS_DEBUG("Auto surrounding: Chromium address bar, use uinput");
            return false;
        }
        if (surrounding.anchor() != surrounding.cursor()) {
            LOTUS_DEBUG("Auto surrounding: selection present, use uinput");
            return false;
        }
        return true;
    }

    void LotusState::reset(bool isFocusOut) {
        if (isFocusOut) {
            surrounding_.sendHeldEdit();
        }
        if (isFocusOut && isUinputMode(currentMode())) {
            deferredFocusOut_ = true;
            deliverPendingCommits();
            resetMacroSkip();
            ic_.inputPanel().reset();
            return;
        }
        deferredFocusOut_ = false;
        resetNow(isFocusOut);
    }

    void LotusState::resetNow(bool isFocusOut) {
        realTextLen_ = static_cast<unsigned int>(utf8::length(ic_.surroundingText().text()));
        if (isDeleting()) {
            return;
        }
        deliverPendingCommits();
        resetMacroSkip();

        shortcuts_.reset(!isFocusOut);
        clearWord(true);
        if (!isDbus()) {
            clearAllBuffers(!isFocusOut);
        }

        switch (currentMode()) {
            case LotusMode::Preedit:
            case LotusMode::Emoji: {
                ic_.inputPanel().reset();
                ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
                ic_.updatePreedit();
                break;
            }
            case LotusMode::SurroundingText:
            case LotusMode::Smooth:
            case LotusMode::SuperSmooth:
            case LotusMode::Select:
                ic_.inputPanel().reset();
                break;
            default:
                break;
        }
    }

    void LotusState::flushDeferredFocusOut() {
        if (!deferredFocusOut_) {
            return;
        }
        deferredFocusOut_ = false;
        resetNow(true);
    }

    void LotusState::cancelDeferredFocusOut() {
        deferredFocusOut_ = false;
    }

    void LotusState::commitBuffer() {
        deliverPendingCommits();
        switch (currentMode()) {
            case LotusMode::Preedit: {
                ic_.inputPanel().reset();
                ic_.inputPanel().setClientPreedit(Text());
                ic_.inputPanel().setPreedit(Text());
                ic_.updatePreedit();
                ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
                lotusEngine_->commitPreedit();
                lotus::fcitx_text::commit(&ic_, lotusEngine_->takeCommit(), lastCommitTime_);
                lotusEngine_->reset();
                ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
                ic_.updatePreedit();
                break;
            }
            case LotusMode::Smooth:
            case LotusMode::SurroundingText:
            case LotusMode::SuperSmooth:
            case LotusMode::Select:
                lotusEngine_->reset();
                break;
            default:
                break;
        }
    }

    void LotusState::clearAllBuffers(bool keepSentenceState) {
        deliverPendingCommits();
        LOTUS_DEBUG("Clear all buffers");
        if (isDeleting()) {
            return;
        }
        resetMacroSkip();
        surrounding_.invalidate(false);
        pendingRevert_.reset();
        oldPreBuffer_.clear();
        hasHistory_         = false;
        uinputAbortPending_ = false;
        stashedCommit_.clear();
        stashedNewWord_.clear();
        uinputAbortTimeMs_     = 0;
        expectedBackspaces_    = 0;
        currentBackspaceCount_ = 0;
        replacementDeadlineMs_ = 0;
        pendingCommitString_.clear();
        emoji_.clear();
        bufferedKeys_.clear();
        shortcuts_.reset(keepSentenceState);
        lotusEngine_->reset();
        lotusEngine_->forgetContext();
    }

    bool LotusState::isEmptyHistory() const {
        return !hasHistory_;
    }

    void LotusState::scheduleDeferredCommit() {
        if (deferredCommitPending_) {
            return;
        }
        deferredCommitPending_ = true;
        deferredCommitTimer_   = engine_.instance()->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, now(CLOCK_MONOTONIC), 0, [this](EventSourceTime*, uint64_t) {
                deferredCommitPending_ = false;
                deferCommits_          = false;
                commitBatch_           = std::move(deferredCommitText_);
                deferredCommitText_.clear();
                if (uinputPhase_ != UinputPhase::WaitingReturnEcho) {
                    replayBufferedKeys(); // else after the Enter the uinput server types
                }
                flushCommitBatch();
                requestDeferredReturn();
                return false;
            });
    }

    void LotusState::requestDeferredReturn() {
        if (!returnAfterDeferredCommit_) {
            return;
        }
        returnAfterDeferredCommit_ = false;
        if (uinputPhase_ != UinputPhase::WaitingReturnEcho) {
            return; // the burst was given up meanwhile
        }
        const uint32_t post    = configuredPostDelay();
        replacementDeadlineMs_ = nowMs() + post + kReplacementAckSlackMs;
        sendKbMsg(KbOp::Return, 1, 0, 0, post);
        LOTUS_INFO("Send Return through the uinput server, after the commit");
    }

    void LotusState::flushCommitBatch() {
        if (commitBatch_.empty()) {
            return;
        }
        if (deferCommits_) {
            deferredCommitText_ += commitBatch_;
            commitBatch_.clear();
            scheduleDeferredCommit();
            return;
        }
        lotus::fcitx_text::commit(&ic_, commitBatch_, lastCommitTime_);
        commitBatch_.clear();
    }

    void LotusState::deliverPendingCommits() {
        deferCommits_ = false;
        if (!deferredCommitText_.empty()) {
            commitBatch_ += deferredCommitText_;
            deferredCommitText_.clear();
            deferredCommitPending_ = false;
        }
        flushCommitBatch();
        requestDeferredReturn();
    }

    void LotusState::flushAndReplay() {
        if (deferCommits_) {
            flushCommitBatch();
            if (!bufferedKeys_.empty()) {
                scheduleDeferredCommit(); // replays them, also after a burst without commit (Enter)
            }
            return;
        }
        replayBufferedKeys();
        flushCommitBatch();
    }

    void LotusState::replayBufferedKeys() {
        const bool stripSelectShift = lastSelect_;
        LOTUS_INFO("Starting replay buffered keys");
        while (!bufferedKeys_.empty()) {
            const KeyEntry entry = bufferedKeys_.pop();
            auto           sym   = static_cast<KeySym>(entry.sym);
            KeyStates      state(entry.state);
            // The modifier is chosen at pop time, not at press time. Replay runs after the
            // replacement burst finished, so the uinput server has already released the synthetic
            // Shift it held for the Shift+Left selection. A stored Shift bit is therefore stripped
            // unless Shift is still physically held right now (tracked live from key events),
            // which means the user is holding it for a genuine capital letter. Backspace-driven
            // modes never touch Shift, so their state is replayed untouched.
            // Known limitation: Shift is sampled at replay time, not press time. A capital typed
            // with Shift during the burst is replayed as lowercase if Shift was released before
            // the replay runs.
            if (stripSelectShift && state.test(KeyState::Shift) && !shiftHeld_) {
                sym   = unshiftKeySym(sym);
                state = state.unset(KeyState::Shift);
            }
            if (sym == FcitxKey_Return || sym == FcitxKey_KP_Enter) {
                // Typed during a replacement: the word before it is decided as at a word break,
                // and Enter goes to the app as a key (committing "\r" as text submits nothing).
                std::u32string shown;
                std::u32string commitStr;
                DiffPart       diffPart; // views into shown and commitStr
                if (!oldPreBuffer_.empty() && lotusEngine_->endWord()) {
                    commitStr = lotusEngine_->takeCommit();
                    shown     = lotusEngine_->takeRewrittenBefore() + oldPreBuffer_;
                    diffPart  = compareAndSplitU32(shown, commitStr);
                }
                clearWord(true);
                if (!diffPart.deletedPart.empty() && engine_.kbSender().connected()) {
                    flushCommitBatch();
                    // Enter follows the replacement; remaining keys stay queued for the next
                    // replay cycle.
                    returnAfterReplacement_ = true;
                    performReplacement(diffPart);
                    return;
                }
                commitBatch_ += diffPart.addedPart;
                if (sendReturn()) {
                    return; // the rest follows the Enter's anchor
                }
                continue;
            }
            const uint32_t keyCodePoint = Key::keySymToUnicode(sym);
            if (keyCodePoint == 0U) {
                continue;
            }
            const std::u32string keyText(1, static_cast<char32_t>(keyCodePoint));
            if (processUinputTextKey(sym, state, keyText, nullptr)) {
                return; // remaining keys stay queued for the next replay cycle
            }
        }
        LOTUS_INFO("Replay buffered keys done");
    }

    void LotusState::forgetShiftState() {
        shiftHeld_ = false;
    }

    void LotusState::resetMacroSkip() {
        shortcuts_.resetMacroSkip(*engine_.config().enableMacro, *lotusEngine_);
    }

} // namespace fcitx
