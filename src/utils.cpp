/*
 * SPDX-FileCopyrightText: 2025 Võ Ngô Hoàng Thành <thanhpy2009@gmail.com>
 * SPDX-FileCopyrightText: 2026 Nguyễn Hoàng Kỳ  <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */
#include "utils.h"
#include "common-fd-guard.h"
#include "log.h"
#include "utf8.h"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpath.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputcontext.h>
#include <pwd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <vector>

std::atomic<fcitx::LotusMode> g_realMode{fcitx::LotusMode::Smooth};

namespace fcitx {
    FCITX_DEFINE_LOG_CATEGORY(lotusLog, "vanh", fcitx::LogLevel::NoLog);
} // namespace fcitx

void setRealMode(fcitx::LotusMode mode) {
    g_realMode.store(mode, std::memory_order_release);
}

std::string buildSocketPath(std::string_view fileName) {
    struct passwd  pwd{};
    struct passwd* result  = nullptr;
    long           bufSize = sysconf(_SC_GETPW_R_SIZE_MAX);
    if (bufSize == -1) {
        bufSize = 16384;
    }
    std::vector<char> buf(bufSize);
    const int         res  = getpwuid_r(getuid(), &pwd, buf.data(), bufSize, &result);
    const std::string user = res == 0 && result != nullptr ? result->pw_name : "unknown";
    const std::string ns   = lotusSocketNamespace(user);
    if (!lotusIsValidSocketNamespace(ns)) {
        return {};
    }
    std::string path = lotusSocketBaseDir();
    path += '/';
    path += ns;
    path += '/';
    path += fileName;
    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        return {};
    }
    return path;
}

std::optional<uid_t> lookupUserUid(const char* name) {
    if (name == nullptr || *name == '\0') {
        return std::nullopt;
    }
    struct passwd  pwd{};
    struct passwd* result  = nullptr;
    long           bufSize = sysconf(_SC_GETPW_R_SIZE_MAX);
    if (bufSize == -1) {
        bufSize = 16384;
    }
    std::vector<char> buf(bufSize);
    int               res = 0;
    while ((res = getpwnam_r(name, &pwd, buf.data(), buf.size(), &result)) == ERANGE &&
        buf.size() < (1U << 20)) {
        buf.resize(buf.size() * 2);
    }
    if (res != 0 || result == nullptr) {
        return std::nullopt;
    }
    return result->pw_uid;
}

std::optional<uid_t> expectedServerUid() {
    const char* override_value = std::getenv(VANH_SERVER_UID_ENV);
    if (override_value != nullptr && *override_value != '\0') {
        const std::string_view text(override_value);
        uid_t                  uid = 0;
        const auto [end, ec]       = std::from_chars(text.data(), text.data() + text.size(), uid);
        if (ec != std::errc{} || end != text.data() + text.size()) {
            return std::nullopt;
        }
        return uid;
    }
    return lookupUserUid(LOTUS_UINPUT_PROXY_USER);
}

bool verifyServerPeer(int fd, std::string_view label) {
    struct ucred cred{};
    socklen_t    credLen = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &credLen) != 0) {
        LOTUS_ERROR(
            "Failed to get the peer credentials of the " << label << ": " << std::strerror(errno));
        return false;
    }
    const auto expected = expectedServerUid();
    if (!expected) {
        LOTUS_ERROR("Refusing the " << label << ": the uinput server user " LOTUS_UINPUT_PROXY_USER
                                    << " does not exist");
        return false;
    }
    if (cred.uid != *expected) {
        LOTUS_ERROR("Refusing the "
            << label << ": its owner has UID " << cred.uid << " (PID " << cred.pid
            << "), not the uinput server user " LOTUS_UINPUT_PROXY_USER " (UID " << *expected
            << ")");
        return false;
    }
    return true;
}

int connectServerSocket(const std::string& path, bool nonBlocking, std::string_view label) {
    sockaddr_un address{};
    if (path.empty() || path.size() >= sizeof(address.sun_path)) {
        LOTUS_ERROR("Invalid path of the " << label << ": " << path);
        return -1;
    }
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.data(), path.size());
    const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size() + 1);

    const int  type = SOCK_SEQPACKET | SOCK_CLOEXEC | (nonBlocking ? SOCK_NONBLOCK : 0);
    FdGuard    sock(socket(AF_UNIX, type, 0));
    if (!sock.isValid()) {
        LOTUS_ERROR("Failed to create the " << label << ": " << std::strerror(errno));
        return -1;
    }
    if (connect(sock.get(), reinterpret_cast<const sockaddr*>(&address), length) != 0) {
        LOTUS_ERROR(
            "Failed to connect to the " << label << " " << path << ": " << std::strerror(errno));
        return -1;
    }
    if (!verifyServerPeer(sock.get(), label)) {
        return -1;
    }
    return sock.release();
}

std::string lotusConfigDir() {
#if LOTUS_USE_MODERN_FCITX_API
    const auto config =
        fcitx::StandardPaths::global().userDirectory(fcitx::StandardPathsType::Config);
    return (config / "fcitx5" / "conf").string();
#else
    const auto config =
        fcitx::StandardPath::global().userDirectory(fcitx::StandardPath::Type::Config);
    return config + "/fcitx5/conf";
#endif
}

int64_t nowMs() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

bool isBackspace(uint32_t sym) {
    return sym == 8 || sym == FcitxKey_BackSpace;
}

uint32_t engineKeyValue(uint32_t sym) {
    const uint32_t codePoint = fcitx::Key::keySymToUnicode(static_cast<fcitx::KeySym>(sym));
    return codePoint >= 0x20U ? codePoint : sym;
}

bool isUinputMode(fcitx::LotusMode mode) {
    // Constant set, so unlike the configurable shortcuts elsewhere a static
    // table stays correct.
    static const auto modes = std::to_array<fcitx::LotusMode>({
        fcitx::LotusMode::Smooth,
        fcitx::LotusMode::SuperSmooth,
        fcitx::LotusMode::Select,
    });
    return std::ranges::find(modes, mode) != modes.end();
}

bool isChromiumProgram(std::string_view program) {
    static const auto names = std::to_array<std::string_view>({
        "chrome",
        "chromium",
        "brave",
        "edge",
        "vivaldi",
        "opera",
        "cromite",
        "helium",
        "thorium",
        "slimjet",
        "yandex",
    });
    return std::ranges::any_of(names, [program](std::string_view name) {
        return program.find(name) != std::string_view::npos;
    });
}

DiffPart compareAndSplitU32(std::u32string_view oldText, std::u32string_view newText) {
    auto [itA, itB] = std::ranges::mismatch(oldText, newText);
    size_t offset   = std::distance(oldText.begin(), itA);
    return {.deletedPart = oldText.substr(offset), .addedPart = newText.substr(offset)};
}

std::string_view utf8SliceBeforeCursor(std::string_view text, size_t cursor, size_t maxCodePoints) {
    size_t endByte = text.size();
    size_t cp      = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0U) != 0x80U) {
            if (cp == cursor) {
                endByte = i;
                break;
            }
            ++cp;
        }
    }
    size_t startByte = endByte;
    size_t taken     = 0;
    while (startByte > 0 && taken < maxCodePoints) {
        --startByte;
        if ((static_cast<unsigned char>(text[startByte]) & 0xC0U) != 0x80U) {
            ++taken;
        }
    }
    return text.substr(startByte, endByte - startByte);
}

bool utf8EndsWithBeforeCursor(std::string_view text, size_t cursor, std::u32string_view suffix) {
    if (suffix.empty()) {
        return true;
    }
    if (cursor < suffix.size()) {
        return false;
    }
    size_t endByte = text.size();
    size_t cp      = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0U) != 0x80U) {
            if (cp == cursor) {
                endByte = i;
                break;
            }
            ++cp;
        }
    }
    if (cp < cursor) {
        return false;
    }
    size_t startByte = endByte;
    size_t taken     = 0;
    while (startByte > 0 && taken < suffix.size()) {
        --startByte;
        if ((static_cast<unsigned char>(text[startByte]) & 0xC0U) != 0x80U) {
            ++taken;
        }
    }
    return taken == suffix.size() &&
        lotus::utf8::decode(text.substr(startByte, endByte - startByte)) == suffix;
}

std::string getFrontendName(fcitx::InputContext* ic) {
    return ic == nullptr ? "unknown" : ic->frontend();
}

bool isGnomeShellRelay(fcitx::InputContext* ic) {
    if (ic == nullptr) {
        return false;
    }
    if (ic->program() == "gnome-shell") {
        return true;
    }
    if (!ic->program().empty() || getFrontendName(ic) != "ibus") {
        return false;
    }
    return getEnv("XDG_CURRENT_DESKTOP").find("GNOME") != std::string::npos;
}

std::string getEnv(const std::string& name) {
    const char* value = std::getenv(name.c_str());
    return value != nullptr ? value : "";
}
