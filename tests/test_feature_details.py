# SPDX-License-Identifier: GPL-3.0-or-later
"""Feature details require an explicit action and use offline catalogue data."""
from collections import Counter
from copy import deepcopy
import os

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

import pytest
from PySide6.QtCore import QPoint, QRectF, Qt
from PySide6.QtGui import QDesktopServices
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication, QLabel, QListWidgetItem, QMenu, QPushButton

from moonlabeler import app as app_module, i18n
from moonlabeler.landing_sites import landing_sites
from moonlabeler.sources import feature_naming_details


@pytest.fixture
def window(tmp_path, monkeypatch):
    app = QApplication.instance() or QApplication([])
    previous_language = i18n.current_language()
    i18n.set_language(i18n.ENGLISH)
    monkeypatch.setattr(app_module, "CACHE", tmp_path)
    win = app_module.MainWindow()
    win.error = lambda problem: pytest.fail(str(problem))
    win.open_example()
    win.show()
    app.processEvents()
    yield win
    if menu := app.activePopupWidget():
        menu.close()
    win.dirty = False
    win.close()
    app.processEvents()
    i18n.set_language(previous_language)


def label_at_centre(window):
    label = next(item for item in window.annotation_items if item.isVisible())
    position = window.canvas.mapFromScene(label.sceneBoundingRect().center())
    return label, position


def context_menu(window, position):
    QTest.mouseClick(window.canvas.viewport(), Qt.MouseButton.RightButton, pos=position)
    QApplication.processEvents()
    return QApplication.activePopupWidget()


def details_from_renamed_list_item(window, feature):
    item = QListWidgetItem("Edited caption")
    item.setData(Qt.ItemDataRole.UserRole, feature["id"])
    window.names.addItem(item)
    window.names.setCurrentItem(item)
    window.feature_details_button.click()
    return window.feature_details_dialog


def test_canvas_requires_choosing_details_from_the_menu(window):
    label, position = label_at_centre(window)
    project_labels = deepcopy(window.project.labels)
    QTest.mouseClick(window.canvas.viewport(), Qt.MouseButton.LeftButton, pos=position)
    assert window.feature_details_dialog is None
    menu = context_menu(window, position)
    assert isinstance(menu, QMenu)
    assert window.feature_details_dialog is None
    QTest.keyClick(menu, Qt.Key.Key_Escape)
    assert window.feature_details_dialog is None

    menu = context_menu(window, position)
    action, = menu.actions()
    assert action.text() == "View feature details"
    QTest.mouseClick(menu, Qt.MouseButton.LeftButton, pos=menu.actionGeometry(action).center())
    dialog = window.feature_details_dialog
    assert dialog.isVisible() and not dialog.isModal()
    assert label.feature["name"] in {widget.text() for widget in dialog.findChildren(QLabel)}
    assert window.project.labels == project_labels and not window.dirty


def test_canvas_context_menu_uses_readable_dark_and_highlighted_rows(window):
    _, position = label_at_centre(window)
    menu = context_menu(window, position)
    action, = menu.actions()
    backgrounds = []
    for active_action in (None, action):
        menu.setActiveAction(active_action)
        popup = menu.grab()
        image = popup.toImage()
        ratio = popup.devicePixelRatio()
        row = menu.actionGeometry(action).adjusted(4, 3, -4, -3)
        pixels = QRectF(row.x() * ratio, row.y() * ratio, row.width() * ratio, row.height() * ratio).toRect()
        lightness = Counter(
            image.pixelColor(x, y).lightness()
            for y in range(pixels.top(), pixels.bottom() + 1)
            for x in range(pixels.left(), pixels.right() + 1)
        )
        background = lightness.most_common(1)[0][0]
        assert background < 90, "The menu row should use the app's dark surface"
        assert sum(count for shade, count in lightness.items() if shade > 185) >= 10, "The row should paint light text"
        backgrounds.append(background)
    assert backgrounds[0] != backgrounds[1], "Highlighting the action should change the row background"


def test_canvas_does_not_offer_details_while_picking_editing_mask_or_hidden(window):
    _, position = label_at_centre(window)
    window.canvas.picking = True
    assert context_menu(window, position) is None
    window.canvas.picking = False
    window.start_mask_edit("paint")
    assert context_menu(window, position) is None
    window.mask_editor.finish()
    window.show_annotations.setChecked(False)
    assert context_menu(window, position) is None
    assert window.feature_details_dialog is None


def test_pinned_feature_picker_opens_details_with_one_primary_click(window):
    window.workspace_tabs.setCurrentIndex(1)
    QApplication.processEvents()
    picker = window.feature_pick_button
    assert picker.isVisible() and window.annotation_action_panel.isAncestorOf(picker)
    assert not window.annotation_scroll.isAncestorOf(picker)
    label, position = label_at_centre(window)
    project_labels = deepcopy(window.project.labels)

    QTest.mouseClick(picker, Qt.MouseButton.LeftButton)
    assert picker.isChecked() and window.feature_details_dialog is None
    QTest.mouseClick(window.canvas.viewport(), Qt.MouseButton.LeftButton, pos=position)
    dialog = window.feature_details_dialog
    assert dialog.isVisible() and not picker.isChecked()
    assert dialog.findChild(QLabel, "featureDetailsName").text() == label.feature["name"]
    assert window.project.labels == project_labels and not window.dirty


def test_picker_ignores_panning_and_esc_cancels(window):
    window.workspace_tabs.setCurrentIndex(1)
    QApplication.processEvents()
    _, position = label_at_centre(window)
    picker, viewport = window.feature_pick_button, window.canvas.viewport()
    QTest.mouseClick(picker, Qt.MouseButton.LeftButton)
    QTest.mousePress(viewport, Qt.MouseButton.LeftButton, pos=position)
    QTest.mouseMove(viewport, position+QPoint(60, 20))
    QTest.mouseMove(viewport, position)
    QTest.mouseRelease(viewport, Qt.MouseButton.LeftButton, pos=position)
    assert picker.isChecked() and window.feature_details_dialog is None
    QTest.keyClick(window.canvas, Qt.Key.Key_Escape)
    assert not picker.isChecked()
    QTest.mouseClick(viewport, Qt.MouseButton.LeftButton, pos=position)
    assert window.feature_details_dialog is None


def test_picker_guides_users_when_no_labels_are_displayed(window):
    window.workspace_tabs.setCurrentIndex(1)
    window.show_annotations.setChecked(False)
    window.feature_pick_button.click()
    assert not window.feature_pick_button.isChecked()
    assert window.statusBar().currentMessage() == "Generate and show the feature labels first."


def test_label_list_selection_does_not_open_or_switch_the_dialog(window):
    button = window.feature_details_button
    assert not button.isEnabled()
    window.names.setCurrentRow(0)
    assert button.isEnabled() and window.feature_details_dialog is None
    button.click()
    first = window.feature_details_dialog
    assert first.isVisible()
    window.names.setCurrentRow(1)
    assert window.feature_details_dialog is first
    button.click()
    assert window.feature_details_dialog is not first
    assert not first.isVisible()
    window.names.clearSelection()
    assert not button.isEnabled()


def test_hommel_c_shows_local_official_facts_and_has_an_explicit_source(window, monkeypatch):
    opened = []
    monkeypatch.setattr(QDesktopServices, "openUrl", lambda url: opened.append(url.toString()))
    feature = window.catalog_by_id["10033"]
    origin, year = feature_naming_details(feature)
    assert origin.startswith("Johann;") and year == 2006
    assert feature_naming_details(dict(feature, origin="Current", approval_year=2026)) == ("Current", 2026)
    assert feature_naming_details({"id": "not-in-the-catalogue"}) == ("", None)
    window.show_feature_details(feature)
    dialog = window.feature_details_dialog
    fields = {label.text() for label in dialog.findChildren(QLabel)}
    assert {"Hommel C", "Hommel", "Satellite feature", "51.41 km", "54.91° S   29.82° E", "2006", origin} <= fields
    assert not opened
    source = dialog.findChild(QPushButton, "featureDetailsSource")
    assert not source.autoDefault()
    source.click()
    assert opened == ["https://planetarynames.wr.usgs.gov/Feature/10033"]


def test_offline_details_cover_the_full_catalogue_and_open_for_every_feature_type(window, monkeypatch):
    missing = [feature["id"] for feature in window.catalog if not all(feature_naming_details(feature))]
    assert not missing
    examples = {}
    for feature in window.catalog:
        examples.setdefault(feature["kind"], feature)

    opened = []
    monkeypatch.setattr(QDesktopServices, "openUrl", lambda url: opened.append(url.toString()))
    for feature in examples.values():
        dialog = details_from_renamed_list_item(window, feature)
        fields = {label.text() for label in dialog.findChildren(QLabel)}
        origin, year = feature_naming_details(feature)
        assert {feature["name"], "Name origin", origin, str(year)} <= fields
        dialog.findChild(QPushButton, "featureDetailsSource").click()
    assert opened == [f"https://planetarynames.wr.usgs.gov/Feature/{f['id']}" for f in examples.values()]


def test_every_landing_label_opens_dates_and_the_landing_catalogue_source(window, monkeypatch):
    sites = landing_sites()
    opened = []
    monkeypatch.setattr(QDesktopServices, "openUrl", lambda url: opened.append(url.toString()))
    for site in sites:
        dialog = details_from_renamed_list_item(window, site)
        fields = {label.text() for label in dialog.findChildren(QLabel)}
        assert {site["name"], "Landing site", "Landing date (UTC)", site["landing_date_utc"]} <= fields
        assert "Catalogue diameter" not in fields and "IAU approval year" not in fields
        dialog.findChild(QPushButton, "featureDetailsSource").click()
    assert opened == [site["source"] for site in sites]
