# SPDX-FileCopyrightText: 2026 Nguyen Hoang Ky <nhktmdzhg@gmail.com>
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Internationalization setup for the application.
"""

import gettext
import locale
import os
import tempfile
from pathlib import Path

try:
    from paths import LOCALE_DIR
except ImportError:
    LOCALE_DIR = "/usr/share/locale"

DOMAIN = "fcitx5-vanh"
DEFAULT_LANGUAGE = "vi"
SUPPORTED_LANGUAGES = ("vi", "en", "system")

_translator: gettext.NullTranslations = gettext.NullTranslations()


def gui_config_path() -> Path:
    """Return the path to the settings GUI's own preference file."""
    xdg_config_home = os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config"))
    return Path(xdg_config_home) / "fcitx5" / "conf" / "vanh-gui.conf"


def get_ui_language() -> str:
    """Return the saved UI language ('vi', 'en', or 'system'), defaulting to Vietnamese."""
    path = gui_config_path()
    try:
        for line in path.read_text(encoding="utf-8").splitlines():
            key, sep, value = line.partition("=")
            if sep and key.strip() == "Language":
                lang = value.strip().strip('"').strip("'").lower()
                if lang in SUPPORTED_LANGUAGES:
                    return lang
    except OSError:
        pass
    return DEFAULT_LANGUAGE


def set_ui_language(language: str) -> None:
    """Persist the UI language preference atomically."""
    if language not in SUPPORTED_LANGUAGES:
        raise ValueError(f"Unsupported language: {language}")
    path = gui_config_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = []
    replaced = False
    if path.exists():
        for line in path.read_text(encoding="utf-8").splitlines():
            key, sep, _value = line.partition("=")
            if sep and key.strip() == "Language":
                lines.append(f"Language={language}")
                replaced = True
            else:
                lines.append(line)
    if not replaced:
        lines.append(f"Language={language}")
    content = "\n".join(lines) + "\n"
    fd, tmp_name = tempfile.mkstemp(dir=str(path.parent), prefix=".vanh-gui.")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(content)
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def setup_i18n(language: str | None = None) -> str:
    """Initialize gettext for the chosen UI language ('vi', 'en', or 'system')."""
    global _translator
    chosen = get_ui_language() if language is None else language
    if chosen not in SUPPORTED_LANGUAGES:
        chosen = DEFAULT_LANGUAGE
    try:
        locale.setlocale(locale.LC_ALL, "")
        localedir = LOCALE_DIR

        if os.path.exists(localedir):
            gettext.bindtextdomain(DOMAIN, localedir)
            gettext.textdomain(DOMAIN)
            if chosen == "en":
                _translator = gettext.NullTranslations()
            elif chosen == "system":
                _translator = gettext.translation(DOMAIN, localedir, fallback=True)
            else:
                _translator = gettext.translation(
                    DOMAIN, localedir, languages=[chosen], fallback=True
                )
        else:
            _translator = gettext.NullTranslations()
    except Exception as e:
        _translator = gettext.NullTranslations()
        print(f"Failed to initialize i18n: {e}")
    return chosen


def _(text: str) -> str:
    """Translate text using the active settings GUI language."""
    return _translator.gettext(text)


def N_(text):
    """Marker for strings that should be translated lazily."""
    return text
