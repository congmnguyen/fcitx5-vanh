/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */

/**
 * @file emoji-handler.h
 * @brief Emoji picker input handling and candidate UI for one input context.
 */

#ifndef _SRC_EMOJI_HANDLER_H_
#define _SRC_EMOJI_HANDLER_H_

#include "emoji-entry.h"

#include <chrono>
#include <fcitx/inputcontext.h>
#include <string>
#include <vector>

namespace fcitx {
    class CommonCandidateList;
    class LotusEngine;

    /**
     * @brief Manages emoji search buffer, candidate navigation, and selection for one context.
     */
    class EmojiHandler {
      public:
        /**
         * @brief Constructs an emoji handler bound to an engine and input context.
         * @param engine Owning engine providing the emoji loader.
         * @param ic Target input context.
         * @param lastCommitTime Shared commit timestamp updated on text commits.
         */
        EmojiHandler(LotusEngine& engine, InputContext& ic,
            std::chrono::steady_clock::time_point& lastCommitTime);

        /**
         * @brief Processes a key event while Emoji mode is active.
         * @param keyEvent Incoming key event.
         */
        void handleKey(KeyEvent& keyEvent);

        /**
         * @brief Refreshes the emoji search preedit and candidate list UI.
         */
        void updatePreedit();

        /**
         * @brief Commits a chosen emoji entry, records history, and refreshes the panel.
         * @param entry Selected emoji entry.
         */
        void selectEntry(const EmojiEntry& entry);

        /**
         * @brief Clears the search buffer and cached candidates.
         */
        void clear();

      private:
        void          updatePageStatus(CommonCandidateList& commonList);

        LotusEngine&  engine_; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
        InputContext& ic_;     // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
        // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members)
        std::chrono::steady_clock::time_point& lastCommitTime_;
        std::u32string                         buffer_;
        std::vector<EmojiEntry>                candidates_;
    };

} // namespace fcitx

#endif // _SRC_EMOJI_HANDLER_H_
