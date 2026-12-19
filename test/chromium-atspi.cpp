// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file chromium-atspi.cpp
 * @brief Simulate late Chromium registration and Omnibox focus on a private AT-SPI bus.
 */
#include "window-focus-tracker.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <systemd/sd-bus.h>
#include <thread>

namespace {
    using Bus                  = std::unique_ptr<sd_bus, decltype(&sd_bus_close_unref)>;
    constexpr auto kRoot       = "/org/a11y/atspi/accessible/root";
    constexpr auto kAccessible = "org.a11y.atspi.Accessible";

    struct Registry {
        const char* browser = nullptr;
        int         scans   = 0;
        int         probes  = 0;
    };

    int handleMethod(sd_bus_message* message, void* data, sd_bus_error*) {
        auto& registry = *static_cast<Registry*>(data);
        if (sd_bus_message_is_method_call(message, "org.a11y.atspi.Registry", "RegisterEvent")) {
            return sd_bus_reply_method_return(message, "");
        }
        if (sd_bus_message_is_method_call(message, kAccessible, "GetChildren")) {
            // The initial scan and first retry see no browser. Two roots for the same
            // connection on the next retry must trigger only one GetRelationSet.
            if (++registry.scans < 3 || !registry.browser) {
                return sd_bus_reply_method_return(message, "a(so)", 0);
            }
            return sd_bus_reply_method_return(
                message, "a(so)", 2, registry.browser, kRoot, registry.browser, kRoot);
        }
        if (sd_bus_message_is_method_call(message, kAccessible, "GetRelationSet")) {
            ++registry.probes;
            return sd_bus_reply_method_return(message, "");
        }
        if (sd_bus_message_is_method_call(message, kAccessible, "GetAttributes")) {
            return sd_bus_reply_method_return(message, "a{ss}", 1, "class", "OmniboxView");
        }
        return 0;
    }

    Bus connectBus(Registry& registry) {
        sd_bus*   raw    = nullptr;
        const int result = sd_bus_open_user(&raw);
        Bus       bus(raw, sd_bus_close_unref);
        if (result < 0 || sd_bus_add_filter(bus.get(), nullptr, handleMethod, &registry) < 0) {
            bus.reset();
        }
        return bus;
    }
} // namespace

int main(int argc, char** argv) {
    // Only serve the mock registry on the bus created by the CTest launcher.
    const char* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (argc != 2 || std::string_view(argv[1]) != "--private-bus" || !address) {
        std::fprintf(stderr, "Run with dbus-run-session -- chromium_atspi --private-bus\n");
        return 1;
    }
    setenv("AT_SPI_BUS_ADDRESS", address, 1);
    Registry registry;
    auto     service = connectBus(registry);
    if (!service || sd_bus_request_name(service.get(), "org.a11y.atspi.Registry", 0) < 0) {
        std::fprintf(stderr, "FAIL cannot start private AT-SPI registry\n");
        return 1;
    }
    Bus                       browser(nullptr, sd_bus_close_unref);
    fcitx::WindowFocusTracker tracker;
    tracker.start();

    // Process requests on the main thread while the real tracker runs on its worker.
    const auto waitFor = [&](const char* step, auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            if (ready()) {
                return true;
            }
            if (sd_bus_process(service.get(), nullptr) < 0 ||
                (browser && sd_bus_process(browser.get(), nullptr) < 0)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::fprintf(
            stderr, "FAIL %s (scans=%d, probes=%d)\n", step, registry.scans, registry.probes);
        return false;
    };
    if (!waitFor("initial scan", [&] {
            return registry.scans == 1;
        })) {
        return 1;
    }
    // A new bus owner appears after the initial scan. The executable name starts
    // with chromium so the real /proc/<pid>/comm lookup identifies this connection.
    browser = connectBus(registry);
    if (!browser || sd_bus_get_unique_name(browser.get(), &registry.browser) < 0 ||
        !waitFor("retry after late registration", [&] {
            return registry.probes > 0;
        })) {
        return 1;
    }
    const auto focusChanged = [&](bool focused) {
        if (sd_bus_emit_signal(browser.get(), kRoot, "org.a11y.atspi.Event.Object", "StateChanged",
                "si", "focused", static_cast<int>(focused)) < 0) {
            std::fprintf(stderr, "FAIL sending AT-SPI focus change\n");
            return false;
        }
        return waitFor(focused ? "Omnibox focus" : "Omnibox blur", [&] {
            return tracker.isLikeAddressBarChromium() == focused;
        });
    };
    if (!focusChanged(true) || !focusChanged(false) ||
        sd_bus_emit_signal(browser.get(), kRoot, "org.a11y.atspi.Event.Focus", "Focus", "") < 0 ||
        !waitFor("Omnibox refocus", [&] {
            return tracker.isLikeAddressBarChromium();
        })) {
        return 1;
    }
    if (registry.probes != 1 || registry.scans != 3) {
        std::fprintf(stderr, "FAIL expected one probe after two retries\n");
        return 1;
    }
    registry.browser = nullptr;
    browser.reset();
    if (!waitFor("clear focus on disconnect", [&] {
            return !tracker.isLikeAddressBarChromium();
        })) {
        return 1;
    }
    return 0;
}
