/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ  <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */
#include "candidates.h"
#include "emoji-handler.h"

namespace fcitx {

    EmojiCandidateWord::EmojiCandidateWord(Text text, EmojiHandler* handler, EmojiEntry entry) :
        CandidateWord(std::move(text)), handler_(*handler), entry_(std::move(entry)) {}

    void EmojiCandidateWord::select(InputContext* /*inputContext*/) const {
        handler_.selectEntry(entry_);
    }

    AppModeCandidateWord::AppModeCandidateWord(
        Text text, std::function<void(InputContext*)> callback) :
        CandidateWord(std::move(text)), callback_(std::move(callback)) {}

    void AppModeCandidateWord::select(InputContext* ic) const {
        callback_(ic);
    }

} // namespace fcitx
