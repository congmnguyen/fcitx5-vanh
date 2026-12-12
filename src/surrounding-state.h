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

#include <cstdint>
#include <fcitx-utils/event.h>
#include <fcitx/inputcontext.h>
#include <memory>
#include <string>
#include <string_view>

namespace fcitx {
    class LotusState;

    /**
     * @brief Manages surrounding-text word tracking, GNOME Shell pacing, and broken-field fallback.
     */
    class SurroundingState {
      public:
        explicit SurroundingState(LotusState& state);

        void               replace(std::u32string_view deleted, std::u32string_view added);
        [[nodiscard]] bool appShows(std::u32string_view deleted) const;
        void               sendHeldEdit();
        bool               deferEnter();
        [[nodiscard]] bool enterPending() const {
            return enterPending_;
        }
        void               flushHeldIfNeeded(KeySym rawSym, KeyStates states, bool surroundPath);
        void               invalidate(bool hard);
        [[nodiscard]] bool canPassKey(KeySym currentSym, KeySym rawSym) const;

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
        void           apply(std::u32string_view deleted, std::u32string_view added);
        void           fallback();

        LotusState&    state_; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
        InputContext&  ic_;    // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
        bool           enterPending_ = false;
        std::u32string word_;
        bool           known_       = false;
        int64_t        softResetAt_ = 0;
        bool           held_        = false;
        int64_t        heldSinceMs_ = 0;
        std::u32string heldDeleted_;
        std::u32string heldAdded_;
        int64_t        lastEditMs_ = 0;
        std::unique_ptr<EventSourceTime> heldTimer_;
        bool                             broken_ = false;
    };

} // namespace fcitx

#endif // _SRC_SURROUNDING_STATE_H_
