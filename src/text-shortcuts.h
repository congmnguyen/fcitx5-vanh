/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */

/**
 * @file text-shortcuts.h
 * @brief Sentence auto-capitalization, double-key shortcuts, and macro-skip modifier tap state.
 */

#ifndef _SRC_TEXT_SHORTCUTS_H_
#define _SRC_TEXT_SHORTCUTS_H_

#include "config.h"
#include "utils.h"

#include <fcitx/event.h>
#include <optional>

namespace lotus {
    class KeyProcessor;
}

namespace fcitx {

    /**
     * @brief Replacement triggered by a double-key shortcut (double space or double hyphen).
     */
    struct DoubleKeyMatch {
        DiffPart    replacement;
        const char* logMsg       = nullptr;
        bool        endsSentence = false;
    };

    /**
     * @brief Per-context state for auto-capitalization, double-key shortcuts, and macro skip.
     */
    class TextShortcuts {
      public:
        /**
         * @brief Tracks modifier taps for skipping macro expansion on the next word.
         * @param keyEvent Incoming key press or release event.
         * @param trigger Configured modifier that activates macro skip.
         * @param enableMacro Whether macros are globally enabled.
         * @param processor Engine key processor to toggle macro expansion on.
         */
        void handleModifierForMacroSkip(const KeyEvent& keyEvent, MacroSkipTriggerModifier trigger,
            bool enableMacro, lotus::KeyProcessor& processor);

        /**
         * @brief Cancels an in-progress modifier tap when a non-modifier key arrives.
         */
        void cancelModifierTap() {
            trackingModifierTap_ = false;
        }

        /**
         * @brief Re-enables macros once the current word ends.
         * @param preeditEmpty Whether the engine preedit is now empty.
         * @param enableMacro Configured macro enabled flag.
         * @param processor Engine key processor.
         */
        void syncMacroSkip(bool preeditEmpty, bool enableMacro, lotus::KeyProcessor& processor);

        /**
         * @brief Clears macro-skip state and re-syncs the engine macro setting.
         * @param enableMacro Configured macro enabled flag.
         * @param processor Engine key processor.
         */
        void resetMacroSkip(bool enableMacro, lotus::KeyProcessor& processor);

        /**
         * @brief Applies sentence capitalization to @p currentSym and updates sentence state.
         * @param keyEvent Incoming key event (updated when capitalized).
         * @param currentSym Current key symbol, uppercased in place when triggered.
         */
        void applyAutoCapitalize(KeyEvent& keyEvent, KeySym& currentSym);

        /**
         * @brief Marks the next word for capitalization after a synthetic sentence end.
         */
        void markSentenceEnd() {
            isPrevPunctuation_ = true;
            shouldCapitalize_  = true;
        }

        /**
         * @brief Checks and advances double-space and double-hyphen shortcut state.
         * @param keyEvent Incoming key event.
         * @param currentSym Current key symbol.
         * @param doubleSpace Whether double-space-to-period is enabled.
         * @param doubleHyphen Whether double-hyphen-to-em-dash is enabled.
         * @return Replacement details when a shortcut fires, or nullopt.
         */
        std::optional<DoubleKeyMatch> checkDoubleKey(
            const KeyEvent& keyEvent, KeySym currentSym, bool doubleSpace, bool doubleHyphen);

        /**
         * @brief Resets shortcut state.
         * @param keepSentenceState Keep sentence capitalization state across non-focus-out resets.
         */
        void reset(bool keepSentenceState);

      private:
        static bool stepDoubleKey(const KeyEvent& keyEvent, bool isKey, bool& prev);

        bool        isPrevSpace_         = false;
        bool        isPrevHyphen_        = false;
        bool        shouldCapitalize_    = false;
        bool        isPrevPunctuation_   = false;
        bool        trackingModifierTap_ = false;
        bool        macroSkip_           = false;
    };

} // namespace fcitx

#endif // _SRC_TEXT_SHORTCUTS_H_
