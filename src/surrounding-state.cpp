/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */
#include "surrounding-state.h"

#include "engine.h"
#include "fcitx-text.h"
#include "log.h"

#include <algorithm>
#include <fcitx-utils/keysym.h>
#include <thread>
#include <utility>

namespace fcitx {

    namespace {
        /// Least time between two surrounding edits (GNOME Shell merges closer ones).
        constexpr int64_t kSurroundingPaceMs = 30;
        /// Longest wait for the app to show the text an edit deletes, and how often to look.
        constexpr int64_t kSurroundingSyncMs = 200;
        constexpr int64_t kSurroundingPollMs = 5;
    } // namespace

    SurroundingState::SurroundingState(LotusEngine& engine, InputContext& ic,
        std::chrono::steady_clock::time_point& lastCommitTime, FallbackCallback onFallback) :
        engine_(engine), ic_(ic), lastCommitTime_(lastCommitTime),
        onFallback_(std::move(onFallback)) {}

    void SurroundingState::replace(std::u32string_view deleted, std::u32string_view added) {
        // GNOME Shell relays text-input-v3 apps (native Wayland Brave, GTK4) and turns the
        // deletion into bytes with the text the app last reported. Sent before the app reports
        // the previous edit, it deletes the wrong bytes and the app drops it: "ở" after "ơ"
        // became "ơở", "được" became "đươcợc". An edit waits until kSurroundingPaceMs after the
        // previous one and until the app shows the text it deletes, at most kSurroundingSyncMs;
        // the edits made meanwhile join it, so the app gets them as one exact edit.
        const int64_t nowAt = nowMs();
        if (!held_ &&
            (ic_.program() != "gnome-shell" ||
                (nowAt - lastEditMs_ >= kSurroundingPaceMs && appShows(deleted)))) {
            if (!deleted.empty()) {
                const int n = static_cast<int>(deleted.size());
                ic_.deleteSurroundingText(-n, n);
            }
            lotus::fcitx_text::commit(&ic_, added, lastCommitTime_);
            lastEditMs_ = nowAt;
            return;
        }
        const size_t eaten = std::min(deleted.size(), heldAdded_.size());
        heldAdded_.resize(heldAdded_.size() - eaten);
        heldDeleted_.insert(0, deleted.substr(0, deleted.size() - eaten));
        heldAdded_ += added;
        if (held_) {
            return;
        }
        held_             = true;
        heldSinceMs_      = nowAt;
        const uint64_t at = now(CLOCK_MONOTONIC) +
            static_cast<uint64_t>(std::max<int64_t>(lastEditMs_ + kSurroundingPaceMs - nowAt, 0)) *
                1000;
        if (heldTimer_) {
            heldTimer_->setTime(at);
            heldTimer_->setOneShot();
            return;
        }
        heldTimer_ = engine_.instance()->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, at, 1000, [this](EventSourceTime* source, uint64_t) {
                const bool shown = !held_ || appShows(heldDeleted_);
                if (!shown && nowMs() - heldSinceMs_ < kSurroundingSyncMs) {
                    source->setTime(now(CLOCK_MONOTONIC) + kSurroundingPollMs * 1000);
                    source->setOneShot();
                } else if (shown || !isUinputMode(currentMode()) ||
                    !engine_.kbSender().connected()) {
                    sendHeldEdit();
                } else {
                    // The app does not show what the edit deletes (Messenger on facebook.com
                    // keeps reporting an empty field): GNOME Shell would drop the deletion. The
                    // field goes through the uinput server, starting with this edit.
                    LOTUS_INFO("Surrounding: the app does not show its text, use uinput");
                    held_                        = false;
                    const std::u32string deleted = std::exchange(heldDeleted_, {});
                    const std::u32string added   = std::exchange(heldAdded_, {});
                    onFallback_(word_, {.deletedPart = deleted, .addedPart = added});
                }
                return true;
            });
    }

    bool SurroundingState::appShows(std::u32string_view deleted) const {
        const auto& st = ic_.surroundingText();
        return deleted.empty() ||
            (st.isValid() && st.anchor() == st.cursor() &&
                utf8EndsWithBeforeCursor(st.text(), st.cursor(), deleted));
    }

    void SurroundingState::sendHeldEdit() {
        if (!held_) {
            return;
        }
        held_                        = false;
        const std::u32string deleted = std::exchange(heldDeleted_, {});
        const std::u32string added   = std::exchange(heldAdded_, {});
        if (!deleted.empty() && ic_.program() == "gnome-shell" && !appShows(deleted)) {
            // Mutter <= 46 aborts GNOME Shell (assertion failed: before >= start) when a
            // deletion reaches past the start of the text the app last reported, and newer
            // Mutter still deletes the wrong bytes when the text does not match.
            LOTUS_WARN("Surrounding: drop held edit, app does not show text to delete");
            return;
        }
        // Sent early for a key that reaches the app another way (forwarded keys do not reach
        // apps through GNOME Shell, so the key cannot wait instead): block for the rest of the
        // pace, at most kSurroundingPaceMs.
        const int64_t wait = lastEditMs_ + kSurroundingPaceMs - nowMs();
        if (wait > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(wait));
        }
        if (!deleted.empty()) {
            const int n = static_cast<int>(deleted.size());
            ic_.deleteSurroundingText(-n, n);
        }
        lotus::fcitx_text::commit(&ic_, added, lastCommitTime_);
        lastEditMs_ = nowMs();
    }

    bool SurroundingState::takeUnsyncedHeldForEnter(
        std::u32string& deleted, std::u32string& added) {
        if (!held_ || heldDeleted_.empty() || ic_.program() != "gnome-shell" ||
            appShows(heldDeleted_)) {
            return false;
        }
        held_   = false;
        deleted = std::exchange(heldDeleted_, {});
        added   = std::exchange(heldAdded_, {});
        return true;
    }

    void SurroundingState::flushHeldIfNeeded(KeySym rawSym, KeyStates states, bool surroundPath) {
        if (!held_) {
            return;
        }
        // A printable key joins the held edit; any other key would reach the app before it.
        const uint32_t cp = Key::keySymToUnicode(rawSym);
        // Enter joins its restore to it first, see handleSurroundingText().
        const bool enter = rawSym == FcitxKey_Return && surroundPath;
        if ((cp < 0x20 && !enter) || cp == 0x7F || !surroundPath ||
            states.testAny(KeyStates{
                KeyState::Ctrl, KeyState::Alt, KeyState::Super, KeyState::Hyper, KeyState::Meta})) {
            sendHeldEdit();
        }
    }

    void SurroundingState::onMouseClick() {
        // The click may move the cursor, so a held surrounding edit cannot wait for the app nor
        // fall back to uinput backspaces, which would delete at the new cursor. It goes now if
        // the app shows what it deletes; else GNOME Shell would drop the deletion ("nao" became
        // "naoào "), so the edit is dropped.
        if (!appShows(heldDeleted_)) {
            LOTUS_INFO("Click: drop the held surrounding edit");
            held_ = false;
            heldDeleted_.clear();
            heldAdded_.clear();
        }
        sendHeldEdit();
    }

    void SurroundingState::invalidate(bool hard) {
        if (hard || !known_) {
            known_ = false;
            word_.clear();
            softResetAt_ = 0;
            return;
        }
        // Soft: a reset/focus bounce. Chromium bounces focus on every key in some editors,
        // so keep the tracked word if typing resumes right away.
        softResetAt_ = nowMs();
    }

    bool SurroundingState::canPassKey(KeySym currentSym, KeySym rawSym) const {
        // Through GNOME Shell a key that only adds itself reaches the app as the key: some fields
        // drop the text committed to them. The deletions wait for the app to show it, see
        // replace(); right after an edit the key joins it so they arrive in order.
        return ic_.program() == "gnome-shell" && !held_ &&
            nowMs() - lastEditMs_ >= kSurroundingPaceMs && currentSym == rawSym;
    }

} // namespace fcitx
