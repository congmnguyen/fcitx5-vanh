# Socket namespace of the tests that share the fake uinput server of test/kb-socket-listener.h
# (RESOURCE_LOCK lotus_kb_socket below); unique per build tree, never the user's live server.
string(MD5 LOTUS_CTEST_SOCKET_NAMESPACE "${PROJECT_BINARY_DIR}")
string(SUBSTRING "${LOTUS_CTEST_SOCKET_NAMESPACE}" 0 12 LOTUS_CTEST_SOCKET_NAMESPACE)

# Wraps the core objects compiled once in src/lotus_core_objects for the headless tests.
add_library(lotus_test_core SHARED
    $<TARGET_OBJECTS:lotus_core_objects>
)
target_include_directories(lotus_test_core PUBLIC
    ${PROJECT_BINARY_DIR}
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/common
)
target_link_libraries(lotus_test_core PUBLIC
    Fcitx5::Core
    Fcitx5::Config
    Fcitx5::Module::Emoji
    Lotus::Engine
    PkgConfig::LIBNOTIFY
    PkgConfig::DBUS
    Pthread::Pthread
)

# The headless tests compile without PIC while lotus_core_objects builds with
# -fPIC for the module, and clang rejects a reused PCH whose PIC setting
# differs from the current file. Host the tests' PCH in an object library
# whose flags match plain executables instead.
add_library(lotus_test_pch OBJECT EXCLUDE_FROM_ALL lotus-test-pch.cpp)
target_include_directories(lotus_test_pch PRIVATE
    ${PROJECT_BINARY_DIR}
    ${PROJECT_SOURCE_DIR}/src
)
target_link_libraries(lotus_test_pch PRIVATE
    lotus_test_core
    Fcitx5::Core
    Fcitx5::Config
    Fcitx5::Module::Emoji
    Pthread::Pthread
)
target_compile_definitions(lotus_test_pch PRIVATE
    FCITX5_LOTUS_SETTINGS_PATH="${CMAKE_INSTALL_FULL_BINDIR}/fcitx5-vanh-settings"
    LOTUS_UINPUT_PROXY_USER="${LOTUS_UINPUT_PROXY_USER}"
)
target_precompile_headers(lotus_test_pch PRIVATE ${LOTUS_PCH_HEADERS})

# Helper to compile a standalone headless integration test linked with the
# Lotus engine core.
#
# Usage:
#   add_lotus_headless_test(TARGET <target_name> SOURCES <source_files...> LABELS "<labels>" [INCLUDE_DIRECTORIES <dirs...>] [LINK_LIBRARIES <libs...>])
# Example:
#   add_lotus_headless_test(TARGET my_test SOURCES my-test.cpp LABELS "integration;myfeature")
function(add_lotus_headless_test)
    set(options)
    set(oneValueArgs TARGET)
    set(multiValueArgs SOURCES INCLUDE_DIRECTORIES LINK_LIBRARIES LABELS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "add_lotus_headless_test: Unrecognized arguments: '${ARG_UNPARSED_ARGUMENTS}'")
    endif()

    if(NOT ARG_TARGET)
        message(FATAL_ERROR "add_lotus_headless_test: Missing TARGET!")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "add_lotus_headless_test: Target '${ARG_TARGET}' is missing SOURCES!")
    endif()

    add_executable(${ARG_TARGET} ${ARG_SOURCES})
    # lotus_test_pch mirrors the executables' flags, so its prebuilt PCH is
    # reused, not rejected.
    target_compile_definitions(${ARG_TARGET} PRIVATE
        FCITX5_LOTUS_SETTINGS_PATH="${CMAKE_INSTALL_FULL_BINDIR}/fcitx5-vanh-settings"
        LOTUS_UINPUT_PROXY_USER="${LOTUS_UINPUT_PROXY_USER}"
    )
    # configureTestPaths() installs the source dictionary into the test's own data dir, so no
    # test depends on a dictionary installed on the host.
    set_property(SOURCE ${ARG_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS
        VANH_TEST_DICTIONARY="${PROJECT_SOURCE_DIR}/data/dictionaries/vietnamese.cm.dict")
    target_precompile_headers(${ARG_TARGET} REUSE_FROM lotus_test_pch)
    target_link_libraries(${ARG_TARGET} PRIVATE
        lotus_test_core
        Fcitx5::Core
        Fcitx5::Config
        Fcitx5::Module::Emoji
        Pthread::Pthread
        ${ARG_LINK_LIBRARIES}
    )
    if(ARG_INCLUDE_DIRECTORIES)
        target_include_directories(${ARG_TARGET} PRIVATE
            ${ARG_INCLUDE_DIRECTORIES}
        )
    endif()
    add_test(NAME ${ARG_TARGET} COMMAND ${ARG_TARGET})
    set_tests_properties(${ARG_TARGET} PROPERTIES LABELS "${ARG_LABELS}" TIMEOUT 20)
endfunction()

# One binary runs every engine unit test group via "--run <fn>"; ctest keeps
# one entry per group (own process), so labels, timeouts and isolation hold.
#
# Usage:
#   add_lotus_unit_test(<ctest_name> <run_function> <source_file> "<labels>")
function(add_lotus_unit_test name fn source labels)
    target_sources(lotus_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${source})
    add_test(NAME ${name} COMMAND lotus_unit_tests --run ${fn})
    set_tests_properties(${name} PROPERTIES LABELS "${labels}" TIMEOUT 60)
endfunction()

add_executable(lotus_unit_tests lotus-unit-test-main.cpp)
target_link_libraries(lotus_unit_tests PRIVATE Lotus::Engine)
target_compile_definitions(lotus_unit_tests PRIVATE LOTUS_TEST_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/test/golden")

set_target_properties(lotus_unit_tests PROPERTIES UNITY_BUILD OFF)

# The engine logic is tested in Rust (`cargo test`); one ctest entry runs the whole suite.
add_test(NAME lotus_engine_rust_tests COMMAND ${LOTUS_RUST_TEST_COMMAND})
set_tests_properties(lotus_engine_rust_tests PROPERTIES LABELS "unit;lotus;engine" TIMEOUT 900)

# The replay process fails on skipped or missing sentences, bad labels and wrong words.
foreach(split IN ITEMS dev test)
    if(split STREQUAL "dev")
        set(expected 875,9338,0)
    else()
        set(expected 444,5958,0)
    endif()
    foreach(style IN ITEMS telex tone-after-vowel vni)
        set(flags)
        if(NOT style STREQUAL "telex")
            set(flags --${style})
        endif()
        set(name lotus_engine_public_corpus_${split}_${style})
        add_test(NAME ${name} COMMAND ${LOTUS_RUST_EVAL_COMMAND}
            --split ${split} --expect ${expected} ${flags})
        set_tests_properties(${name} PROPERTIES LABELS "unit;lotus;engine;eval" TIMEOUT 900)
    endforeach()
endforeach()

add_lotus_unit_test(lotus_utf8 utf8 lotus-utf8-test.cpp "unit;lotus")
add_lotus_unit_test(lotus_engine_api engine_api lotus-engine-api-test.cpp "unit;lotus")
add_lotus_unit_test(lotus_golden_smoke golden_smoke lotus-golden-smoke.cpp "unit;lotus;golden")
add_lotus_unit_test(numeric_macro_case_preservation numeric_macro_case numeric-macro-case-preservation.cpp "unit;macro")

add_lotus_headless_test(TARGET preedit_lifecycle SOURCES preedit-lifecycle.cpp LABELS "integration;preedit")
add_lotus_headless_test(TARGET preedit_smoke_client SOURCES preedit-smoke-client.cpp LABELS "integration;preedit")
add_lotus_headless_test(TARGET preedit_smoke_server SOURCES preedit-smoke-server.cpp LABELS "integration;preedit")
add_lotus_headless_test(TARGET mode_menu SOURCES mode-menu.cpp LABELS "integration;config")
add_lotus_headless_test(TARGET app_rule_reset SOURCES app-rule-reset.cpp LABELS "integration;apprule")
add_lotus_headless_test(TARGET app_rule_delays SOURCES app-rule-delays.cpp LABELS "integration;apprule")
add_lotus_headless_test(TARGET app_rule_delay_wire SOURCES app-rule-delay-wire.cpp LABELS "integration;apprule")
add_lotus_headless_test(TARGET smooth_buffered_key_replay SOURCES smooth-buffered-key-replay.cpp LABELS "integration;smooth")
add_lotus_headless_test(TARGET focus_bounce_word_survival SOURCES focus-bounce-word-survival.cpp LABELS "integration;smooth")
add_lotus_headless_test(TARGET focus_out_mid_replacement SOURCES focus-out-mid-replacement.cpp LABELS "integration;smooth")
add_lotus_headless_test(TARGET uinput_auto_restore SOURCES uinput-auto-restore.cpp LABELS "integration;uinput")
add_lotus_headless_test(TARGET uinput_enter_restore SOURCES uinput-enter-restore.cpp LABELS "integration;uinput")
target_link_libraries(uinput_enter_restore PRIVATE systemd) # sd_event_run: one pass of the fcitx loop
add_lotus_headless_test(TARGET anchor_key_protocol SOURCES anchor-key-protocol.cpp LABELS "integration;smooth")
add_lotus_headless_test(TARGET uinput_server_probe SOURCES uinput-server-probe.cpp LABELS "unit;server")
add_lotus_headless_test(TARGET first_run_mode SOURCES first-run-mode.cpp LABELS "integration;uinput;config")
add_lotus_headless_test(TARGET preedit_backspace SOURCES preedit-backspace.cpp LABELS "integration;preedit")
add_lotus_headless_test(TARGET select_mode_replacement SOURCES select-mode-replacement.cpp LABELS "integration;select")
add_lotus_headless_test(TARGET select_modifier_replay SOURCES select-modifier-replay.cpp LABELS "integration;select")
add_lotus_headless_test(TARGET chromium_address_bar SOURCES chromium-address-bar.cpp LABELS "integration;select")
# A private D-Bus session hosts the mock registry. Keep the chromium prefix for /proc/PID/comm.
find_program(DBUS_RUN_SESSION dbus-run-session)
if(DBUS_RUN_SESSION)
    add_executable(chromium_atspi chromium-atspi.cpp)
    target_link_libraries(chromium_atspi PRIVATE lotus_test_core systemd)
    add_test(NAME chromium_atspi COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:chromium_atspi> --private-bus)
    set_tests_properties(chromium_atspi PROPERTIES LABELS "integration;dbus;select" TIMEOUT 25)
else()
    message(STATUS "dbus-run-session unavailable, skipping chromium_atspi")
endif()
add_lotus_headless_test(TARGET select_anchor_completion SOURCES select-anchor-completion.cpp LABELS "integration;select")
add_lotus_headless_test(TARGET select_cancel SOURCES select-cancel.cpp LABELS "integration;select")
add_lotus_headless_test(TARGET select_cancel_reconcile SOURCES select-cancel-reconcile.cpp LABELS "integration;select")
add_lotus_headless_test(TARGET select_word_break SOURCES select-word-break.cpp LABELS "integration;select")
add_lotus_headless_test(TARGET replacement_delays SOURCES replacement-delays.cpp LABELS "integration;smooth")
add_lotus_headless_test(TARGET merged_replacement_commit SOURCES merged-replacement-commit.cpp LABELS "integration;smooth")
add_lotus_headless_test(TARGET dict_reload SOURCES dict-reload.cpp LABELS "integration;dictionary")
add_lotus_headless_test(TARGET config_enum_names SOURCES config-enum-names.cpp LABELS "unit;config")
add_lotus_headless_test(TARGET vanh_migration SOURCES vanh-migration.cpp LABELS "unit;config;migration")
# The built vanh-migrate module, loaded by a real Instance from a temporary tree.
add_executable(vanh_migrate_module vanh-migrate-module.cpp)
target_link_libraries(vanh_migrate_module PRIVATE Fcitx5::Core Fcitx5::Utils)
target_compile_definitions(vanh_migrate_module PRIVATE
    VANH_MIGRATE_MODULE_DIR="$<TARGET_FILE_DIR:vanh_migrate>"
    VANH_MIGRATE_ADDON_CONF="${PROJECT_BINARY_DIR}/src/vanh-migrate-addon.conf"
    VANH_ADDON_CONF="${PROJECT_BINARY_DIR}/src/vanh-addon.conf"
    VANH_INPUTMETHOD_CONF="${PROJECT_BINARY_DIR}/src/vanh.conf"
)
add_dependencies(vanh_migrate_module vanh_migrate)
add_test(NAME vanh_migrate_module COMMAND vanh_migrate_module)
set_tests_properties(vanh_migrate_module PROPERTIES LABELS "integration;migration" TIMEOUT 20)
# The uinput server is tested in Rust (server-rs, `cargo test`: wire format, planning, Shift
# tracking, peer checks, socket setup, device identity); one ctest entry runs the whole suite.
add_test(NAME lotus_server_rust_tests COMMAND ${LOTUS_SERVER_RUST_TEST_COMMAND})
set_tests_properties(lotus_server_rust_tests PROPERTIES LABELS "unit;server" TIMEOUT 600)
# The addon's KbSender and socket names against the server's Rust socket/protocol code.
add_lotus_headless_test(TARGET server_wire_compat SOURCES server-wire-compat.cpp LABELS "integration;server;socket")
target_compile_definitions(server_wire_compat PRIVATE LOTUS_SERVER_KB_REPLAY="${LOTUS_SERVER_KB_REPLAY}")
add_dependencies(server_wire_compat lotus_server_rust)
add_lotus_headless_test(TARGET plasma_theme SOURCES plasma-theme.cpp LABELS "unit;icons")
add_lotus_headless_test(TARGET status_icon SOURCES status-icon.cpp LABELS "integration;icons")
add_test(NAME status_icon_gnome COMMAND status_icon gnome)
set_tests_properties(status_icon_gnome PROPERTIES LABELS "integration;icons" TIMEOUT 20)
add_lotus_headless_test(TARGET key_buffer SOURCES key-buffer.cpp LABELS "unit;buffer")
add_lotus_headless_test(TARGET auto_capitalize_reset SOURCES auto-capitalize-reset.cpp LABELS "integration;capitalize")
add_lotus_headless_test(TARGET auto_capitalize_shortcut SOURCES auto-capitalize-shortcut.cpp LABELS "integration;capitalize")
add_lotus_headless_test(TARGET dbus_deferred_commit SOURCES dbus-deferred-commit.cpp LABELS "integration;dbus")
add_lotus_headless_test(TARGET modifier_key_bypasses_surrounding_text SOURCES modifier-key-bypasses-surrounding-text.cpp LABELS "integration;surrounding")
add_lotus_headless_test(TARGET surrounding_text_typing SOURCES surrounding-text-typing.cpp LABELS "integration;surrounding")
target_link_libraries(surrounding_text_typing PRIVATE systemd)
add_lotus_headless_test(TARGET gnome_shell_guard SOURCES gnome-shell-guard.cpp LABELS "integration;surrounding;uinput")
add_lotus_headless_test(TARGET runtime_safety SOURCES runtime-safety.cpp LABELS "integration;raii")
add_lotus_headless_test(TARGET emoji_history_page_navigation SOURCES emoji-history-page-navigation.cpp LABELS "integration;emoji")
add_lotus_headless_test(TARGET emoji_search_history SOURCES emoji-search-history.cpp LABELS "unit;emoji")
add_lotus_headless_test(TARGET emoji_history_unit SOURCES emoji-history-unit.cpp LABELS "unit;emoji")
add_lotus_headless_test(TARGET server_peer_auth SOURCES server-peer-auth.cpp LABELS "unit;socket;security")
add_lotus_headless_test(TARGET kb_sender SOURCES kb-sender.cpp LABELS "unit;socket")
set_tests_properties(kb_sender PROPERTIES
    RESOURCE_LOCK lotus_kb_socket
    ENVIRONMENT "VANH_SOCKET_NAMESPACE=ctest-${LOTUS_CTEST_SOCKET_NAMESPACE}")

set_tests_properties(server_wire_compat server_peer_auth smooth_buffered_key_replay focus_bounce_word_survival focus_out_mid_replacement uinput_auto_restore uinput_enter_restore anchor_key_protocol uinput_server_probe first_run_mode select_mode_replacement select_modifier_replay chromium_address_bar select_anchor_completion select_cancel select_cancel_reconcile select_word_break replacement_delays app_rule_delay_wire dbus_deferred_commit merged_replacement_commit runtime_safety gnome_shell_guard
    PROPERTIES RESOURCE_LOCK lotus_kb_socket
    ENVIRONMENT "VANH_SOCKET_NAMESPACE=ctest-${LOTUS_CTEST_SOCKET_NAMESPACE}")

# Headless Python unit tests for the settings-gui, one CTest entry per module.
add_subdirectory(settings-gui)

# Hermetic environment for every test of this directory (the settings-gui/ Python tests neither
# load the addon nor open sockets):
# - Block access to the desktop session and AT-SPI. The tracker test starts a private bus.
# - VANH_DISABLE_NOTIFICATIONS: the addon never shows a desktop notification under ctest;
# - VANH_SOCKET_NAMESPACE: a test without the shared fake server above gets a namespace of its
#   own, so no test ever connects to the uinput server of the logged-in user. On top of that,
#   configureTestPaths() (test-input-context.h) moves the sockets to a private mkdtemp() directory
#   (VANH_SOCKET_DIR) instead of /run/vanh, and the addon only accepts a server socket owned by
#   the uinput proxy user unless VANH_SERVER_UID says otherwise (set to the test's own uid there).
get_property(VANH_ALL_TESTS DIRECTORY PROPERTY TESTS)
foreach(test_name IN LISTS VANH_ALL_TESTS)
    set_property(TEST ${test_name} APPEND PROPERTY ENVIRONMENT "VANH_DISABLE_NOTIFICATIONS=1"
        "AT_SPI_BUS_ADDRESS=unix:path=/dev/null" "DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null")
    get_property(test_env TEST ${test_name} PROPERTY ENVIRONMENT)
    if(NOT test_env MATCHES "VANH_SOCKET_NAMESPACE=")
        set_property(TEST ${test_name} APPEND PROPERTY ENVIRONMENT
            "VANH_SOCKET_NAMESPACE=ctest-${LOTUS_CTEST_SOCKET_NAMESPACE}-${test_name}")
    endif()
endforeach()
