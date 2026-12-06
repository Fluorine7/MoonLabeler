# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only local catalogue details for a selected lunar feature."""
from PySide6.QtCore import Qt, QUrl
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import QDialog, QDialogButtonBox, QFormLayout, QLabel, QPushButton, QVBoxLayout

from .feature_types import feature_type_labels
from ..i18n import tr
from ..landing_sites import is_landing_site
from ..sources import feature_naming_details


def _text_label(text, role=""):
    label = QLabel()
    label.setObjectName(role)
    label.setTextFormat(Qt.TextFormat.PlainText)
    label.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
    label.setWordWrap(True)
    label.setText(text)
    return label


class FeatureDetailsDialog(QDialog):
    def __init__(self, feature, caption, *, parent_crater="", parent=None):
        super().__init__(parent)
        self.setWindowTitle(tr("地形介绍"))
        self.setMinimumWidth(420)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(20, 16, 20, 16)
        layout.setSpacing(10)
        layout.addWidget(_text_label(caption, "featureDetailsName"))
        if caption != feature["name"]:
            layout.addWidget(_text_label(feature["name"], "noteLabel"))

        facts = QFormLayout()
        facts.setHorizontalSpacing(18)
        facts.setVerticalSpacing(7)
        facts.setRowWrapPolicy(QFormLayout.RowWrapPolicy.WrapLongRows)
        kind = feature["kind"]
        facts.addRow(tr("地形类别"), _text_label(feature_type_labels().get(kind.split(",")[0], kind)))
        if parent_crater:
            facts.addRow(tr("所属主坑"), _text_label(parent_crater))
        if feature["diameter"] > 0:
            facts.addRow(tr("目录直径"), _text_label(f"{feature['diameter']:.2f} km"))
        lat, lon = feature["lat"], feature["lon"]
        coordinates = f"{abs(lat):.2f}° {'S' if lat < 0 else 'N'}   {abs(lon):.2f}° {'W' if lon < 0 else 'E'}"
        facts.addRow(tr("中心坐标"), _text_label(coordinates))
        layout.addLayout(facts)

        landing = is_landing_site(feature)
        if landing:
            if date := feature.get("landing_date_utc"):
                facts.addRow(tr("着陆日期（UTC）"), _text_label(date))
        else:
            origin, year = feature_naming_details(feature)
            if year:
                facts.addRow(tr("IAU 批准年份"), _text_label(str(year)))
            if origin:
                layout.addSpacing(4)
                layout.addWidget(QLabel(tr("命名由来"), objectName="subheading"))
                layout.addWidget(_text_label(origin))
                layout.addWidget(_text_label(tr("IAU / USGS 地名录原文"), "noteLabel"))

        fid = feature["id"]
        url, action = "", ""
        if landing:
            url, action = feature.get("source", ""), tr("查看 NASA 来源")
        elif fid.isascii() and fid.isdecimal():
            url, action = f"https://planetarynames.wr.usgs.gov/Feature/{fid}", tr("查看 USGS 条目")
        buttons = QDialogButtonBox(QDialogButtonBox.StandardButton.Close)
        buttons.button(QDialogButtonBox.StandardButton.Close).setText(tr("关闭"))
        buttons.rejected.connect(self.reject)
        if url:
            source = QPushButton(action)
            source.setObjectName("featureDetailsSource")
            source.setAutoDefault(False)
            source.clicked.connect(lambda: QDesktopServices.openUrl(QUrl(url)))
            buttons.addButton(source, QDialogButtonBox.ButtonRole.ActionRole)
        layout.addSpacing(4)
        layout.addWidget(buttons)
        self.resize(470, self.sizeHint().height())
