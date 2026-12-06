/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */
#include "text-shortcuts.h"

#include "key_processor.h"
#include "log.h"

#include <fcitx-utils/keysym.h>

namespace fcitx {

    void TextShortcuts::handleModifierForMacroSkip(const KeyEvent& keyEvent,
        MacroSkipTriggerModifier trigger, bool enableMacro, lotus::KeyProcessor& processor) {
        if (trigger == MacroSkipTriggerModifier::Disabled || !enableMacro) {
            return;
        }
        // Left and right keysyms of Shift, Ctrl and Alt are adjacent.
        KeySym left = FcitxKey_Alt_L;
        if (trigger == MacroSkipTriggerModifier::Shift) {
            left = FcitxKey_Shift_L;
        } else if (trigger == MacroSkipTriggerModifier::Ctrl) {
            left = FcitxKey_Control_L;
        }
        const KeySym rawSym    = keyEvent.rawKey().sym();
        const bool   isTrigger = rawSym == left || rawSym == left + 1;
        if (!isTrigger) {
            trackingModifierTap_ = false;
        } else if (!keyEvent.isRelease()) {
            trackingModifierTap_ = true;
        } else if (trackingModifierTap_) {
            trackingModifierTap_ = false;
            macroSkip_           = true;
            processor.setMacroEnabled(false);
            LOTUS_INFO("Macro skip enabled for next word");
        }
    }

    void TextShortcuts::syncMacroSkip(
        bool preeditEmpty, bool enableMacro, lotus::KeyProcessor& processor) {
        if (macroSkip_ && preeditEmpty) {
            macroSkip_ = false;
            processor.setMacroEnabled(enableMacro);
        }
    }

    void TextShortcuts::resetMacroSkip(bool enableMacro, lotus::KeyProcessor& processor) {
        trackingModifierTap_ = false;
        macroSkip_           = false;
        processor.setMacroEnabled(enableMacro);
    }

    void TextShortcuts::applyAutoCapitalize(KeyEvent& keyEvent, KeySym& currentSym) {
        if (shouldCapitalize_) {
            if (currentSym >= FcitxKey_a && currentSym <= FcitxKey_z) {
                currentSym = static_cast<KeySym>(currentSym - (FcitxKey_a - FcitxKey_A));
                keyEvent.setKey(Key(currentSym, keyEvent.rawKey().states()));
                shouldCapitalize_ = false;
            } else if (currentSym != FcitxKey_space) {
                shouldCapitalize_ = false;
            }
        }
        switch (currentSym) {
            case FcitxKey_period:
            case FcitxKey_exclam:
            case FcitxKey_question:
                isPrevPunctuation_ = true;
                break;
            case FcitxKey_Return:
            case FcitxKey_KP_Enter:
                shouldCapitalize_  = true;
                isPrevPunctuation_ = false;
                break;
            case FcitxKey_space:
                if (isPrevPunctuation_) {
                    shouldCapitalize_  = true;
                    isPrevPunctuation_ = false;
                }
                break;
            default:
                isPrevPunctuation_ = false;
                break;
        }
    }

    bool TextShortcuts::stepDoubleKey(const KeyEvent& keyEvent, bool isKey, bool& prev) {
        if (!isKey || keyEvent.key().hasModifier()) {
            prev = false;
            return false;
        }
        if (!prev) {
            prev = true;
            return false;
        }
        prev = false;
        return true;
    }

    std::optional<DoubleKeyMatch> TextShortcuts::checkDoubleKey(
        const KeyEvent& keyEvent, KeySym currentSym, bool doubleSpace, bool doubleHyphen) {
        if (doubleSpace &&
            stepDoubleKey(keyEvent, currentSym == FcitxKey_space || currentSym == FcitxKey_KP_Space,
                isPrevSpace_)) {
            return DoubleKeyMatch{
                .replacement  = {.deletedPart = U" ", .addedPart = U". "},
                .logMsg       = "Commit: . ",
                .endsSentence = true,
            };
        }
        if (doubleHyphen &&
            stepDoubleKey(keyEvent,
                currentSym == FcitxKey_minus || currentSym == FcitxKey_KP_Subtract,
                isPrevHyphen_)) {
            return DoubleKeyMatch{
                .replacement  = {.deletedPart = U"-", .addedPart = U"—"},
                .logMsg       = "Commit: — (em-dash)",
                .endsSentence = false,
            };
        }
        return std::nullopt;
    }

    void TextShortcuts::reset(bool keepSentenceState) {
        isPrevSpace_  = false;
        isPrevHyphen_ = false;
        if (!keepSentenceState) {
            shouldCapitalize_  = false;
            isPrevPunctuation_ = false;
        }
    }

} // namespace fcitx
