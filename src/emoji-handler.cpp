/*
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */
#include "emoji-handler.h"

#include "candidates.h"
#include "emoji.h"
#include "engine.h"
#include "fcitx-text.h"
#include "log.h"
#include "utf8.h"
#include "utils.h"

#include <algorithm>
#include <cassert>
#include <fcitx-utils/keysym.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputpanel.h>
#include <fcitx/userinterface.h>

namespace fcitx {

    EmojiHandler::EmojiHandler(LotusEngine& engine, InputContext& ic,
        std::chrono::steady_clock::time_point& lastCommitTime) :
        engine_(engine), ic_(ic), lastCommitTime_(lastCommitTime) {}

    void EmojiHandler::clear() {
        buffer_.clear();
        candidates_.clear();
    }

    void EmojiHandler::selectEntry(const EmojiEntry& entry) {
        ic_.commitString(entry.output);
        LOTUS_INFO("Emoji committed: " + entry.output);

        engine_.emojiLoader().recordHistory(entry);

        clear();

        ic_.inputPanel().reset();
        ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
        updatePreedit();
    }

    void EmojiHandler::updatePageStatus(CommonCandidateList& commonList) {
        assert(!commonList.empty());
        const int         pageSize   = commonList.pageSize();
        const int         totalPages = (commonList.totalSize() + pageSize - 1) / pageSize;
        const std::string status = _("Page ") + std::to_string(commonList.currentPage() + 1) + "/" +
            std::to_string(totalPages);
        ic_.inputPanel().setAuxDown(Text(status));
    }

    void EmojiHandler::handleKey(KeyEvent& keyEvent) {
        const KeySym currentSym = keyEvent.rawKey().sym();
        const bool   isCtrlBackspace =
            isBackspace(currentSym) && ((keyEvent.rawKey().states() & KeyState::Ctrl) != 0U);
        if (keyEvent.key().hasModifier() && !isCtrlBackspace) {
            keyEvent.forward();
            return;
        }

        auto commonList =
            std::dynamic_pointer_cast<CommonCandidateList>(ic_.inputPanel().candidateList());
        if (commonList && currentSym >= FcitxKey_1 && currentSym <= FcitxKey_9) {
            const int globalIndex =
                (commonList->currentPage() * commonList->pageSize()) + (currentSym - FcitxKey_1);
            if (globalIndex < commonList->totalSize()) {
                commonList->candidateFromAll(globalIndex).select(&ic_);
                keyEvent.filterAndAccept();
                return;
            }
        }

        if (commonList && !commonList->empty()) {
            const int globalCursorIndex = commonList->globalCursorIndex();
            const int totalSize         = commonList->totalSize();
            const int currentPage       = commonList->currentPage();
            const int pageSize          = commonList->pageSize();
            const int localCursorIndex  = globalCursorIndex - (currentPage * pageSize);
            bool      handled           = false;
            switch (currentSym) {
                case FcitxKey_Tab:
                case FcitxKey_Down: {
                    if (localCursorIndex < pageSize - 1 && globalCursorIndex < totalSize - 1) {
                        commonList->setGlobalCursorIndex(globalCursorIndex + 1);
                    } else {
                        commonList->setGlobalCursorIndex(currentPage * pageSize);
                    }
                    handled = true;
                    break;
                }
                case FcitxKey_ISO_Left_Tab:
                case FcitxKey_Up: {
                    if (localCursorIndex > 0) {
                        commonList->setGlobalCursorIndex(globalCursorIndex - 1);
                    } else {
                        commonList->setGlobalCursorIndex(
                            std::min((currentPage * pageSize) + pageSize - 1, totalSize - 1));
                    }
                    handled = true;
                    break;
                }
                case FcitxKey_Page_Down:
                case FcitxKey_Right: {
                    handled = commonList->hasNext();
                    if (handled) {
                        commonList->next();
                        commonList->setGlobalCursorIndex(commonList->currentPage() * pageSize);
                    }
                    break;
                }
                case FcitxKey_Page_Up:
                case FcitxKey_Left: {
                    handled = commonList->hasPrev();
                    if (handled) {
                        commonList->prev();
                        commonList->setGlobalCursorIndex(commonList->currentPage() * pageSize);
                    }
                    break;
                }
                default:
                    break;
            }
            if (handled) {
                updatePageStatus(*commonList);
                ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
                keyEvent.filterAndAccept();
                return;
            }
        }

        if (isBackspace(currentSym)) {
            if (!buffer_.empty()) {
                if (isCtrlBackspace) {
                    buffer_.clear();
                } else {
                    buffer_.pop_back();
                }
                keyEvent.filterAndAccept();
            } else {
                keyEvent.forward();
            }
            updatePreedit();
            return;
        }

        switch (currentSym) {
            case FcitxKey_space:
            case FcitxKey_Return: {
                if (commonList && !commonList->empty()) {
                    commonList->candidateFromAll(commonList->globalCursorIndex()).select(&ic_);
                    keyEvent.filterAndAccept();
                } else if (currentSym == FcitxKey_Return && !buffer_.empty()) {
                    lotus::fcitx_text::commit(&ic_, buffer_, lastCommitTime_);
                    buffer_.clear();
                    updatePreedit();
                    keyEvent.filterAndAccept();
                } else {
                    keyEvent.forward();
                }
                return;
            }
            case FcitxKey_Escape: {
                clear();
                ic_.inputPanel().reset();
                ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
                keyEvent.filterAndAccept();
                return;
            }
            default:
                break;
        }

        const uint32_t codePoint = Key::keySymToUnicode(currentSym);
        if (codePoint == 0U) {
            keyEvent.forward();
            return;
        }
        buffer_.push_back(static_cast<char32_t>(codePoint));
        keyEvent.filterAndAccept();
        updatePreedit();
    }

    void EmojiHandler::updatePreedit() {
        if (buffer_.empty()) {
            candidates_ = engine_.emojiLoader().history();
            if (candidates_.empty()) {
                ic_.inputPanel().reset();
                ic_.updatePreedit();
                ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
                return;
            }
            ic_.inputPanel().setClientPreedit(Text());
            ic_.inputPanel().setPreedit(Text());
        } else {
            candidates_ = engine_.emojiLoader().search(lotus::utf8::encode(buffer_));
            Text preeditText;
            preeditText.append(lotus::utf8::encode(buffer_), TextFormatFlag::Underline);
            preeditText.setCursor(static_cast<int>(preeditText.textLength()));
            ic_.inputPanel().setPreedit(preeditText);
        }

        if (candidates_.empty()) {
            ic_.inputPanel().setCandidateList(nullptr);
        } else {
            auto candidateList = std::make_unique<CommonCandidateList>();
            candidateList->setLayoutHint(CandidateLayoutHint::Vertical);
            candidateList->setPageSize(9);
            for (size_t i = 0; i < candidates_.size(); ++i) {
                const EmojiEntry& entry = candidates_[i];
                Text              displayLabel;
                displayLabel.append(std::to_string((i % 9) + 1) + ": " +
                        (buffer_.empty() ? entry.output : entry.trigger + " " + entry.output),
                    TextFormatFlag::NoFlag);
                candidateList->append(
                    std::make_unique<EmojiCandidateWord>(displayLabel, this, entry));
            }
            candidateList->setGlobalCursorIndex(0);
            auto& list = *candidateList;
            ic_.inputPanel().setCandidateList(std::move(candidateList));
            updatePageStatus(list);
        }
        ic_.updatePreedit();
        ic_.updateUserInterface(UserInterfaceComponent::InputPanel);
    }

} // namespace fcitx
