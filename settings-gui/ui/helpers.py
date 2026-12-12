# SPDX-FileCopyrightText: 2026 Nguyen Hoang Ky <nhktmdzhg@gmail.com>
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Helper utilities and shared mappings for the Vanh settings GUI.
"""

import os
import tempfile
from pathlib import Path

from i18n import N_, _
from qtpy.QtGui import QIcon

from ui.components import HelpIcon

# Tooltip text for specific settings keys
HELPERS = {
    "FreeMarking": N_("You can type tone marks at the end of the word or anywhere inside."),
    "CapitalizeMacro": N_(
        "Automatically match expansion case to trigger key case.\n\n"
        "Example if 'kg' is 'Khô gà':\n"
        "- kg -> khô gà\n"
        "- Kg -> Khô gà\n"
        "- KG -> KHÔ GÀ"
    ),
    "AutoNonVnRestore": N_(
        "Automatically revert the typed sequence if the resulting word is not in the dictionary.\n"
        "This helps prevent accidental Vietnamese transformations on English words or mixed text."
    ),
    "EnableMacroInOffMode": N_(
        "Allow macros to work when the input mode is OFF.\n"
        "When disabled, macros are only available in active typing modes."
    ),
    "MacroSkipTriggerModifier": N_(
        "Press and release the selected modifier key before typing to skip macro expansion for the next word.\n"
        "If another key is pressed between the modifier's press and release, the skip is cancelled."
    ),
    "EnglishRestore": N_(
        "Automatically restore English words to the keys you typed at the end of a word, using context from neighboring words."
    ),
    "LearnFromReverts": N_(
        "Remember your choice locally whenever you press the Revert key, so future occurrences follow your preference."
    ),
    "AutoSurroundingText": N_(
        "In Uinput modes, automatically use Surrounding Text in applications that support it for smoother editing."
    ),
    "RevertKey": N_("Switch the word just typed to its other reading (English <-> Vietnamese)."),
}


def add_help_icon(layout, key, clear_existing=False):
    """
    Utility to add a HelpIcon to a layout based on a setting key.
    Optionally clears existing HelpIcons from the layout first.
    """
    if clear_existing:
        # Avoid duplicate icons by removing existing ones in the layout cleanly
        for i in reversed(range(layout.count())):
            item = layout.itemAt(i)
            if item and item.widget() and isinstance(item.widget(), HelpIcon):
                widget = layout.takeAt(i).widget()
                if widget:
                    widget.deleteLater()

    # Only add if we have a mapped helper text
    helper_text = HELPERS.get(key)
    if helper_text:
        icon = HelpIcon(_(helper_text))
        layout.addWidget(icon)
        return icon
    return None


def config_bool(values: dict, key: str, default: str = "True") -> bool:
    """Reads a boolean flag stored as a string in the configuration."""
    return str(values.get(key, default)).lower() == "true"


def as_bool(value) -> bool:
    """Converts a configuration value to a boolean."""
    return str(value).lower() == "true"


def bool_to_str(flag: bool) -> str:
    """Encodes a boolean flag the way the configuration expects it."""
    return "True" if flag else "False"


def notify_parent_changed(widget) -> None:
    """Notifies the main window that the given widget changed a setting."""
    main_win = widget.window()
    if hasattr(main_win, "on_changed"):
        main_win.on_changed()


def local_dict_path() -> str:
    """Returns the path of the user dictionary edited by the settings GUI."""
    xdg_data_home = os.environ.get("XDG_DATA_HOME", os.path.expanduser("~/.local/share"))
    return os.path.join(xdg_data_home, "fcitx5/vanh/vietnamese.cm.dict")


def local_learned_path() -> str:
    """Returns the path of the local revert-learning table read by the addon."""
    xdg_config_home = os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config"))
    return os.path.join(xdg_config_home, "fcitx5/conf/vanh-learned.tsv")


def set_add_button_mode(
    button,
    found: bool,
    update_text: str,
    add_text: str,
    update_tip: str = None,
    add_tip: str = None,
) -> None:
    """Switches an editor's add button between the Add and Update states."""
    if found:
        button.setIcon(QIcon.fromTheme("document-save"))
        button.setText(update_text)
        if update_tip is not None:
            button.setToolTip(update_tip)
    else:
        button.setIcon(QIcon.fromTheme("list-add"))
        button.setText(add_text)
        if add_tip is not None:
            button.setToolTip(add_tip)


def atomic_write(path: str, text: str):
    """Keep the previous file until the whole replacement is on disk."""
    dest = Path(path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = tempfile.NamedTemporaryFile("w", dir=dest.parent, encoding="utf-8", delete=False)
    try:
        with tmp:
            tmp.write(text)
        os.replace(tmp.name, dest)
    finally:
        Path(tmp.name).unlink(missing_ok=True)
