# SPDX-FileCopyrightText: 2026 Nguyen Hoang Ky <nhktmdzhg@gmail.com>
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Backup and Restore page for Vanh settings.
Supports JSON-based backups and selective export/import.
"""

import json
import os
from datetime import datetime

from core.dbus_handler import VanhDBusHandler
from i18n import _
from qtpy.QtGui import QIcon
from qtpy.QtWidgets import (
    QCheckBox,
    QFileDialog,
    QFrame,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QMessageBox,
    QPushButton,
    QScrollArea,
    QVBoxLayout,
    QWidget,
)

from ui.components import ScrollContent
from ui.helpers import atomic_write, local_dict_path
from ui.pages.dynamic_settings import CardWidget

# Backup component -> (fcitx5 sub-config path, root key)
SUB_CONFIGS = {
    "macros": ("vanh-macro", "Macro"),
    "keymaps": ("custom_keymap", "CustomKeymap"),
    "rules": ("app_rules", "Rules"),
}


class BackupPage(QWidget):
    def __init__(self, dbus_handler: VanhDBusHandler, parent=None):
        super().__init__(parent)
        self.dbus = dbus_handler
        self.restore_data = None
        self.restore_checkboxes = {}
        root_layout = QVBoxLayout(self)
        root_layout.setContentsMargins(0, 0, 0, 0)

        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.NoFrame)

        content_widget = ScrollContent()
        layout = QVBoxLayout(content_widget)
        layout.setContentsMargins(30, 20, 30, 20)
        layout.setSpacing(20)

        title = QLabel(_("Backup & Restore"))
        title.setObjectName("CategoryTitle")
        layout.addWidget(title)

        # Single Card for Export / Import
        self.main_card = CardWidget(_("Export/Import Settings"))

        self.import_desc = QLabel(
            _("Save or restore configuration via JSON files. Select components to include:")
        )
        self.import_desc.setWordWrap(True)
        self.import_desc.setStyleSheet("color: gray; font-size: 13px;")
        self.main_card.content_layout.addWidget(self.import_desc)

        # Shared Checkboxes
        self.checkboxes = {
            "config": QCheckBox(_("Main Settings")),
            "macros": QCheckBox(_("Macros")),
            "keymaps": QCheckBox(_("Custom Keymaps")),
            "rules": QCheckBox(_("Application Rules")),
            "dictionary": QCheckBox(_("Custom Dictionary")),
        }
        for cb in self.checkboxes.values():
            cb.setChecked(True)
            self.main_card.content_layout.addWidget(cb)

        # Buttons (Horizontal layout)
        btn_layout = QHBoxLayout()
        btn_layout.setSpacing(10)

        self.btn_export = QPushButton(QIcon.fromTheme("document-save-as"), _("Export Backup..."))
        self.btn_export.clicked.connect(self.do_export)
        self.btn_export.setMinimumHeight(40)

        self.btn_import = QPushButton(QIcon.fromTheme("document-open"), _("Import Backup..."))
        self.btn_import.clicked.connect(self.on_select_import_file)
        self.btn_import.setMinimumHeight(40)

        btn_layout.addWidget(self.btn_export)
        btn_layout.addWidget(self.btn_import)
        self.main_card.content_layout.addLayout(btn_layout)

        # Restore Confirmation (hidden initially)
        self.restore_group = QGroupBox(_("Items found in backup:"))
        self.restore_group_layout = QVBoxLayout(self.restore_group)
        self.restore_group.setVisible(False)
        self.main_card.content_layout.addWidget(self.restore_group)

        self.btn_restore = QPushButton(QIcon.fromTheme("system-reboot"), _("Restore Selected Now"))
        self.btn_restore.clicked.connect(self.on_restore_selected)
        self.btn_restore.setMinimumHeight(40)
        self.btn_restore.setVisible(False)
        self.btn_restore.setStyleSheet("font-weight: bold;")
        self.main_card.content_layout.addWidget(self.btn_restore)

        layout.addWidget(self.main_card)

        layout.addStretch()
        scroll.setWidget(content_widget)
        root_layout.addWidget(scroll)

    def do_export(self):
        """Creates a JSON backup of selected components."""
        selected = {k: cb.isChecked() for k, cb in self.checkboxes.items()}
        if not any(selected.values()):
            QMessageBox.warning(self, _("Warning"), _("Select at least one item to export."))
            return

        default_filename = f"vanh-backup-{datetime.now().strftime('%Y%m%d-%H%M%S')}.json"
        path, _filter = QFileDialog.getSaveFileName(
            self,
            _("Export Backup"),
            os.path.join(os.path.expanduser("~"), default_filename),
            _("JSON Backup (*.json);;All Files (*)"),
        )
        if not path:
            return

        try:
            backup = {}
            if selected["config"]:
                config = self.dbus.get_config()
                if not config:
                    raise ValueError(_("Main Settings"))
                backup["config"] = config["values"]

            for key, (path_name, root_key) in SUB_CONFIGS.items():
                if selected[key]:
                    data = self.dbus.get_sub_config_list(path_name, root_key)
                    if data is None:
                        raise ValueError(self.checkboxes[key].text())
                    backup[key] = data

            if selected["dictionary"]:
                try:
                    with open(local_dict_path(), encoding="utf-8") as f:
                        backup["dictionary"] = f.read()
                except FileNotFoundError:
                    if not backup:
                        raise

            backup["meta"] = {
                "version": 1,
                "timestamp": datetime.now().isoformat(),
                "components": list(backup),
            }
            atomic_write(path, json.dumps(backup, indent=2, ensure_ascii=False))

            QMessageBox.information(self, _("Success"), _("Backup exported to:\n") + path)

        except Exception as e:
            QMessageBox.critical(self, _("Error"), _("Failed to export backup:\n") + str(e))

    def on_select_import_file(self):
        """Opens a JSON backup and shows available components for restore."""
        path, _filter = QFileDialog.getOpenFileName(
            self,
            _("Select Backup File"),
            os.path.expanduser("~"),
            _("JSON Backup (*.json);;All Files (*)"),
        )
        if not path:
            return

        self.restore_data = None
        self.restore_group.setVisible(False)
        self.btn_restore.setVisible(False)
        try:
            with open(path, encoding="utf-8") as f:
                backup = json.load(f)
            if not isinstance(backup, dict) or not self.checkboxes.keys() & backup.keys():
                raise ValueError(_("Invalid backup file: No recognizable components found."))
            for key in self.checkboxes:
                if key not in backup:
                    continue
                data = backup[key]
                if key in SUB_CONFIGS:
                    valid = isinstance(data, list) and all(isinstance(x, dict) for x in data)
                else:
                    valid = isinstance(data, dict if key == "config" else str)
                if not valid:
                    raise ValueError(self.checkboxes[key].text())

            for cb in self.restore_checkboxes.values():
                cb.deleteLater()
            self.restore_data = backup
            self.restore_checkboxes = {}
            for key, option in self.checkboxes.items():
                if key in backup:
                    cb = QCheckBox(option.text())
                    cb.setChecked(True)
                    self.restore_checkboxes[key] = cb
                    self.restore_group_layout.addWidget(cb)

            self.restore_group.setVisible(True)
            self.btn_restore.setVisible(True)

        except Exception as e:
            QMessageBox.critical(self, _("Error"), _("Failed to open backup file:\n") + str(e))

    def on_restore_selected(self):
        """Applies selected components from the JSON backup."""
        if not self.restore_data:
            return

        selected_keys = [k for k, cb in self.restore_checkboxes.items() if cb.isChecked()]
        if not selected_keys:
            QMessageBox.warning(self, _("Warning"), _("Select at least one item to restore."))
            return

        reply = QMessageBox.warning(
            self,
            _("Confirm Restore"),
            _(
                "Are you sure you want to restore selected components? This will overwrite current configuration."
            ),
            QMessageBox.Yes | QMessageBox.No,
        )
        if reply != QMessageBox.Yes:
            return

        try:
            backup = self.restore_data
            failed_components = []
            for key in selected_keys:
                if key == "dictionary":
                    atomic_write(local_dict_path(), backup[key])
                    continue
                if key == "config":
                    saved = self.dbus.set_config(backup[key])
                else:
                    saved = self.dbus.set_sub_config_list(*SUB_CONFIGS[key], backup[key])
                if not saved:
                    failed_components.append(self.checkboxes[key].text())

            if failed_components:
                QMessageBox.critical(
                    self,
                    _("Error"),
                    _("Failed to restore the following components:\n- ")
                    + "\n- ".join(failed_components),
                )
                return

            QMessageBox.information(
                self,
                _("Success"),
                _("Selected components restored. Fcitx5 restart may be required for some changes."),
            )

            # Trigger UI reload
            main_win = self.window()
            if hasattr(main_win, "on_cancel"):
                main_win.on_cancel()

            # Reset Restore UI
            self.restore_group.setVisible(False)
            self.btn_restore.setVisible(False)
            self.restore_data = None

        except Exception as e:
            QMessageBox.critical(self, _("Error"), _("Failed to restore backup:\n") + str(e))
