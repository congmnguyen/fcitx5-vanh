/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */

/**
 * @file surrounding-state.h
 * @brief Surrounding-text word tracking and GNOME Shell edit pacing for one input context.
 */

#ifndef _SRC_SURROUNDING_STATE_H_
#define _SRC_SURROUNDING_STATE_H_

#include "utils.h"

#include <chrono>
#include <cstdint>
#include <fcitx-utils/event.h>
#include <fcitx/inputcontext.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace fcitx {
    class LotusEngine;

    /**
     * @brief Manages surrounding-text word tracking, GNOME Shell pacing, and broken-field fallback.
     */
    class SurroundingState {
      public:
        /// Callback invoked when GNOME Shell reports an empty/stale field and fallback to uinput
        /// is required: receives the shown word and the pending replacement diff.
        using FallbackCallback = std::function<void(std::u32string_view shown, DiffPart diff)>;

        /**
         * @brief Constructs surrounding-text state bound to an engine and input context.
         * @param engine Owning engine (event loop + uinput connection status).
         * @param ic Target input context.
         * @param lastCommitTime Shared commit timestamp updated on text commits.
         * @param onFallback Invoked if GNOME Shell fails to echo deleted text and uinput takes
         *        over.
         */
        SurroundingState(LotusEngine& engine, InputContext& ic,
            std::chrono::steady_clock::time_point& lastCommitTime, FallbackCallback onFallback);

        /**
         * @brief Deletes text before the cursor through the IM protocol, then commits.
         * @param deleted Text to delete before the cursor.
         * @param added Text to commit.
         */
        void replace(std::u32string_view deleted, std::u32string_view added);

        /**
         * @brief True when the app reports @p deleted right before the cursor (or it is empty).
         * @param deleted Expected suffix before the cursor.
         * @return True if matched or empty.
         */
        [[nodiscard]] bool appShows(std::u32string_view deleted) const;

        /**
         * @brief Sends any surrounding edit held back for GNOME Shell pacing.
         */
        void sendHeldEdit();

        /**
         * @brief Takes a held GNOME Shell edit whose deleted text the app still has not reported,
         *        so Enter can fall back to uinput instead of dropping the replacement.
         * @param deleted Receives the pending deleted text.
         * @param added Receives the pending added text.
         * @return True when an unsynced held edit was extracted.
         */
        bool takeUnsyncedHeldForEnter(std::u32string& deleted, std::u32string& added);

        /**
         * @brief Flushes a held edit before a key that reaches the app outside the surrounding
         *        path.
         * @param rawSym Incoming raw keysym.
         * @param states Incoming modifier states.
         * @param surroundPath True when the current key will be handled by surrounding text.
         */
        void flushHeldIfNeeded(KeySym rawSym, KeyStates states, bool surroundPath);

        /**
         * @brief Handles a mouse click: flushes or drops any held edit depending on what the app
         *        shows.
         */
        void onMouseClick();

        /**
         * @brief Forgets the tracked surrounding word.
         * @param hard False keeps it across a short focus bounce.
         */
        void invalidate(bool hard);

        /**
         * @brief True when GNOME Shell can receive a plain forwarded key without racing an edit.
         * @param currentSym Effective keysym.
         * @param rawSym Raw keysym from the event.
         * @return True if the key can be forwarded directly.
         */
        [[nodiscard]] bool                  canPassKey(KeySym currentSym, KeySym rawSym) const;

        [[nodiscard]] const std::u32string& word() const {
            return word_;
        }
        [[nodiscard]] bool known() const {
            return known_;
        }
        [[nodiscard]] int64_t softResetAt() const {
            return softResetAt_;
        }
        [[nodiscard]] bool held() const {
            return held_;
        }
        [[nodiscard]] bool broken() const {
            return broken_;
        }

        void setWord(std::u32string word) {
            word_  = std::move(word);
            known_ = true;
        }
        void clearWord() {
            word_.clear();
            known_ = true;
        }
        void popBack() {
            if (!word_.empty()) {
                word_.pop_back();
            }
        }
        void clearSoftReset() {
            softResetAt_ = 0;
        }
        void setBroken(bool broken) {
            broken_ = broken;
        }

      private:
        LotusEngine&  engine_; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
        InputContext& ic_;     // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
        // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members)
        std::chrono::steady_clock::time_point& lastCommitTime_;
        FallbackCallback                       onFallback_;

        std::u32string                         word_;
        bool                                   known_       = false;
        int64_t                                softResetAt_ = 0;
        bool                                   held_        = false;
        int64_t                                heldSinceMs_ = 0;
        std::u32string                         heldDeleted_;
        std::u32string                         heldAdded_;
        int64_t                                lastEditMs_ = 0;
        std::unique_ptr<EventSourceTime>       heldTimer_;
        bool                                   broken_ = false;
    };

} // namespace fcitx

#endif // _SRC_SURROUNDING_STATE_H_
