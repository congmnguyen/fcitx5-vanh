// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file plasma-theme.cpp
 * @brief Check the panel colour independently of the desktop running the tests.
 */
#include "plasma-theme.h"
#include "test-input-context.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

int main() {
    namespace fs = std::filesystem;
    configureTestPaths("fcitx5-vanh-plasma-theme");
    const fs::path home       = std::getenv("HOME");
    const auto     systemData = home / "system-data";
    setenv("XDG_CONFIG_DIRS", (home / "system-config").c_str(), 1);
    setenv("XDG_DATA_DIRS", systemData.c_str(), 1);
    const auto     paths  = fcitx::plasmaThemeSearchPathsFromEnv();
    const fs::path config = home / "config";
    const fs::path data   = home / "data";
    const auto     check  = [&](const char* step, std::optional<bool> expected) {
        if (fcitx::isPlasmaPanelDark(paths) == expected) {
            return true;
        }
        std::fprintf(stderr, "FAIL Plasma panel colour: %s\n", step);
        return false;
    };
    const auto write = [](const fs::path& path, std::string_view contents) {
        fs::create_directories(path.parent_path());
        std::ofstream file(path);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file << contents;
        file.close();
    };

    if (!fcitx::isKdePlasmaSession("ubuntu:KDE") || fcitx::isKdePlasmaSession("KDE-like")) {
        std::fprintf(stderr, "FAIL KDE detection must match the entire desktop name\n");
        return 1;
    }
    if (!check("no colour available", std::nullopt)) {
        return 1;
    }

    // A named scheme supplies the background until kdeglobals overrides it.
    write(config / "kdeglobals", "[General]\nColorScheme=Breeze\n");
    if (!check("missing named scheme", std::nullopt)) {
        return 1;
    }
    write(systemData / "color-schemes/Breeze.colors",
        "[Colors:Window]\nBackgroundNormal=191,191,191\n");
    if (!check("named system scheme", true)) {
        return 1;
    }
    write(config / "kdeglobals", "[Colors:Window]\nBackgroundNormal=192,192,192\n");
    if (!check("light at the qGray threshold", false)) {
        return 1;
    }

    // Plasma 6 can select a dark style while applications use a light scheme.
    write(config / "kdedefaults/plasmarc", "# Global theme\n[Theme][$i]\nname = Night\n");
    const fs::path style = "plasma/desktoptheme/Night";
    write(systemData / style / "colors", "[Colors:Window]\nBackgroundNormal=20,30,40,255\n");
    if (!check("dark panel over light applications", true)) {
        return 1;
    }
    fs::create_directories(data / style);
    if (!check("user style without colours inherits kdeglobals", false)) {
        return 1;
    }
    for (const auto* invalid : {"256,0,0", "1,,3", "1,2", "1,2,3,4,5", "1,2,x"}) {
        write(data / style / "colors", std::string("[Colors:Window]\nBackgroundNormal=") + invalid);
        if (!check(invalid, std::nullopt)) {
            return 1;
        }
    }
    return 0;
}
