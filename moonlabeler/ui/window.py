# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Fluorine Zhu
"""Widget construction and pure-presentation interaction logic.

MainWindow (app.py) supplies the existing callbacks/state. Preserve
self.<widget> names, signal connections and widget types consumed by app.py.
workspace_tabs indices: calibration=0, annotation=1, reference=2.

Layout contract notes:
- self.scroll is the calibration page's QScrollArea; feature_search must stay
  a descendant of it, alongside the common reference-point controls.
- self.crater_action_panel lives in the calibration page's fixed footer (not
  inside the scroll), so app.py's show/hide keeps the confirmation controls
  reachable while the detector settings scroll.
- crater_overlay_toggle controls temporary detection overlays; crater_outlines
  controls persistent exported annotations. They are independent.
- The manual calibration section (manual_section_toggle / manual_section_block)
  is collapsed by default; ui_set_manual_section_expanded() is the hook for
  app.py to open it on manual picks or identification failures.
- crater_feature is a QListWidget of explicit name choices; each item's
  UserRole holds the catalog feature ID. Searching clears the current choice.
Do not import app.py here (it imports this mixin).
"""
from pathlib import Path
from PySide6.QtCore import Qt, QDate, QDateTime, QEvent, QTimer, QTime, QTimeZone
from PySide6.QtGui import QAction, QFontDatabase, QKeySequence
from PySide6.QtWidgets import (
    QWidget, QFrame, QVBoxLayout, QHBoxLayout, QFormLayout, QGridLayout,
    QPushButton, QToolButton, QLabel, QLineEdit, QComboBox, QSpinBox,
    QDoubleSpinBox, QCheckBox, QDateTimeEdit, QTimeEdit, QGroupBox, QScrollArea,
    QSplitter, QTableWidget, QHeaderView, QListWidget, QAbstractItemView,
    QListView, QTabWidget, QSizePolicy, QSlider,
)
from .capture import CaptureField
from .feature_types import FeatureTypeSelector, feature_type_labels
from ..project import LANGUAGE_CHOICES
from ..map_layers import CONTOUR_INTERVALS
from ..annotation_style import ART_PRESETS
from ..i18n import tr, trf

from .drag import DRAG_KEY as LABEL_DRAG_KEY


def label_drag_hint():
    """The "hold Ctrl and drag a label" hint in the interface language."""
    return trf("按住 {key} 拖动标签", key=LABEL_DRAG_KEY)


class WidePopupComboBox(QComboBox):
    """Combo box whose drop-down widens to the longest item.

    The styled popup otherwise keeps the combo's own width and clips long
    Chinese entries, e.g. 坑缘轮廓（手绘风） or search results.
    """
    def showPopup(self):
        super().showPopup()
        view = self.view()
        widest = view.sizeHintForColumn(0) + 30  # item padding + vertical scrollbar
        view.setFixedWidth(max(widest, self.width()))


class WindowUiMixin:
    # ------------------------------------------------------------------ helpers
    def ui_note(self, text, object_name="noteLabel"):
        """Muted helper copy; pure presentation."""
        note = QLabel(text)
        note.setWordWrap(True)
        note.setObjectName(object_name)
        return note

    def ui_form(self, parent=None):
        form = QFormLayout(parent)
        # Cocoa's styled group boxes can clip the last form row without a
        # bottom inset, especially the checkbox indicator.
        form.setContentsMargins(0, 4, 0, 10 if parent is not None else 0)
        form.setVerticalSpacing(7)
        form.setHorizontalSpacing(10)
        # macOS otherwise keeps short fields at their tiny size hints, which
        # also leaves too little room for the popup's checkmark and text.
        form.setFieldGrowthPolicy(QFormLayout.FieldGrowthPolicy.AllNonFixedFieldsGrow)
        return form

    def ui_combo(self, minimum_contents_length=None):
        """Combo with a stylesheet-friendly view whose popup fits its items."""
        combo = WidePopupComboBox()
        combo.setView(QListView(combo))
        if minimum_contents_length is not None:
            combo.setMinimumContentsLength(minimum_contents_length)
            combo.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        return combo

    def ui_numeric_slider(self, value, name, maximum, suffix=""):
        slider = QSlider(Qt.Orientation.Horizontal)
        slider.setRange(0, maximum)
        slider.setValue(value)
        slider.setTracking(True)
        slider.setMinimumHeight(28)
        slider.setAccessibleName(name)
        readout = QSpinBox()
        readout.setRange(0, maximum)
        readout.setSuffix(suffix)
        readout.setValue(value)
        readout.setKeyboardTracking(False)
        readout.setObjectName("sliderValue")
        readout.setAccessibleName(name)
        readout.setFixedWidth(80 if suffix else 64)
        readout.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        slider.valueChanged.connect(readout.setValue)
        readout.valueChanged.connect(slider.setValue)
        row = QHBoxLayout()
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(10)
        row.addWidget(slider, 1)
        row.addWidget(readout)
        return slider, readout, row

    def ui_percent_slider(self, value, name):
        slider, readout, row = self.ui_numeric_slider(value, name, 100, "%")
        for control in (slider, readout):
            control.setToolTip(tr("首次应用后，拖动立即更新图层不透明度；滚轮只滚动面板。"))
        return slider, readout, row

    # Manual calibration section (collapsed by default). These two methods are
    # the presentation hook for app.py: open the section when a manual pick
    # starts or after identification fails, close it on flow completion.
    def ui_set_manual_section_expanded(self, expanded):
        self.manual_section_toggle.setChecked(bool(expanded))

    def ui_manual_section_expanded(self):
        return self.manual_section_toggle.isChecked()

    def ui_expand_for_pick(self):
        """Extra listener on pick_button.clicked: entering manual picking must
        surface the section. No-op when it is already open (the usual case,
        since the button itself lives inside it)."""
        self.ui_set_manual_section_expanded(True)

    def ui_reset_for_new_photo(self):
        self.ui_crater_scroll_timer.stop()
        self.ui_reference_scroll_timer.stop()
        self.ui_reference_scroll_target = None
        self.workspace_tabs.setCurrentIndex(0)
        self.registration_tabs.setCurrentWidget(self.crater_tab)
        for toggle in (self.manual_section_toggle, self.ui_reference_toggle,
                       self.ui_manual_pick_toggle, self.ui_crater_tools_toggle,
                       self.crater_settings_toggle, self.mask_section_toggle):
            toggle.setChecked(False)
        self.scroll.verticalScrollBar().setValue(0)
        self.review_page_changed()

    def ui_size_review_list(self, widget, maximum_rows):
        count = widget.count()
        widget.setVisible(count > 0)
        if count:
            row_height = max(24, widget.sizeHintForRow(0))
            widget.setFixedHeight(min(count, maximum_rows)*row_height + 2*widget.frameWidth() + 4)

    def ui_refresh_crater_hits_view(self, *args):
        """Show actual matches without consuming space for an empty list."""
        self.ui_size_review_list(self.crater_feature, 2)

    def ui_refresh_crater_review(self):
        if not hasattr(self, 'crater_action_panel'):
            return  # The detector controls are constructed before the footer.
        self.ui_size_review_list(self.crater_list, 3)
        self.ui_crater_review_block.setVisible(bool(self.crater_candidates))
        self.ui_crater_tools_toggle.setVisible(bool(self.crater_candidates))
        self.ui_crater_tools_block.setVisible(bool(self.crater_candidates) and self.ui_crater_tools_toggle.isChecked())
        index = self.crater_list.currentRow()
        candidate = self.crater_candidates[index] if 0 <= index < len(self.crater_candidates) else None
        self.ui_crater_selection.setText(
            trf("候选 {number:02d} · ({x:.0f}, {y:.0f}) · 半径 {radius:.0f} px",
                number=index+1, x=candidate.x, y=candidate.y, radius=(candidate.major+candidate.minor)/2)
            if candidate else tr("未选择候选坑"))
        item = self.crater_feature.currentItem()
        name = trf("地名：{name}", name=tr(item.text())) if item is not None else tr("地名：未选择")
        self.ui_crater_name.setText(self.ui_crater_name.fontMetrics().elidedText(
            name, Qt.TextElideMode.ElideRight, max(120, self.crater_action_panel.width()-20)))
        self.ui_crater_name.setToolTip(name)
        count = len(self.project.anchors)
        self.crater_finish_button.setText(trf("查看参考点（{count}）", count=count) if count else tr("查看参考点"))
        self.ui_refresh_crater_hits_view()
        self.ui_update_registration_height()

    def ui_update_registration_height(self, *args):
        # The former second page has been removed. The one remaining page can
        # use Qt's natural layout height, including expanded reference folds.
        self.registration_tabs.setMaximumHeight(16777215)

    def ui_scroll_to_crater_controls(self):
        self.ui_crater_scroll_timer.start(0)

    def ui_reveal_crater_controls(self):
        if self.crater_action_panel.isVisible() and self.registration_tabs.currentWidget() is self.crater_tab:
            control = self.crater_search if self.crater_candidates else self.crater_button
            self.ui_reveal_control(control)

    def ui_reveal_control(self, control):
        # Scroll the full frame, not Qt's input cursor / item-view focus rect.
        center = control.mapTo(self.scroll.widget(), control.rect().center())
        self.scroll.ensureVisible(center.x(), center.y(), 0, control.height()//2+12)

    def ui_scroll_to_reference_points(self, control):
        self.ui_reference_scroll_target = control
        self.ui_reference_scroll_timer.start(0)

    def ui_reveal_reference_controls(self):
        control = self.ui_reference_scroll_target
        if control is None:
            return
        if not self.ui_reference_block.isVisible() or self.workspace_tabs.currentIndex() != 0:
            self.ui_reference_scroll_target = None
            return
        if self.ui_reference_block.height() < self.ui_reference_block.sizeHint().height():
            return
        # The fold's Resize event schedules another pass if Qt is still
        # expanding its parent. Ordinary resizing/typing never starts a scroll.
        self.ui_reveal_control(control)
        top = control.mapTo(self.scroll.viewport(), control.rect().topLeft()).y()
        if 0 <= top and top+control.height() <= self.scroll.viewport().height():
            self.ui_reference_scroll_target = None

    def resizeEvent(self, event):
        super().resizeEvent(event)
        if hasattr(self, 'ui_crater_scroll_timer'):
            self.ui_refresh_crater_review()

    def ui_update_time_summary(self, *args):
        """Keep imported/saved seconds visible even with the minute editor open."""
        self.capture_time_toggle.setText(
            trf("具体时间 · UTC {time}", time=self.capture_time.time().toString('HH:mm:ss')))

    def ui_sync_capture_fields(self):
        day, time = self.date.date(), self.date.time()
        for field, value in ((self.ui_year, day.year()), (self.ui_month, day.month()),
                             (self.ui_day, day.day()), (self.ui_hour, time.hour()),
                             (self.ui_minute, time.minute())):
            text = f'{value:0{field.digits}d}'
            if field.text() != text:
                field.setText(text)
        self.ui_capture_error.hide()

    def ui_edit_capture_date(self, *args):
        fields = (self.ui_year, self.ui_month, self.ui_day)
        if any(len(field.text()) != field.digits for field in fields):
            return
        day = QDate(*(int(field.text()) for field in fields))
        if not day.isValid() or not self.date.minimumDate() <= day <= self.date.maximumDate():
            self.ui_capture_error.setText(tr('日期无效，请检查年月日'))
            self.ui_capture_error.show()
            return
        self.ui_capture_error.hide()
        self.date.setDate(day)

    def ui_edit_capture_time(self, *args):
        if len(self.ui_hour.text()) != 2 or len(self.ui_minute.text()) != 2:
            return
        time = QTime(int(self.ui_hour.text()), int(self.ui_minute.text()), self.date.time().second())
        if time.isValid():
            self.date.setTime(time)

    def ui_capture_inputs_valid(self):
        fields = (self.ui_year, self.ui_month, self.ui_day, self.ui_hour, self.ui_minute)
        valid = all(len(field.text()) == field.digits and field.minimum <= int(field.text()) <= field.maximum
                    for field in fields)
        if valid:
            day = QDate(*(int(field.text()) for field in fields[:3]))
            valid = day.isValid() and self.date.minimumDate() <= day <= self.date.maximumDate()
        if not valid:
            self.ui_capture_error.setText(tr('请完整填写有效的日期和 UTC 时分'))
            self.ui_capture_error.show()
        return valid

    def ui_reconcile_confirm_bar(self, expanded):
        """While 辅助找坑 review is active, the fixed confirmation bar must not
        outlive a manually collapsed section. app.py re-evaluates the bar on
        every review-page change, so stashing it here stays consistent."""
        if not expanded and self.crater_action_panel.isVisible():
            self.crater_action_panel.hide()

    def eventFilter(self, watched, event):
        # app.py reveals the cancel button when a manual pick starts and the
        # crater confirmation bar when 辅助找坑 review starts; expand the
        # collapsed manual section at the same moment so those controls are
        # actually on screen. Pure presentation: app.py keeps its own flow.
        if event.type() == QEvent.Type.Show and watched in (getattr(self, "cancel_pick_button", None),
                                                            getattr(self, "crater_action_panel", None)):
            if not self.manual_section_toggle.isChecked():
                self.manual_section_toggle.setChecked(True)
            if watched is self.cancel_pick_button:
                self.ui_manual_pick_toggle.setChecked(True)
        if watched is getattr(self, 'crater_tab', None) and event.type() in (QEvent.Type.LayoutRequest, QEvent.Type.Resize):
            self.ui_update_registration_height()
        if (watched is getattr(self, 'ui_reference_block', None)
                and event.type() in (QEvent.Type.LayoutRequest, QEvent.Type.Resize)
                and getattr(self, 'ui_reference_scroll_target', None) is not None):
            self.ui_reference_scroll_timer.start(0)
        return super().eventFilter(watched, event)

    def ui_collapsible(self, title, expanded=False):
        """Disclosure triangle plus a hidden content block, shared by the
        crater detector settings and the DEM render parameters."""
        toggle = QToolButton()
        toggle.setObjectName("sectionToggle")
        toggle.setCheckable(True)
        toggle.setToolButtonStyle(Qt.ToolButtonStyle.ToolButtonTextBesideIcon)
        toggle.setArrowType(Qt.ArrowType.DownArrow if expanded else Qt.ArrowType.RightArrow)
        toggle.setText(title)
        block = QWidget()
        layout = QVBoxLayout(block)
        layout.setContentsMargins(0, 4, 0, 0)
        layout.setSpacing(7)

        def sync(is_expanded):
            block.setVisible(is_expanded)
            toggle.setArrowType(Qt.ArrowType.DownArrow if is_expanded else Qt.ArrowType.RightArrow)
        toggle.toggled.connect(sync)
        sync(expanded)
        return toggle, block, layout

    def ui_section_header(self, toggle):
        """Promote a collapsible toggle to a top-level section heading that
        shares the group boxes' hairline, so folds and groups read as peers."""
        toggle.setObjectName("sectionHeader")
        rule = QFrame()
        rule.setObjectName("sectionRule")
        row = QHBoxLayout(rule)
        row.setContentsMargins(0, 0, 0, 1)
        row.addWidget(toggle)
        row.addStretch()
        return rule

    def ui_subheading(self, text):
        label = QLabel(text)
        label.setObjectName("subheading")
        return label

    # Pure-UI conveniences: select the first search hit on Enter, and let
    # Escape leave the canvas pick mode. They only change selection state and
    # reuse the existing business entry points.
    def ui_select_first_feature(self):
        if self.feature_list.count():
            self.feature_list.setCurrentRow(0)

    def ui_select_first_crater_match(self):
        if self.crater_feature.count():
            self.crater_feature.setCurrentRow(0)

    def ui_select_first_terrain_match(self):
        if self.terrain_center.count():
            self.terrain_center.setCurrentIndex(0)

    def ui_cancel_pick(self):
        if self.mask_editor.mode is not None:
            self.mask_editor.cancel()
        self.cancel_pick()

    # ------------------------------------------------------------------ toolbar
    def build_toolbar(self):
        self.toolbar = self.addToolBar(tr("文件与导出"))
        self.toolbar.setObjectName("mainToolbar")
        self.toolbar.setMovable(False)
        self.settings_toolbar = self.addToolBar(tr("软件设置"))
        self.settings_toolbar.setObjectName("settingsToolbar")
        self.settings_toolbar.setMovable(False)
        self.actions = []
        def action(text, callback, shortcut=None, *, toolbar=None):
            a = QAction(text, self)
            a.triggered.connect(lambda checked=False: callback())
            if shortcut:
                a.setShortcut(QKeySequence(shortcut))
            (self.toolbar if toolbar is None else toolbar).addAction(a)
            self.actions.append(a)
            return a
        primary = action(tr("打开照片"), lambda: self.open_image(), "Ctrl+O")
        self.toolbar.widgetForAction(primary).setProperty("primary", True)
        action(tr("打开工程"), lambda: self.open_project(), "Ctrl+Shift+O")
        action(tr("保存工程"), self.save_project, "Ctrl+S")
        self.toolbar.addSeparator()
        action(tr("导出 PNG"), self.export_png)
        action(tr("导出 SVG"), self.export_vector)
        self.toolbar.addSeparator()
        actual_size = action(tr("原始大小"), self.zoom_actual, "Ctrl+1")
        actual_size.setToolTip(tr("以原始大小显示"))
        action(tr("适合窗口"), self.fit_canvas, "Ctrl+0")
        zoom_in = action("+", self.zoom_in, "Ctrl++")
        zoom_in.setShortcuts([QKeySequence("Ctrl++"), QKeySequence("Ctrl+=")])
        zoom_in.setToolTip(tr("放大"))
        zoom_out = action("−", self.zoom_out, "Ctrl+-")
        zoom_out.setToolTip(tr("缩小"))
        spacer = QWidget()
        spacer.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Preferred)
        self.toolbar.addWidget(spacer)
        self.show_annotations = QCheckBox(tr("显示标注"))
        self.show_annotations.setChecked(True)
        self.show_annotations.setToolTip(tr("仅切换画布上的地名、引线和坑缘；导出不受影响。"))
        self.show_annotations.toggled.connect(self.update_annotation_preview)
        self.toolbar.addWidget(self.show_annotations)
        self.show_mask = QCheckBox(tr("显示蒙版"))
        self.show_mask.setToolTip(tr("仅切换红色蒙版的显示；隐藏后排除区域仍用于识别。"))
        self.show_mask.toggled.connect(self.update_mask_preview)
        self.toolbar.addWidget(self.show_mask)
        settings_spacer = QWidget()
        settings_spacer.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Preferred)
        self.settings_toolbar.addWidget(settings_spacer)
        action(tr("打开示例"), self.open_example, toolbar=self.settings_toolbar)
        action(tr("计算设置"), self.compute_settings_dialog, toolbar=self.settings_toolbar)
        self.ui_language_action = action(tr("界面语言 / Language"), self.choose_ui_language, "Ctrl+Shift+L",
                                         toolbar=self.settings_toolbar)
        action(tr("帮助"), self.help_dialog, toolbar=self.settings_toolbar)
        action(tr("致谢"), self.about_dialog, toolbar=self.settings_toolbar)
        # Reserve enough space for settings but let the toolbar fill the row.
        # Its leading spacer keeps buttons aligned to the right; a fixed width
        # leaves an unpainted gap when QMainWindow has extra space to allocate.
        self.settings_toolbar.ensurePolished()
        self.settings_toolbar.setMinimumWidth(self.settings_toolbar.sizeHint().width())
        extension = self.toolbar.findChild(QToolButton, 'qt_toolbar_ext_button')
        if extension is not None:
            extension.setToolTip(tr('更多操作'))
            extension.setAccessibleName(tr('更多操作'))
        delete = QAction(tr("隐藏所选名称"), self)
        delete.setShortcut(QKeySequence("Backspace"))
        delete.triggered.connect(self.hide_selected)
        delete.setShortcutContext(Qt.ShortcutContext.WidgetWithChildrenShortcut)
        self.canvas.addAction(delete)
        escape = QAction(tr("取消拾取"), self)
        escape.setShortcut(QKeySequence(Qt.Key.Key_Escape))
        escape.setShortcutContext(Qt.ShortcutContext.WidgetWithChildrenShortcut)
        escape.triggered.connect(lambda checked=False: self.ui_cancel_pick())
        self.canvas.addAction(escape)

    # ------------------------------------------------------------------ sidebar
    def set_map_layer_status(self, message="", *, terminator=False):
        label = self.terminator_status if terminator else self.map_layer_status
        label.setText(message)
        label.setVisible(bool(message))

    def update_map_controls(self, *args):
        original = self.art_style.currentData() == "standard"
        available = self.image is not None and self.project.geometry is not None and self.project.matrix is not None
        self.overview_toggle.setEnabled(available)
        self.generate_labels_button.setEnabled(available)
        self.font_family.setEnabled(original)
        self.font_weight.setEnabled(original)
        self.ui_font_step.setEnabled(original)
        self.font_pixels_hint.setVisible(original)
        self.color_button.setEnabled(original)
        self.landing_color_button.setEnabled(original and self.landing_sites_toggle.isChecked())
        self.crater_outlines.setEnabled(original)
        self.crater_outline_shape.setEnabled(original and self.crater_outlines.isChecked())
        has_map = bool(self.grid_spacing.currentData()) or self.elevation_toggle.isChecked() or self.contour_toggle.isChecked()
        self.map_light_toggle.setEnabled(has_map)
        light_controls = self.lit.isChecked() or (has_map and self.map_light_toggle.isChecked())
        for slider, readout, enabled in (
                (self.grid_opacity, self.grid_opacity_value, bool(self.grid_spacing.currentData())),
                (self.elevation_opacity, self.elevation_opacity_value, self.elevation_toggle.isChecked()),
                (self.contour_opacity, self.contour_opacity_value, self.contour_toggle.isChecked()),
                (self.terminator_opacity, self.terminator_opacity_value, self.terminator_toggle.isChecked()),
                (self.map_light_threshold, self.map_light_readout, light_controls)):
            slider.setEnabled(enabled)
            readout.setEnabled(enabled)
        self.elevation_palette.setEnabled(self.elevation_toggle.isChecked())
        self.contour_interval.setEnabled(self.contour_toggle.isChecked())
        self.terminator_source.setEnabled(self.terminator_toggle.isChecked())
        self.map_light_auto.setEnabled(light_controls and self.image is not None)

    def select_art_style(self, *args):
        if self.rebuilding:
            return
        style = self.art_style.currentData()
        # Stage the whole preset together; live slider/mask handlers must not
        # partially update the previously applied project during this switch.
        self.rebuilding = True
        try:
            if style == "standard":
                self.grid_spacing.setCurrentIndex(self.grid_spacing.findData(0))
                for toggle in (self.elevation_toggle, self.contour_toggle,
                               self.terminator_toggle, self.map_light_toggle):
                    toggle.setChecked(False)
            elif style in ART_PRESETS:
                preset = ART_PRESETS[style]
                self.elevation_palette.setCurrentIndex(self.elevation_palette.findData(preset.palette))
                self.elevation_toggle.setChecked(True)
                self.contour_toggle.setChecked(True)
                self.elevation_opacity.setValue(preset.elevation_opacity)
                self.contour_opacity.setValue(preset.contour_opacity)
                self.map_light_toggle.setChecked(True)
        finally:
            self.rebuilding = False
        self.update_map_controls()
        self.style_changed()

    def build_sidebar(self):
        self._annotation_ui_ready = False
        self.sidebar = QWidget()
        self.sidebar.setObjectName("inspectorPanel")
        self.sidebar.setMinimumWidth(340)
        self.sidebar.setMaximumWidth(432)
        outer = QVBoxLayout(self.sidebar)
        outer.setContentsMargins(14, 12, 12, 12)
        outer.setSpacing(10)

        self.workspace_tabs = QTabWidget()
        self.workspace_tabs.setObjectName("workspaceTabs")
        self.workspace_tabs.setDocumentMode(True)
        self.workspace_tabs.tabBar().setDrawBase(False)
        outer.addWidget(self.workspace_tabs, 1)

        def workspace_page(caption, *, actions_at_top=False):
            """Scroll settings independently of the page's fixed action area."""
            container = QWidget()
            container_box = QVBoxLayout(container)
            container_box.setContentsMargins(10, 8, 10, 10)
            container_box.setSpacing(8)
            scroll = QScrollArea()
            scroll.setWidgetResizable(True)
            scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
            content = QWidget()
            page = QVBoxLayout(content)
            page.setContentsMargins(0, 0, 4, 8)
            page.setSpacing(8)
            scroll.setWidget(content)
            container_box.addWidget(scroll, 1)
            footer = QWidget()
            footer_box = QVBoxLayout(footer)
            footer_box.setContentsMargins(0, 4, 0, 0)
            footer_box.setSpacing(8)
            if actions_at_top:
                footer_box.setContentsMargins(0, 0, 0, 4)
                container_box.insertWidget(0, footer)
            else:
                container_box.addWidget(footer)
            self.workspace_tabs.addTab(container, caption)
            return page, footer_box, scroll

        layout, calibration_footer, calibration_scroll = workspace_page(tr("校准"))
        labels_layout, annotation_actions, self.annotation_scroll = workspace_page(tr("标注"), actions_at_top=True)
        self.annotation_action_panel = annotation_actions.parentWidget()
        reference_layout, _, _ = workspace_page(tr("参考"))
        self.scroll = calibration_scroll

        # -------------------------------------------------- 校准 · 拍摄条件
        group = QGroupBox(tr("拍摄条件"))
        self.geometry_group = group
        form = self.ui_form(group)
        self.capture_mode = WidePopupComboBox()
        for caption, mode in ((tr("自动"), "auto"), (tr("相机直拍"), "direct"), (tr("目镜后"), "afocal")):
            self.capture_mode.addItem(caption, mode)
        self.capture_mode.setToolTip(
            tr("自动：必要时尝试畸变校正；相机直拍：跳过目镜畸变校正；"
            "目镜后：允许校正，仍先尝试普通配准。\n"
            "切换后点击“自动识别并标注”应用。参考点配准和手动校准不受此选项影响。"))
        self.capture_mode.currentIndexChanged.connect(self.capture_mode_changed)
        form.addRow(tr("拍摄方式"), self.capture_mode)
        self.date = QDateTimeEdit(QDateTime.currentDateTimeUtc(), group)
        self.date.setTimeZone(QTimeZone(b"UTC"))
        self.date.setDateTime(QDateTime.currentDateTimeUtc())
        self.date.setDisplayFormat("yyyy-MM-dd")
        self.date.setTime(QTime(15, 0))
        self.date.setToolTip(tr("默认 UTC 15:00；展开“具体时间”可修改。修改日期或收起设置不会重置已选时间。"))
        self.date.setCalendarPopup(True)
        self.date.hide()  # The timestamp model also retains project-loading APIs.
        date_inputs = QWidget()
        date_row = QHBoxLayout(date_inputs)
        date_row.setContentsMargins(0, 0, 0, 0)
        date_row.setSpacing(5)
        self.ui_year = CaptureField(4, self.date.minimumDate().year(), self.date.maximumDate().year(), tr('年'))
        self.ui_month = CaptureField(2, 1, 12, tr('月'))
        self.ui_day = CaptureField(2, 1, 31, tr('日'))
        self.ui_hour = CaptureField(2, 0, 23, tr('UTC 时'))
        self.ui_minute = CaptureField(2, 0, 59, tr('分'))
        self.ui_year.next_field = self.ui_month
        self.ui_month.next_field = self.ui_day
        self.ui_day.next_field = self.ui_hour
        self.ui_hour.next_field = self.ui_minute
        for field, suffix, stretch in ((self.ui_year, tr('年'), 2), (self.ui_month, tr('月'), 1), (self.ui_day, tr('日'), 1)):
            date_row.addWidget(field, stretch)
            date_row.addWidget(QLabel(suffix))
            field.textEdited.connect(self.ui_edit_capture_date)
            field.editingFinished.connect(self.ui_edit_capture_date)
        form.addRow(tr('拍摄日期'), date_inputs)
        self.ui_capture_error = self.ui_note('', 'statusLabel')
        self.ui_capture_error.hide()
        form.addRow(self.ui_capture_error)
        self.capture_time_toggle, self.capture_time_block, time_box = self.ui_collapsible(tr("具体时间 · UTC 15:00:00"))
        self.capture_time = QTimeEdit(QTime(15, 0), self.capture_time_block)
        # 时:分 keeps typed entry short — 两位小时后自动跳到分钟，无需点击定位或删除；
        # 秒保留默认或工程原值，仍随 time() 一起读写。
        self.capture_time.setDisplayFormat("HH:mm")
        self.capture_time.setToolTip(tr("输入 UTC 时:分；秒保留默认或工程原值。北京时间需减 8 小时，注意日期跨天。"))
        time_form = self.ui_form()
        self.capture_time.hide()
        time_inputs = QWidget()
        time_row = QHBoxLayout(time_inputs)
        time_row.setContentsMargins(0, 0, 0, 0)
        time_row.setSpacing(5)
        for field, suffix in ((self.ui_hour, tr('时')), (self.ui_minute, tr('分'))):
            time_row.addWidget(field, 1)
            time_row.addWidget(QLabel(suffix))
            field.textEdited.connect(self.ui_edit_capture_time)
            field.editingFinished.connect(self.ui_edit_capture_time)
        time_form.addRow(tr("时间（UTC）"), time_inputs)
        time_box.addLayout(time_form)
        self.reset_capture_time = QPushButton(tr("恢复默认 15:00:00 UTC"))
        self.reset_capture_time.clicked.connect(lambda: self.date.setTime(QTime(15, 0)))
        time_box.addWidget(self.reset_capture_time)
        form.addRow(self.capture_time_toggle)
        form.addRow(self.capture_time_block)
        self.capture_time.timeChanged.connect(self.date.setTime)
        self.date.dateTimeChanged.connect(self.sync_capture_time)
        self.date.dateTimeChanged.connect(self.ui_sync_capture_fields)
        self.capture_time_toggle.toggled.connect(self.ui_update_time_summary)
        self.date.dateTimeChanged.connect(self.geometry_changed)
        self.ui_sync_capture_fields()
        self.topocentric = QCheckBox(tr("使用拍摄地点"))
        self.topocentric.toggled.connect(self.geometry_changed)
        form.addRow(self.topocentric)
        self.latitude, self.longitude = QDoubleSpinBox(), QDoubleSpinBox()
        self.latitude.setRange(-90, 90)
        self.longitude.setRange(-180, 180)
        for control in (self.latitude, self.longitude):
            control.setDecimals(4)
            control.valueChanged.connect(self.geometry_changed)
        form.addRow(tr("纬度（北为正）"), self.latitude)
        form.addRow(tr("经度（东为正）"), self.longitude)
        def show_location(checked, location_form=form):
            location_form.setRowVisible(self.latitude, checked)
            location_form.setRowVisible(self.longitude, checked)
        self.topocentric.toggled.connect(show_location)
        show_location(False)
        layout.addWidget(group)

        # -------------------------------------------------- 校准 · 自动识别
        # The optional exclusion mask is an identification input, so it sits
        # inside this group, just above the button it affects.
        group = QGroupBox(tr("自动识别"))
        auto_layout = QVBoxLayout(group)
        auto_layout.setContentsMargins(0, 4, 0, 0)
        auto_layout.setSpacing(8)
        self.mask_section_toggle, self.mask_section_block, mask_box = self.ui_collapsible(tr("排除干扰区域（可选）"))
        auto_layout.addWidget(self.mask_section_toggle)
        auto_layout.addWidget(self.mask_section_block)
        self.mask_enabled = QCheckBox(tr("启用排除区域"))
        self.mask_enabled.setChecked(True)
        self.mask_enabled.toggled.connect(self.mask_editor.set_enabled)
        mask_box.addWidget(self.mask_enabled)
        row = QHBoxLayout()
        self.mask_brush = QPushButton(tr("画笔"))
        self.mask_eraser = QPushButton(tr("橡皮擦"))
        for button, mode in ((self.mask_brush, 'paint'), (self.mask_eraser, 'erase')):
            button.setCheckable(True)
            button.clicked.connect(lambda checked=False, mode=mode: self.start_mask_edit(mode))
            row.addWidget(button)
        mask_box.addLayout(row)
        row = QHBoxLayout()
        row.addWidget(QLabel(tr("画笔直径")))
        self.mask_brush_size = QSlider(Qt.Orientation.Horizontal)
        self.mask_brush_size.setRange(2, 2000)
        self.mask_brush_size.setValue(80)
        self.mask_brush_readout = QSpinBox()
        self.mask_brush_readout.setRange(2, 2000)
        self.mask_brush_readout.setSuffix(" px")
        self.mask_brush_readout.setValue(80)
        self.mask_brush_readout.setFixedWidth(90)
        self.mask_brush_size.valueChanged.connect(self.mask_brush_readout.setValue)
        self.mask_brush_readout.valueChanged.connect(self.mask_brush_size.setValue)
        self.mask_brush_size.valueChanged.connect(lambda value: self.mask_editor.set_radius(value/2))
        self.mask_brush_size.setToolTip(tr("拖动调整画笔和橡皮擦直径，按原图像素计算。"))
        row.addWidget(self.mask_brush_size, 1)
        row.addWidget(self.mask_brush_readout)
        mask_box.addLayout(row)
        row = QHBoxLayout()
        self.mask_undo = QPushButton(tr("撤销"))
        self.mask_redo = QPushButton(tr("重做"))
        self.mask_clear = QPushButton(tr("清空"))
        self.mask_finish = QPushButton(tr("完成"))
        for button, callback in ((self.mask_undo, self.mask_editor.undo), (self.mask_redo, self.mask_editor.redo),
                                 (self.mask_clear, self.mask_editor.clear), (self.mask_finish, self.mask_editor.finish)):
            button.clicked.connect(callback)
            row.addWidget(button)
        mask_box.addLayout(row)
        self.mask_status = self.ui_note(tr("打开照片后，用画笔涂抹文字、插图等干扰区域。"))
        mask_box.addWidget(self.mask_status)
        mask_box.addWidget(self.ui_note(tr("红色区域不参与识别和辅助找坑；原图与导出保持不变。拖动涂抹，空格加拖动平移，滚轮缩放，Esc 取消。")))
        self.mask_section_toggle.toggled.connect(lambda checked: None if checked else self.mask_editor.finish())

        self.identify_button = QPushButton(tr("自动识别并标注"))
        self.identify_button.setToolTip(tr("按上方拍摄日期识别。首次需下载星历和高程数据，之后可离线使用。"))
        self.identify_button.setProperty("primary", True)
        self.identify_button.clicked.connect(self.identify_photo)
        auto_layout.addWidget(self.identify_button)
        self.identification_status = QLabel(tr("未识别"))
        self.identification_status.setWordWrap(True)
        self.identification_status.setObjectName("statusStrong")
        auto_layout.addWidget(self.identification_status)
        layout.addWidget(group)

        # -------------------------------------------------- 校准 · 手动校准（默认折叠）
        # Collapsed so the automatic flow owns the page; ui_set_manual_section_expanded()
        # is the hook app.py uses to open it when a manual pick starts or after
        # identification fails. The toggle below stays visible as the entry point.
        self.manual_section_toggle, self.manual_section_block, group_box = \
            self.ui_collapsible(tr("辅助找坑与参考点"))
        self.manual_section_toggle.setToolTip(tr("自动识别失败或结果不准时，用候选坑、手动补点和参考点完成校准。"))
        layout.addWidget(self.ui_section_header(self.manual_section_toggle))
        layout.addWidget(self.manual_section_block)
        self.registration_tabs = QTabWidget()
        self.registration_tabs.setObjectName("subTabs")
        self.registration_tabs.setDocumentMode(True)
        self.registration_tabs.tabBar().setDrawBase(False)
        self.registration_tabs.tabBar().setElideMode(Qt.TextElideMode.ElideNone)
        self.ui_manual_pick_toggle, self.ui_manual_pick_block, box = self.ui_collapsible(tr("手动补点"))
        manual = self.ui_manual_pick_block
        automatic = QWidget()
        terrain = QWidget()
        craters = QWidget()
        self.registration_tabs.addTab(craters, tr("辅助找坑"))
        self.registration_tabs.tabBar().hide()
        self.crater_tab = craters
        self.crater_tab.installEventFilter(self)
        self.manual_tab = manual
        self.reference_tabs = QTabWidget()
        self.reference_tabs.setObjectName("subTabs")
        self.reference_tabs.setDocumentMode(True)
        self.reference_tabs.tabBar().setDrawBase(False)
        self.reference_tabs.addTab(automatic, tr("影像匹配"))
        self.reference_tabs.addTab(terrain, tr("DEM 模拟"))
        reference_layout.addWidget(self.ui_note(tr("校准页的自动识别不理想时，可在此用参考影像自动配准，或生成 DEM 模拟图核对地形。")))
        reference_layout.addWidget(self.reference_tabs, 1)
        reference_layout.addStretch()
        group_box.addWidget(self.registration_tabs)
        # With the manual section collapsed the page is shorter than the
        # viewport; the trailing stretch keeps sections at their natural height
        # instead of being stretched apart.
        layout.addStretch(1)

        # 影像匹配（自动配准入口）
        auto_box = QVBoxLayout(automatic)
        auto_box.setContentsMargins(0, 6, 0, 0)
        auto_box.setSpacing(8)
        self.nasa_button = QPushButton(tr("自动配准 · NASA 同时刻影像"))
        self.nasa_button.clicked.connect(self.auto_nasa)
        auto_box.addWidget(self.nasa_button)
        self.local_button = QPushButton(tr("自动配准 · 本地参考工程"))
        self.local_button.clicked.connect(self.auto_local)
        auto_box.addWidget(self.local_button)
        auto_box.addWidget(self.ui_note(tr("NASA 参考支持 2026 年，需联网。")))
        self.nasa_button.setToolTip(tr("使用地心视角。高倍局部照片可能因参考细节不足而无法匹配。"))
        auto_box.addStretch()

        # 地形点（手动地形参考点）
        box.addWidget(self.ui_note(tr("没有合适候选时，选择地名后在照片中取点。")))
        box.addWidget(QLabel(tr("1  选择地名")))
        self.feature_search = QLineEdit()
        self.feature_search.setPlaceholderText(tr("搜索已知地形：哥白尼 / Copernicus"))
        self.feature_search.textChanged.connect(self.search_features)
        self.feature_search.returnPressed.connect(self.ui_select_first_feature)
        box.addWidget(self.feature_search)
        self.feature_list = QListWidget()
        self.feature_list.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.feature_list.setMaximumHeight(120)
        self.feature_list.itemDoubleClicked.connect(lambda item: self.start_pick())
        box.addWidget(self.feature_list, 1)
        box.addWidget(QLabel(tr("2  标记地形中心")))
        self.manual_guide = self.ui_note(tr("请打开照片"), "statusStrong")
        box.addWidget(self.manual_guide)
        self.pick_button = QPushButton(tr("选择地名后取点"))
        self.pick_button.setToolTip(tr("点击按钮，再到照片中点所选坑的完整坑缘中心。不要点亮斑或阴影中心；可先放大照片。同名取点会更新位置。"))
        self.pick_button.clicked.connect(self.start_pick)
        self.pick_button.clicked.connect(self.ui_expand_for_pick)
        box.addWidget(self.pick_button)
        self.cancel_pick_button = QPushButton(tr("取消取点 · Esc"))
        self.cancel_pick_button.clicked.connect(self.cancel_pick)
        self.cancel_pick_button.hide()
        box.addWidget(self.cancel_pick_button)
        self.ui_reference_toggle, self.ui_reference_block, points_box = self.ui_collapsible(tr("参考点与配准"))
        self.ui_reference_scroll_target = None
        self.ui_reference_scroll_timer = QTimer(self)
        self.ui_reference_scroll_timer.setSingleShot(True)
        self.ui_reference_scroll_timer.timeout.connect(self.ui_reveal_reference_controls)
        self.ui_reference_block.installEventFilter(self)
        self.anchor_count = QLabel(tr("0 个有效参考点 · 最少 3 个"))
        points_box.addWidget(self.anchor_count)
        self.anchor_table = QTableWidget(0, 3)
        self.anchor_table.setHorizontalHeaderLabels([tr("使用"), tr("地形"), tr("偏差 px")])
        self.anchor_table.horizontalHeader().setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)
        self.anchor_table.setColumnWidth(0, 40)
        self.anchor_table.setColumnWidth(2, 65)
        self.anchor_table.setMaximumHeight(140)
        self.anchor_table.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.anchor_table.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
        self.anchor_table.verticalHeader().setVisible(False)
        self.anchor_table.setAlternatingRowColors(True)
        self.anchor_table.verticalHeader().setDefaultSectionSize(26)
        self.anchor_table.itemChanged.connect(self.anchor_enabled_changed)
        self.anchor_table.cellDoubleClicked.connect(self.repick_anchor)
        self.anchor_table.setToolTip(tr("编号对应照片上的十字；双击重选，取消勾选停用。拟合偏差只表示参考点的一致性。"))
        points_box.addWidget(self.anchor_table, 1)
        row = QHBoxLayout()
        remove = QPushButton(tr("移除参考点"))
        remove.clicked.connect(self.remove_anchor)
        clear = QPushButton(tr("清空"))
        clear.clicked.connect(self.clear_anchors)
        row.addWidget(remove)
        row.addWidget(clear)
        points_box.addLayout(row)
        self.solve_button = QPushButton(tr("按参考点手动校准"))
        self.solve_button.setProperty("primary", True)
        self.solve_button.clicked.connect(self.solve_manual)
        self.guided_identify_button = QPushButton(tr("用参考点自动配准"))
        self.guided_identify_button.clicked.connect(self.identify_photo)
        self.guided_identify_button.setToolTip(tr("确认一两个已知点后，自动搜索附近地形；周围图像仍需通过验证。"))
        self.guided_identify_button.setProperty("primary", True)
        points_box.addWidget(self.guided_identify_button)
        points_box.addWidget(self.solve_button)
        self.registration_status = QLabel("")
        self.registration_status.setWordWrap(True)
        self.registration_status.setObjectName("statusStrong")
        points_box.addWidget(self.registration_status)
        points_box.addWidget(self.ui_note(tr("双击重选 · 取消勾选停用")))
        toggle, block, advanced = self.ui_collapsible(tr("高级 · 镜像与月面几何"))
        points_box.addWidget(toggle)
        points_box.addWidget(block)
        mirror_form = self.ui_form()
        self.mirror = self.ui_combo()
        self.mirror.addItems([tr("自动判断镜像（至少三点）"), tr("不镜像"), tr("镜像")])
        mirror_form.addRow(tr("镜像判定"), self.mirror)
        advanced.addLayout(mirror_form)
        self.geometry_button = QPushButton(tr("重新计算月面几何"))
        self.geometry_button.clicked.connect(self.calculate_geometry)
        advanced.addWidget(self.geometry_button)
        self.geometry_status = self.ui_note(tr("未计算"), "statusLabel")
        self.geometry_button.setToolTip(tr("校准时会自动计算，通常无需单独操作。"))
        advanced.addWidget(self.geometry_status)
        self.feature_list.currentItemChanged.connect(self.manual_selection_changed)
        self.mirror.currentIndexChanged.connect(self.update_manual_guide)

        # 疑似坑（检测与确认）
        self.build_crater_controls(craters)
        crater_box = craters.layout()
        crater_box.takeAt(crater_box.count()-1)  # Replace the trailing stretch.
        crater_box.insertWidget(0, self.ui_subheading(tr("辅助找坑")))
        # Point sources first (detected craters, manual picks), then the
        # reference list that solves the calibration from them.
        for widget in (self.ui_manual_pick_toggle, self.ui_manual_pick_block,
                       self.ui_reference_toggle, self.ui_reference_block):
            crater_box.addWidget(widget)
        crater_box.addStretch()
        for toggle in (self.ui_reference_toggle, self.ui_manual_pick_toggle):
            toggle.toggled.connect(self.ui_update_registration_height)
            toggle.toggled.connect(self.review_page_changed)
        self.registration_tabs.currentChanged.connect(self.registration_page_changed)
        self.registration_tabs.currentChanged.connect(self.ui_update_registration_height)
        self.workspace_tabs.currentChanged.connect(self.review_page_changed)

        # -------------------------------------------------- 校准 · DEM 模拟页签
        terrain_box = QVBoxLayout(terrain)
        terrain_box.setContentsMargins(0, 6, 0, 0)
        terrain_box.setSpacing(8)
        self.dem_status = QLabel(Path(self.dem_path).name if self.dem_path else tr("尚未选择高程数据"))
        self.dem_status.setWordWrap(True)
        self.dem_status.setObjectName("statusLabel")
        terrain_box.addWidget(self.dem_status)
        self.dem_import = QPushButton(tr("导入本地 LOLA DEM（LBL / IMG）"))
        self.dem_import.clicked.connect(self.import_dem)
        terrain_box.addWidget(self.dem_import)
        self.dem_download = QPushButton(tr("下载基础 LOLA DEM · 约 33 MB"))
        self.dem_download.clicked.connect(self.download_dem)
        terrain_box.addWidget(self.dem_download)
        self.terrain_search = QLineEdit()
        self.terrain_search.setPlaceholderText(tr("搜索模拟区域：Aristarchus / 阿里斯塔克斯"))
        self.terrain_search.textChanged.connect(self.search_terrain_features)
        self.terrain_search.returnPressed.connect(self.ui_select_first_terrain_match)
        terrain_box.addWidget(self.terrain_search)
        self.terrain_center = self.ui_combo()
        self.terrain_center.setMinimumContentsLength(12)
        self.terrain_center.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        terrain_box.addWidget(self.terrain_center)
        terrain_form = self.ui_form()
        self.terrain_width = QDoubleSpinBox()
        self.terrain_width.setRange(10, 2000)
        self.terrain_width.setValue(300)
        self.terrain_width.setSuffix(" km")
        terrain_form.addRow(tr("视野宽度"), self.terrain_width)
        terrain_box.addLayout(terrain_form)
        self.terrain_advanced_toggle, self.terrain_advanced_block, advanced_box = \
            self.ui_collapsible(tr("渲染参数 · 图像尺寸 / 光照 / 投影"))
        terrain_box.addWidget(self.terrain_advanced_toggle)
        terrain_box.addWidget(self.terrain_advanced_block)
        advanced_form = self.ui_form()
        self.terrain_size = self.ui_combo()
        self.terrain_size.addItems(["512", "768", "1024", "1536"])
        self.terrain_size.setCurrentText("768")
        advanced_form.addRow(tr("图像边长"), self.terrain_size)
        self.terrain_model = self.ui_combo()
        self.terrain_model.addItems(["Lommel-Seeliger", "Lambert"])
        advanced_form.addRow(tr("光照模型"), self.terrain_model)
        self.terrain_gamma = QDoubleSpinBox()
        self.terrain_gamma.setRange(.3, 4)
        self.terrain_gamma.setSingleStep(.1)
        self.terrain_gamma.setValue(1.6)
        advanced_form.addRow(tr("提亮 Gamma"), self.terrain_gamma)
        advanced_box.addLayout(advanced_form)
        self.terrain_shadows = QCheckBox(tr("计算地形投影（耗时稍长）"))
        self.terrain_shadows.setChecked(True)
        advanced_box.addWidget(self.terrain_shadows)
        self.terrain_button = QPushButton(tr("生成模拟图"))
        self.terrain_button.setProperty("primary", True)
        self.terrain_button.clicked.connect(self.generate_terrain)
        terrain_box.addWidget(self.terrain_button)
        terrain_box.addWidget(self.ui_note(tr("基础采样约 1.9 km，近月缘区域不适用。")))
        self.terrain_button.setToolTip(tr("球面投影与坡度光照参考。增加输出尺寸不会增加地形细节；高倍照片需更高分辨率 DEM。"))
        terrain_box.addStretch()
        self.terrain_search.setText("Aristarchus")
        for control in (self.terrain_width, self.terrain_gamma):
            control.valueChanged.connect(self.terrain_settings_changed)
        for control in (self.terrain_center, self.terrain_size, self.terrain_model):
            control.currentIndexChanged.connect(self.terrain_settings_changed)
        self.terrain_shadows.toggled.connect(self.terrain_settings_changed)

        # -------------------------------------------------- 标注
        self.generate_labels_button = QPushButton(tr("重新生成标注"))
        self.generate_labels_button.setProperty("primary", True)
        self.generate_labels_button.setToolTip(tr("应用本页的标注与地图设置，保留手工修改的名称和位置。"))
        self.generate_labels_button.clicked.connect(self.apply_label_settings)
        self.feature_pick_button = QPushButton(tr("地形介绍"))
        self.feature_pick_button.setObjectName("featurePickButton")
        self.feature_pick_button.setCheckable(True)
        self.feature_pick_button.setToolTip(tr("点击后，在照片上点一个地名标注。"))
        self.feature_pick_button.toggled.connect(self.toggle_feature_pick)
        action_row = QHBoxLayout()
        action_row.addWidget(self.generate_labels_button, 1)
        action_row.addWidget(self.feature_pick_button)
        annotation_actions.addLayout(action_row)
        self.follow_feature_paths = QCheckBox(tr("沿地形排列名称"))
        self.follow_feature_paths.setChecked(self.project.follow_feature_paths)
        self.follow_feature_paths.setToolTip(tr("月溪、山脉等沿地形走向排字，普通与艺术样式共用。路径过短、弯折过急或资料不足时保留普通标注；字号最多缩小 35%。修改后点击重新生成标注。"))
        self.follow_feature_paths.toggled.connect(self.style_changed)
        # Keep one application action for both annotations and optional maps.
        self.apply_map_styles_button = self.generate_labels_button
        self.settings_status = QLabel("")
        self.settings_status.setWordWrap(True)
        self.settings_status.setObjectName("statusLabel")
        self.settings_status.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        self.settings_status.hide()
        pinned_row = QHBoxLayout()
        pinned_row.setContentsMargins(0, 0, 0, 0)
        pinned_row.addWidget(self.follow_feature_paths)
        pinned_row.addWidget(self.settings_status, 1)
        annotation_actions.addLayout(pinned_row)
        # Everyday choices stay above the optional folds. Folds start closed;
        # font metrics and window height determine when the page needs scrolling.
        common_group = QWidget()
        self.overview_group = common_group
        common_form = self.ui_form(common_group)
        common_form.setContentsMargins(0, 4, 0, 4)
        labels_layout.addWidget(common_group)

        def fold(title):
            toggle, block, box = self.ui_collapsible(title)
            labels_layout.addWidget(self.ui_section_header(toggle))
            labels_layout.addWidget(block)
            return toggle, block, box

        self.ui_filter_toggle, self.ui_filter_block, filter_box = fold(tr("筛选 · 类别、直径、着陆点"))
        self.ui_text_style_toggle, self.ui_text_style_block, text_box = fold(tr("文字样式 · 字体、颜色、透明度"))
        self.ui_layout_toggle, self.ui_layout_block, option_box = fold(tr("排版 · 避让、坑缘圈"))
        self.map_styles_toggle, self.map_styles_block, map_styles_box = fold(tr("地图图层 · 高程、等高线、经纬网"))
        self.ui_label_list_toggle, self.ui_label_list_block, apply_box = fold(tr("标签列表 · 隐藏、改名、重排"))

        self.overview_toggle = QCheckBox(tr("照片区域示意图"))
        self.overview_toggle.setToolTip(tr("按工程的月相、天平动和月轴方向显示整月，边框表示取景范围；按住 Cmd / Ctrl 拖动，位置随工程保存。"))
        self.art_style = self.ui_combo()
        self.art_style.addItem(tr("原始标注"), "standard")
        for key, preset in ART_PRESETS.items():
            self.art_style.addItem(tr(preset.title), key)
        self.art_style.setToolTip(tr("艺术样式会同时打开高程着色和等高线，细节在“地图图层”中调整。"))

        # ---- 地图图层
        form = self.ui_form()
        map_styles_box.addLayout(form)
        self.elevation_toggle = QCheckBox(tr("叠加高程着色"))
        form.addRow(self.elevation_toggle)
        self.elevation_palette = self.ui_combo()
        self.elevation_palette.addItem(tr("地形色"), "terrain")
        self.elevation_palette.addItem(tr("靛蓝与古金"), "antique")
        self.elevation_palette.addItem(tr("旷野橄榄棕"), "wilderness")
        self.elevation_palette.addItem(tr("普鲁士蓝"), "cyanotype")
        self.elevation_palette.addItem(tr("铜橙与青绿"), "copperplate")
        self.elevation_palette.addItem(tr("墨灰与暖白"), "inkwash")
        self.elevation_palette.addItem(tr("草绿与沙土"), "redalert")
        self.elevation_palette.addItem(tr("蓝青与赭石"), "relief_atlas")
        form.addRow(tr("高程配色"), self.elevation_palette)
        self.elevation_opacity, self.elevation_opacity_value, opacity_row = self.ui_percent_slider(round(self.project.elevation_opacity*100), tr("高程不透明度"))
        form.addRow(tr("高程不透明度"), opacity_row)
        self.contour_toggle = QCheckBox(tr("叠加等高线"))
        form.addRow(self.contour_toggle)
        self.contour_interval = self.ui_combo()
        self.contour_interval.addItem(tr("自动"), "auto")
        for interval in CONTOUR_INTERVALS:
            self.contour_interval.addItem(f"{interval:g} km", interval)
        self.contour_interval.setCurrentIndex(self.contour_interval.findData(self.project.contour_interval))
        self.contour_interval.setToolTip(tr("按真实月面高程生成，每五条加粗；细节受 DEM 分辨率限制。"))
        form.addRow(tr("等高距"), self.contour_interval)
        self.contour_opacity, self.contour_opacity_value, opacity_row = self.ui_percent_slider(round(self.project.contour_opacity*100), tr("等高线不透明度"))
        form.addRow(tr("等高线不透明度"), opacity_row)
        dem_row = QHBoxLayout()
        download = QPushButton(tr("下载基础高程"))
        download.clicked.connect(self.download_dem)
        download.setToolTip(tr("复用已缓存的 LOLA 数据；首次下载约 33 MB。"))
        load_dem = QPushButton(tr("导入高程"))
        load_dem.clicked.connect(lambda: self.import_dem())
        dem_row.addWidget(download)
        dem_row.addWidget(load_dem)
        form.addRow(dem_row)
        self.map_layer_status = self.ui_note("")
        self.map_layer_status.hide()
        form.addRow(self.map_layer_status)
        self.grid_spacing = self.ui_combo()
        self.grid_spacing.addItem(tr("关闭"), 0)
        for degrees in (10, 15, 30):
            self.grid_spacing.addItem(f"{degrees}°", degrees)
        form.addRow(tr("月面经纬网"), self.grid_spacing)
        self.grid_opacity, self.grid_opacity_value, opacity_row = self.ui_percent_slider(round(self.project.grid_opacity*100), tr("网格不透明度"))
        form.addRow(tr("网格不透明度"), opacity_row)
        self.terminator_toggle = QCheckBox(tr("叠加晨昏线"))
        form.addRow(self.terminator_toggle)
        self.terminator_source = self.ui_combo()
        self.terminator_source.addItem(tr("照片估计"), "photo")
        self.terminator_source.addItem(tr("工程时间（理论）"), "ephemeris")
        form.addRow(tr("晨昏线依据"), self.terminator_source)
        self.terminator_opacity, self.terminator_opacity_value, opacity_row = self.ui_percent_slider(round(self.project.terminator_opacity*100), tr("晨昏线不透明度"))
        form.addRow(tr("晨昏线不透明度"), opacity_row)
        self.terminator_status = self.ui_note("")
        self.terminator_status.hide()
        form.addRow(self.terminator_status)

        # ---- 筛选
        form = self.ui_form()
        filter_box.addLayout(form)
        kind_labels = feature_type_labels()
        self.kind = FeatureTypeSelector([(kind, kind_labels.get(kind.split(",")[0], kind))
                                         for kind in sorted(set(f["kind"] for f in self.catalog))])
        self.kind.selectionChanged.connect(self.style_changed)
        form.addRow(self.kind)
        self.diameter = QDoubleSpinBox()
        self.diameter.setRange(0, 3000)
        self.diameter.setSuffix(" km")
        self.diameter.setValue(40)
        self.diameter.valueChanged.connect(self.style_changed)
        form.addRow(tr("最小直径"), self.diameter)
        landing_row = QHBoxLayout()
        self.landing_sites_toggle = QCheckBox(tr("着陆点（阿波罗 / 嫦娥）"))
        self.landing_sites_toggle.setToolTip(tr("按公开坐标标注，使用小档字号。勾选后点击重新生成标注。"))
        self.landing_sites_toggle.toggled.connect(self.style_changed)
        self.landing_color_button = QPushButton(tr("颜色"))
        self.landing_color_button.setEnabled(False)
        self.landing_color_button.clicked.connect(self.choose_landing_color)
        self.landing_sites_toggle.toggled.connect(self.update_map_controls)
        landing_row.addWidget(self.landing_sites_toggle)
        landing_row.addStretch()
        landing_row.addWidget(self.landing_color_button)
        form.addRow(landing_row)

        # ---- 常用：最多显示与共用受光阈值（地名筛选和地图覆盖共用，不放进地图图层）
        self.maximum = QSpinBox()
        self.maximum.setRange(1, 1000)
        self.maximum.setValue(self.project.max_labels)
        self.maximum.valueChanged.connect(self.style_changed)
        self.lit = QCheckBox(tr("仅标注受光地形"))
        self.lit.setToolTip(tr("检查照片上的坑体与坑缘明暗，保留亮坑缘、暗坑底；避免日期计算误删可见地形。"))
        self.lit.setChecked(True)
        self.lit.toggled.connect(self.apply_label_light_controls)
        self.map_light_toggle = QCheckBox(tr("地图仅覆盖受光区域"))
        self.map_light_toggle.setChecked(self.project.map_light_mask)
        self.pending_map_light_threshold = self.project.map_light_threshold
        value = 1 if self.pending_map_light_threshold == "auto" else self.pending_map_light_threshold
        self.map_light_threshold, self.map_light_readout, threshold_row = self.ui_numeric_slider(value, tr("受光阈值"), 255)
        for control in (self.map_light_threshold, self.map_light_readout):
            control.setToolTip(tr("地名与地图共用照片亮度阈值；调高减少受光范围，调低扩大。拖动只切换显隐，保留标签位置。"))
        self.map_light_auto = QPushButton(tr("自动"))
        self.map_light_auto.setCheckable(True)
        self.map_light_auto.setChecked(self.project.map_light_threshold == "auto")
        self.map_light_auto.setFixedWidth(52)
        self.map_light_auto.setToolTip(tr("重新使用照片自动估计的受光阈值。"))
        threshold_row.addWidget(self.map_light_auto)

        # ---- 常用：名称语言与字号；文字样式
        self.language = self.ui_combo()
        language_labels = {
            "双语": tr("双语（简体）"),
            "双语（繁体）": tr("双语（繁体）"),
            "中文": tr("简体中文"),
            "繁体中文": tr("繁体中文"),
            "英文": tr("英语"),
        }
        for choice in LANGUAGE_CHOICES:
            self.language.addItem(language_labels[choice], choice)
        self.language.setCurrentIndex(max(0, self.language.findData(self.project.language)))
        self.language.currentTextChanged.connect(self.style_changed)
        self.font_size = QDoubleSpinBox()
        self.font_size.setRange(.05, 8.)
        self.font_size.setDecimals(2)
        self.font_size.setSingleStep(.1)
        self.font_size.setSuffix(" %")
        self.font_size.setValue(self.project.font_percent)
        self.font_size.setToolTip(tr("最大字号按照片短边计算；递减为 0 时所有目标使用此字号。调整后点击重新生成标注。"))
        self.font_size.valueChanged.connect(self.style_changed)
        form = self.ui_form()
        text_box.addLayout(form)
        self.font_family = self.ui_combo(12)
        self.font_family.addItem(tr("默认字体"), "")
        self._missing_font_index = None
        for family in sorted(QFontDatabase.families(), key=str.casefold):
            if not QFontDatabase.isPrivateFamily(family):
                self.font_family.addItem(family, family)
        self.font_family.setToolTip(tr("选择本机字体。缺少的字符用默认字体显示；选好后点击重新生成标注。"))
        self.font_family.currentIndexChanged.connect(self.style_changed)
        form.addRow(tr("字体"), self.font_family)
        self.ui_font_step = QDoubleSpinBox()
        self.ui_font_step.setRange(0., 8.)
        self.ui_font_step.setDecimals(2)
        self.ui_font_step.setSingleStep(.05)
        self.ui_font_step.setSuffix(" %")
        self.ui_font_step.setValue(self.project.font_step_percent)
        self.ui_font_step.setToolTip(tr("每档减少的短边比例（百分点）：1.80% 减 0.30% 得到 1.50%、1.20%。\n"
                                    "按投影视直径分档：≥短边 2% 为大，0.8%–2% 为中，<0.8% 为小。\n"
                                    "设为 0 则统一字号；最低 6 原图像素。调整后点击重新生成标注。"))
        self.ui_font_step.valueChanged.connect(self.style_changed)
        form.addRow(tr("字号递减"), self.ui_font_step)
        self.font_pixels_hint = QLabel("")
        self.font_pixels_hint.setObjectName("statusLabel")
        self.font_pixels_hint.setWordWrap(True)
        form.addRow(self.font_pixels_hint)
        self.font_weight = self.ui_combo()
        self.font_weight.addItem(tr("粗体"), "bold")
        self.font_weight.addItem(tr("常规"), "normal")
        self.font_weight.setToolTip(tr("标注文字的粗细。粗体在手机屏幕和深色描边下更清晰；调整后点击重新生成标注。"))
        self.font_weight.currentIndexChanged.connect(self.style_changed)
        form.addRow(tr("字重"), self.font_weight)
        self.color_button = QPushButton(tr("选择文字与引线颜色"))
        self.color_button.clicked.connect(self.choose_color)
        form.addRow(self.color_button)
        self.label_opacity, self.label_opacity_value, opacity_row = self.ui_percent_slider(
            round(self.project.label_opacity*100), tr('文字不透明度'))
        for control in (self.label_opacity, self.label_opacity_value):
            control.setToolTip(tr('普通与艺术标注共用；文字和描边实时调整，引线、坑缘和地图保持不变。'))
        self.label_opacity.valueChanged.connect(self.label_opacity_changed)
        form.addRow(tr('文字不透明度'), opacity_row)

        common_form.addRow(tr("艺术样式"), self.art_style)
        common_form.addRow(tr("名称语言"), self.language)
        common_form.addRow(tr("字号（短边比例）"), self.font_size)
        common_form.addRow(tr("最多显示"), self.maximum)
        common_form.addRow(tr("受光阈值"), threshold_row)
        common_form.addRow(self.lit)
        common_form.addRow(self.map_light_toggle)
        common_form.addRow(self.overview_toggle)

        self.art_style.currentIndexChanged.connect(self.select_art_style)
        self.overview_toggle.toggled.connect(self.toggle_photo_overview)
        for control in (self.grid_spacing, self.elevation_palette, self.contour_interval, self.terminator_source):
            control.currentIndexChanged.connect(self.update_map_controls)
            control.currentIndexChanged.connect(self.style_changed)
        self.grid_opacity.valueChanged.connect(lambda value: self.map_opacity_changed("grid_opacity", value))
        self.elevation_opacity.valueChanged.connect(lambda value: self.map_opacity_changed("elevation_opacity", value))
        self.contour_opacity.valueChanged.connect(lambda value: self.map_opacity_changed("contour_opacity", value))
        self.terminator_opacity.valueChanged.connect(lambda value: self.map_opacity_changed("terminator_opacity", value))
        self.map_light_threshold.valueChanged.connect(self.map_light_threshold_changed)
        self.map_light_auto.clicked.connect(self.reset_map_light_threshold)
        self.map_light_toggle.toggled.connect(self.update_map_controls)
        self.map_light_toggle.toggled.connect(self.apply_map_light_controls)
        self.lit.toggled.connect(self.update_map_controls)
        for control in (self.elevation_toggle, self.contour_toggle, self.terminator_toggle):
            control.toggled.connect(self.update_map_controls)
            control.toggled.connect(self.style_changed)

        # ---- 排版
        self.optimize_layout = QCheckBox(tr("自动避让"))
        self.optimize_layout.setToolTip(tr("重要地形先排，普通标注让位；避让标签、中心和引线。保留手动拖动的位置。"))
        self.optimize_layout.setChecked(True)
        self.optimize_layout.toggled.connect(self.style_changed)
        option_box.addWidget(self.optimize_layout)
        self.crater_outlines = QCheckBox(tr("大坑显示坑缘圈"))
        self.crater_outlines.setChecked(True)
        self.crater_outlines.toggled.connect(self.style_changed)
        self.crater_outlines.toggled.connect(self.update_map_controls)
        self.crater_outlines.setToolTip(tr("直径至少 35 km 且在照片中足够大的环形山显示轮廓，小坑保留短引线。"))
        option_box.addWidget(self.crater_outlines)
        outline_form = QFormLayout()
        self.crater_outline_shape = self.ui_combo()
        self.crater_outline_shape.addItem(tr("椭圆"), "ellipse")
        self.crater_outline_shape.addItem(tr("坑缘轮廓（手绘风）"), "terrain")
        self.crater_outline_shape.setToolTip(tr("椭圆：将坑缘拟合为平滑椭圆。手绘风：按高程数据提取不规则坑缘，首次后台生成并缓存；数据不足时提示使用参考圈。"))
        self.crater_outline_shape.currentIndexChanged.connect(self.style_changed)
        outline_form.addRow(tr("轮廓形状"), self.crater_outline_shape)
        self.outline_status = self.ui_note("")
        self.outline_status.hide()
        outline_form.addRow(self.outline_status)
        option_box.addLayout(outline_form)

        # ---- 标签列表
        self.layout_status = QLabel("")
        self.layout_status.setWordWrap(True)
        self.layout_status.setObjectName("statusLabel")
        apply_box.addWidget(self.layout_status)
        reflow = QPushButton(tr("重新自动排布标签"))
        reflow.setToolTip(tr("重排当前标注的位置，保留改名和隐藏状态；其他待修改设置不生效。"))
        reflow.clicked.connect(self.reflow_labels)
        self.names = QListWidget()
        self.names.itemChanged.connect(self.label_visibility_changed)
        self.names.itemDoubleClicked.connect(self.edit_listed_annotation)
        self.names.setMinimumHeight(170)
        apply_box.addWidget(self.names, 1)
        self.feature_details_button = QPushButton(tr("查看地形介绍"))
        self.feature_details_button.setEnabled(False)
        self.feature_details_button.clicked.connect(self.show_selected_feature_details)
        self.names.itemSelectionChanged.connect(
            lambda: self.feature_details_button.setEnabled(bool(self.names.selectedItems())))
        apply_box.addWidget(self.feature_details_button)
        restore = QPushButton(tr("重置手工编辑"))
        restore.setToolTip(tr("恢复地名、默认位置和可见性，清除手工编辑。"))
        restore.clicked.connect(self.reset_labels)
        apply_box.addWidget(reflow)
        apply_box.addWidget(restore)
        self.catalog_button = QPushButton(trf("更新 USGS 地名（现有 {count:,} 项）", count=len(self.catalog)))
        self.catalog_button.clicked.connect(self.update_catalog)
        apply_box.addWidget(self.catalog_button)
        self.language.setToolTip(tr("中文译名未收录时显示官方原名。繁体选项由简体译名经 OpenCC 转换。"))
        labels_layout.addStretch()
        self._annotation_ui_ready = True
        self.update_map_controls()

        # -------------------------------------------------- 疑似坑确认操作条
        # Only the current candidate/name pair and confirmation stay pinned.
        # Detection, candidates and name search share the page's scroll area.
        self.crater_action_panel = QWidget()
        self.crater_action_panel.setObjectName("confirmPanel")
        self.ui_crater_scroll_timer = QTimer(self)
        self.ui_crater_scroll_timer.setSingleShot(True)
        self.ui_crater_scroll_timer.timeout.connect(self.ui_reveal_crater_controls)
        # The section follows the business layer's explicit review/pick state.
        for review_widget in (self.cancel_pick_button, self.crater_action_panel):
            review_widget.installEventFilter(self)
        self.manual_section_toggle.toggled.connect(self.ui_reconcile_confirm_bar)
        self.manual_section_toggle.toggled.connect(self.review_page_changed)
        action_box = QVBoxLayout(self.crater_action_panel)
        action_box.setContentsMargins(10, 8, 10, 8)
        action_box.setSpacing(5)
        self.ui_crater_selection = QLabel()
        self.ui_crater_selection.setObjectName("reviewSelection")
        self.ui_crater_name = QLabel()
        self.ui_crater_name.setObjectName("statusStrong")
        self.ui_crater_name.setMinimumWidth(0)
        self.ui_crater_name.setSizePolicy(QSizePolicy.Policy.Ignored, QSizePolicy.Policy.Preferred)
        action_box.addWidget(self.ui_crater_selection)
        action_box.addWidget(self.ui_crater_name)
        self.crater_anchor_button.setProperty("primary", True)
        action_box.addWidget(self.crater_anchor_button)
        calibration_footer.addWidget(self.crater_action_panel)
        self.crater_action_panel.hide()

        # -------------------------------------------------- 画布在左、检查器在右
        splitter = QSplitter(Qt.Orientation.Horizontal)
        splitter.setChildrenCollapsible(False)
        canvas_panel = QWidget()
        canvas_box = QVBoxLayout(canvas_panel)
        canvas_box.setContentsMargins(0, 0, 0, 0)
        canvas_box.setSpacing(0)
        header = QWidget()
        header.setObjectName("canvasHeader")
        header_box = QHBoxLayout(header)
        header_box.setContentsMargins(16, 9, 16, 9)
        header_box.setSpacing(12)
        self.canvas_title = QLabel(tr("月面照片"))
        self.canvas_title.setObjectName("canvasTitle")
        self.canvas_details = QLabel(trf("滚轮缩放 · {hint} · 双击编辑文字", hint=label_drag_hint()))
        self.canvas.setToolTip(trf("滚轮缩放 · 拖动平移\n{hint} · 双击编辑文字", hint=label_drag_hint()))
        self.canvas_details.setObjectName("canvasDetails")
        header_box.addWidget(self.canvas_title)
        header_box.addStretch()
        header_box.addWidget(self.canvas_details)
        canvas_box.addWidget(header)
        canvas_box.addWidget(self.canvas, 1)
        splitter.addWidget(canvas_panel)
        splitter.addWidget(self.sidebar)
        splitter.setStretchFactor(0, 1)
        splitter.setSizes([1050, 390])
        self.setCentralWidget(splitter)
        self.search_features("")
        self.ui_refresh_crater_review()
        self.update_mask_controls()

    def build_crater_controls(self, page):
        box = QVBoxLayout(page)
        self.crater_controls_layout = box
        box.setContentsMargins(0, 6, 0, 0)
        box.setSpacing(8)
        self.crater_settings_toggle, self.crater_settings_block, config_box = \
            self.ui_collapsible(tr("检测设置 · 半径 8–180 px"))
        box.addWidget(self.crater_settings_toggle)
        box.addWidget(self.crater_settings_block)
        form = QGridLayout()
        form.setContentsMargins(0, 0, 0, 0)
        form.setHorizontalSpacing(10)
        form.setVerticalSpacing(6)
        form.setColumnStretch(0, 1)
        form.setColumnStretch(1, 1)
        self.crater_min, self.crater_max = QSpinBox(), QSpinBox()
        for control in (self.crater_min, self.crater_max):
            control.setRange(3, 4000)
            control.setSuffix(" px")
        self.crater_min.setValue(8)
        self.crater_max.setValue(180)
        form.addWidget(QLabel(tr("最小半径")), 0, 0)
        form.addWidget(QLabel(tr("最大半径")), 0, 1)
        form.addWidget(self.crater_min, 1, 0)
        form.addWidget(self.crater_max, 1, 1)
        self.crater_sensitivity = QSpinBox()
        self.crater_sensitivity.setRange(0, 100)
        self.crater_sensitivity.setValue(50)
        self.crater_sensitivity.setToolTip(tr("调高会保留更多候选，也会增加误检。"))
        form.addWidget(QLabel(tr("灵敏度")), 2, 0)
        form.addWidget(self.crater_sensitivity, 3, 0)
        self.crater_limit = QSpinBox()
        self.crater_limit.setRange(1, 500)
        self.crater_limit.setValue(80)
        form.addWidget(QLabel(tr("候选上限")), 2, 1)
        form.addWidget(self.crater_limit, 3, 1)
        config_box.addLayout(form)
        self.crater_viewport = QCheckBox(tr("只检测当前视野"))
        self.crater_viewport.setToolTip(tr("先放大到感兴趣的区域，减少大片阴影、边框和水印的干扰。"))
        config_box.addWidget(self.crater_viewport)
        self.crater_button = QPushButton(tr("检测疑似坑中心"))
        self.crater_button.setProperty("primary", True)
        self.crater_button.clicked.connect(self.detect_photo_craters)
        box.addWidget(self.crater_button)
        self.crater_status = QLabel(tr("未检测"))
        self.crater_status.setWordWrap(True)
        self.crater_status.setObjectName("statusLabel")
        box.addWidget(self.crater_status)
        # Candidate and name steps only appear once detection has results.
        self.ui_crater_review_block = QWidget()
        review_box = QVBoxLayout(self.ui_crater_review_block)
        review_box.setContentsMargins(0, 0, 0, 0)
        review_box.setSpacing(8)
        box.addWidget(self.ui_crater_review_block)
        outer_box, box = box, review_box
        candidate_heading = QHBoxLayout()
        candidate_heading.addWidget(QLabel(tr("1  选择候选坑")))
        candidate_heading.addStretch()
        self.ui_crater_tools_toggle, self.ui_crater_tools_block, tools_box = self.ui_collapsible(tr("更多操作"))
        candidate_heading.addWidget(self.ui_crater_tools_toggle)
        box.addLayout(candidate_heading)
        self.crater_list = QListWidget()
        self.crater_list.currentRowChanged.connect(self.select_crater_candidate)
        self.crater_list.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.crater_list.setToolTip(tr("选列表中的编号，或点击照片中的候选坑。当前编号始终显示在底部确认条。"))
        box.addWidget(self.crater_list)
        self.crater_overlay_toggle = QCheckBox(tr("显示全部候选轮廓"))
        self.crater_overlay_toggle.toggled.connect(self.show_crater_overlays)
        row = QHBoxLayout()
        self.crater_review_actions = row
        self.crater_remove = QPushButton(tr("移除候选"))
        self.crater_remove.clicked.connect(self.remove_crater_candidate)
        self.crater_repick = QPushButton(tr("重选中心"))
        self.crater_repick.clicked.connect(self.repick_crater_candidate)
        self.crater_export = QPushButton(tr("导出 CSV"))
        self.crater_export.clicked.connect(self.export_crater_candidates)
        row.addWidget(self.crater_repick)
        row.addWidget(self.crater_remove)
        row.addWidget(self.crater_export)
        tools_box.addLayout(row)
        tools_box.addWidget(self.crater_overlay_toggle)
        box.addWidget(self.ui_crater_tools_block)
        box.addWidget(QLabel(tr("2  选择地名")))
        self.crater_search = QLineEdit()
        self.crater_search.setPlaceholderText(tr("搜索环形山：Hadley C / 哥白尼"))
        self.crater_search.textChanged.connect(self.search_crater_features)
        self.crater_search.returnPressed.connect(self.ui_select_first_crater_match)
        box.addWidget(self.crater_search)
        # Show search hits directly, including a single result. A combo box
        # silently preselects that result and opens a popup over confirmation.
        self.crater_feature = QListWidget()
        self.crater_feature.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.crater_feature.setToolTip(tr("点击地名后确认。这里只列环形山；月溪、山脉等在“手动补点”中选择。"))
        self.crater_feature.currentItemChanged.connect(self.update_crater_buttons)
        self.crater_feature.hide()
        box.addWidget(self.crater_feature)
        box = outer_box
        self.crater_anchor_button = QPushButton(tr("确认地名，加入参考点"))
        self.crater_anchor_button.clicked.connect(self.use_crater_candidate)
        box.addWidget(self.crater_anchor_button)
        self.crater_finish_button = QPushButton(tr("查看已确认的参考点并校准"))
        self.crater_finish_button.clicked.connect(self.show_manual_points)
        box.addWidget(self.crater_finish_button)
        self.crater_button.setToolTip(tr("只检测疑似坑中心，地名需人工确认。阴影、山脊可能误检；中心有偏差时可重选。半径以原图像素计算。"))
        box.addStretch()
        for control in (self.crater_min, self.crater_max, self.crater_sensitivity, self.crater_limit):
            control.valueChanged.connect(self.crater_settings_changed)
        self.crater_viewport.toggled.connect(self.crater_settings_changed)
        self.update_crater_buttons()
