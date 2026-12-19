# Changelog

## 6.0.9 (2026-12-19)

- Chromium on GNOME Wayland: use the Select replacement path in the address bar and probe
  only newly-seen Chromium apps once over AT-SPI with cached bus lookups.
- GNOME Shell 46: detect unnamed IBus relay contexts so surrounding text falls back safely
  to uinput.
- Mode menu: bind shortcuts to visible entries so selecting a mode whose shortcut collides
  with a hidden Default Typing row saves the per-app rule instead of clearing it.
- Status icons: redesign the monochrome `V` and `E` tray icons as hollow outlines matching
  GNOME/KDE system icons and use them by default (`UseVanhIcons=False`).
- Build and tests: fix GCC 12 compatibility in the AT-SPI retry loop and add unit/integration
  tests for the mode menu, Chromium AT-SPI tracking and KDE Plasma panel detection.

## 6.0.8 (2026-12-12)

- Settings GUI: add **Automatic Setup** to select Fcitx5 (`im-config` or KDE Wayland
  Virtual Keyboard), add Vanh to the current input method group without disturbing existing
  layouts, and optionally configure GNOME `Super + Space` while preserving other bindings.
- Settings GUI: default the interface language to Vietnamese with an in-app switcher
  (`Tiếng Việt`, `English`, `System Default`) under **Appearance** that applies immediately.
- Packaging and docs: depend on `im-config` and simplify setup instructions.
- Tests: add VS Code, GNOME Text Editor and Qt5 targets to the headless GNOME E2E suite.

## 6.0.7 (2026-12-12)

- Keep technical names such as `Rust` in context, even when focus changes before a space.
  Optional learning from Shift+BackSpace remembers the preceding word locally.
- Preserve Shift and navigation keys during fast typing. On GNOME, queue Enter after a
  pending insertion when the uinput server can deliver it in order.
- Omit typed text from addon logs. Save backups, dictionaries and learned words with an
  atomic file replacement. Preserve existing settings when D-Bus reads fail.
- Check 1,319 public sentences with Telex, early Telex tone marks and VNI. The tests
  catch missing sentences, skipped input and incorrect label counts.

## 6.0.6 (2026-11-26)

- Surrounding text through GNOME Shell: keep `gnome-shell` contexts on uinput when GNOME Shell
  is older than 47 (Ubuntu 24.04 / Mutter 46), guard held edits so `deleteSurroundingText` is
  never sent when the app does not show the text to delete, and fall back to uinput on Enter
  before a silent app syncs.
- First install: the package enables and starts the uinput server for the logged-in users, and
  Vanh defaults to `Uinput (Smooth)` on first run when the server is active.
- Path and URL segments stay ASCII even when they look like common Vietnamese words
  (`~/.config/fcitx5/conf/vanh.conf`, `/etc/nginx/conf.d/app.conf`), and a Vietnamese word
  following a code/path token no longer flips the token's tail back to Vietnamese.
- Glued code/path detection now keeps working when macros are disabled.
- Settings GUI (`fcitx5-vanh-settings`): added Vanh's English restore, auto surrounding text,
  revert hotkey, a Learned Words manager for `vanh-learned.tsv`, and one-click GNOME
  `Super + Space` configuration so GNOME Shell toggles Fcitx5 without opening Activities.
- apt repository on GitHub Pages: `sudo apt install fcitx5-vanh` after adding it once, and
  updates through `apt upgrade`.
- D-Bus frontends: a character typed while the previous commit was still on its way no longer
  lands before it ("ái" became "iá").
- A backspace that a GTK app forwards twice no longer ends a replacement early.
- The accuracy of the English/Vietnamese switch is measured on a public corpus
  (`engine-rs/eval/public.tsv`) on every build (179 sentences, 0 wrong words).

## 6.0.5 (2026-11-04)

- Surrounding text through GNOME Shell: edits are paced and wait for the app to show the text an
  edit deletes, so fast typing no longer garbles words ("được" became "đươcợc").
- A field switches to the uinput server when the app drops deletions (Apple Notes on the web,
  Messenger on facebook.com).
- Revert key: turns the last word to its other reading (English ↔ Vietnamese).
- Enter restores the word like a word break, sent through the uinput server.
- English restore: better context for developer text and for same-looking words after a clearly
  Vietnamese word; a word the Telex undo made is kept ("inss" stays "ins").
- Hardened IPC between the addon and the uinput server.
- New tray icons: a V badge, a grey E badge and a smiley.

## 6.0.4 (2026-10-31)

- Renamed the package, addon, input method, server and data paths from lotus to vanh; the old
  user configuration and service enablement are migrated.
- Detection of the address bar in Chromium-based browsers on X11.
- Fixed w2u in surrounding text mode and the restore of invalid words in uinput mode.

Earlier history is that of [fcitx5-lotus](https://github.com/LotusInputMethod/fcitx5-lotus).
