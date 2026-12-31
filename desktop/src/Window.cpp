// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "Preferences.h"
#include "CaptureTime.h"
#include "CatalogUpdate.h"
#include <QtWidgets>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace moon {
// Classic Windows paints a light offset behind disabled text. Keep the
// indicator, focus and foreground, but omit that embossing on dark surfaces.
static void clearDisabledHighlight(QWidget *widget) {
    auto palette = widget->palette();
    palette.setColor(QPalette::Disabled,QPalette::Light,Qt::transparent);
    widget->setPalette(palette);
}

QCheckBox *panelCheckBox(const QString &text) {
    auto *box = new QCheckBox(text);
    // macOS subtracts native margins that our styled label actually occupies.
    box->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    clearDisabledHighlight(box);
    return box;
}

QWidget *row(std::initializer_list<QWidget *> items) {
    auto *container = new QWidget;
    auto *layout = new QHBoxLayout(container);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(7);
    for (auto item : items) {
        if (item) layout->addWidget(item);
        else layout->addStretch();
    }
    return container;
}

QLabel *note(const QString &text) {
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setObjectName("note");
    label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Minimum);
    return label;
}

void field(QVBoxLayout *layout,const QString &caption,QWidget *widget) {
    auto *label = new QLabel(caption);
    label->setBuddy(widget);
    widget->setAccessibleName(caption);
    const auto policy = widget->sizePolicy();
    widget->setSizePolicy(QSizePolicy::Expanding,policy.verticalPolicy());
    layout->addWidget(row({label,widget}));
}

static QIcon disclosureIcon() {
    QIcon icon;
    for (auto state : {QIcon::Off,QIcon::On}) {
        for (int scale : {1,2,3}) {
            QPixmap image(14*scale,14*scale);
            image.setDevicePixelRatio(scale);
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor("#a5b4c7"),1.45,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            p.translate(7,7);
            if (state==QIcon::On) p.rotate(90);
            p.drawPolyline(QPolygonF{{-1.8,-3.6},{1.8,0},{-1.8,3.6}});
            p.end();
            icon.addPixmap(image,QIcon::Normal,state);
        }
    }
    return icon;
}

QVBoxLayout *section(QVBoxLayout *layout,const QString &title,bool expanded, QToolButton **toggle) {
    static const auto chevrons=disclosureIcon();
    auto *header = new QToolButton;
    if (toggle) *toggle=header;
    header->setProperty("panelSection",true);
    header->setText(title);
    header->setIcon(chevrons);
    header->setIconSize({14,14});
    header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    header->setCheckable(true);
    header->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    auto *body = new QWidget;
    auto *box = new QVBoxLayout(body);
    box->setContentsMargins(1,3,1,6);
    box->setSpacing(8);
    QObject::connect(header,&QToolButton::toggled,body,&QWidget::setVisible);
    layout->addWidget(header);
    layout->addWidget(body);
    header->setChecked(expanded);
    body->setVisible(expanded);
    return box;
}

QWidget *page(QVBoxLayout *&content, QWidget *header) {
    auto *wrapper = new QWidget;
    wrapper->setObjectName("panelPage");
    auto *outer = new QVBoxLayout(wrapper);
    outer->setContentsMargins(0,0,0,0);
    if (header) outer->addWidget(header);
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *body = new QWidget;
    content = new QVBoxLayout(body);
    content->setAlignment(Qt::AlignTop);
    content->setContentsMargins(15,12,15,20);
    content->setSpacing(9);
    scroll->setWidget(body);
    outer->addWidget(scroll);
    return wrapper;
}

void Window::onSync(std::function<void()> reader) { readers.push_back(std::move(reader)); }

void Window::commitEditor() {
    // Buttons and shortcuts do not always transfer focus. Interpret the active
    // field before taking a snapshot or disabling the panels, as on Return.
    if (syncing || committingEditor || task) return;
    auto *stamp=project.image.isNull() ? simulationTime : photoTime;
    if (stamp && stamp->isAncestorOf(focusWidget())) {
        QScopedValueRollback<bool> lock(committingEditor,true);
        stamp->finish();
        return;
    }
    for (auto *widget=focusWidget(); widget && widget!=this; widget=widget->parentWidget()) {
        auto *editor=qobject_cast<QAbstractSpinBox *>(widget);
        if (!editor) continue;
        if (!editor->keyboardTracking()) {
            QScopedValueRollback<bool> lock(committingEditor,true);
            editor->interpretText();
        }
        return;
    }
}

bool Window::commitCaptureTime() {
    const bool simulation=project.image.isNull();
    auto *stamp=simulation ? simulationTime : photoTime;
    if (stamp->finish()) return true;
    tabs->setCurrentIndex(simulation ? 2 : 0);
    stamp->focusError();
    inform(ui("请完整填写有效的日期和 UTC 时间。","Enter a valid date and UTC time."));
    return false;
}

QPushButton *Window::button(const QString &text,std::function<void()> action,const QString &name) {
    auto *b = new QPushButton(text);
    b->setObjectName(name);
    b->setCursor(Qt::PointingHandCursor);
    connect(b,&QPushButton::clicked,this,[this,b,action=std::move(action)]{
        guard([&]{
            commitEditor();
            // An edited parameter can invalidate an existing reference.
            if (b->isEnabled()) action();
        });
    });
    return b;
}

QCheckBox *Window::toggle(const QString &text,std::function<bool()> read,std::function<void(bool)> write) {
    auto *b = panelCheckBox(text);
    onSync([=]{ b->setChecked(read()); });
    connect(b,&QCheckBox::toggled,this,[this,write](bool value){
        if (!syncing) guard([&]{
            commitEditor();
            write(value);
        });
    });
    return b;
}

QComboBox *Window::selector(const QList<QPair<QString,QVariant>> &options,
                           std::function<QVariant()> read,std::function<void(QVariant)> write) {
    auto *box = new QComboBox;
    for (const auto &option : options) box->addItem(option.first,option.second);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    onSync([=]{ box->setCurrentIndex(std::max(0,box->findData(read()))); });
    connect(box,&QComboBox::activated,this,[this,box,write](int i){
        if (!syncing) guard([&]{
            const auto selected=box->itemData(i);
            commitEditor();
            write(selected);
        });
    });
    return box;
}

Window::Window(QWidget *parent) : QMainWindow(parent) {
    // Some Windows installations and headless Qt builds have no Chinese UI font.
    // Keep the fallback local to widgets, separate from document and export fonts.
    static const auto fallback=[]{
        const QFontMetrics metrics(QApplication::font());
        if (metrics.inFont(u'显') && metrics.inFont(u'顯') && metrics.inFont(u'蒙'))
            return QStringList{};
        const int id=QFontDatabase::addApplicationFont(resource("MoonLabelerUI-Regular.ttf"));
        if (id<0) return QStringList{};
        return QFontDatabase::applicationFontFamilies(id);
    }();
    if (!fallback.isEmpty()) {
        auto interfaceFont=font();
        interfaceFont.setFamilies(interfaceFont.families()+fallback);
        setFont(interfaceFont);
    }
    language = preferences::language();
    setLanguage(language);
    loadCachedCatalog(catalog);
    const QSize available=screen()->availableGeometry().size()-QSize(16,44);
    setMinimumSize(QSize(925,590).boundedTo(available));
    resize(QSize(1440,930).boundedTo(available));
    connect(&watcher,&QFutureWatcher<Result>::finished,this,&Window::finished);
    setup();
}

Window::~Window() {
    if (task) {
        mn_task_cancel(task.get());
        watcher.waitForFinished();
    }
}

void Window::setup() {
    // A live language switch rebuilds only the controls. No process hand-off or disk round trip.
    const auto view = canvas ? std::optional(canvas->view()) : std::nullopt;
    readers.clear();
    documentActions.clear();
    setStyleSheet(R"(
        QMainWindow, QWidget#shell, QMenuBar, QMenu, QDialog { background:#171c23; color:#edf0f4; }
        QWidget { font-size:13px; color:#e2e7ed; }
        QFileDialog QAbstractItemView { background:#151b22; alternate-background-color:#1d242d;
            selection-background-color:#394c61; selection-color:white; }
        QFileDialog QHeaderView::section { background:#2a323d; padding:4px; border:none; }
        QMenu { border:1px solid #414b58; padding:3px; }
        QMenu::item { padding:6px 23px; }
        QMenu::item:enabled:selected, QMenuBar::item:enabled:selected { background:#424f60; color:white; }
        QMenu::item:disabled, QMenuBar::item:disabled { color:#8592a3; }
        QMenu::separator { height:1px; margin:3px 5px; background:#374251; }
        QWidget#topBar { background:#1c222a; border-bottom:1px solid #303945; }
        QWidget#toolbarDivider { background:#374251; }
        QWidget#bottomBar { background:#171c23; border-top:1px solid #303945; }
        QLabel#zoom { color:#9badc0; font-size:12px; }
        QLabel#note, QLabel#status { color:#aebaca; font-size:12px; }
        QLabel#count { color:#efc589; font-size:12px; font-weight:500; }
        QPushButton, QToolButton#terrainSizePresets, QComboBox, QAbstractSpinBox, QLineEdit {
            background:#2a323d; border:1px solid #414b58; border-radius:6px; padding:6px 9px;
            min-height:17px; selection-background-color:#4b607a; selection-color:white;
        }
        QAbstractSpinBox, QLineEdit, QComboBox {
            background:#151b22; padding:5px 7px; placeholder-text-color:#9badc0;
        }
        QComboBox::drop-down, QDateTimeEdit::drop-down {
            width:24px; border:none; background:transparent;
        }
        QComboBox QFrame { background:#151b22; border:none; }
        QComboBox::down-arrow, QDateTimeEdit::down-arrow {
            image:url(:/ui/down.xpm); width:12px; height:8px;
        }
        QSpinBox::up-button,QSpinBox::down-button,QDoubleSpinBox::up-button,QDoubleSpinBox::down-button {
            width:18px; border:none; background:transparent; margin-right:3px;
        }
        QSpinBox::up-arrow,QDoubleSpinBox::up-arrow { image:url(:/ui/up.xpm); width:9px; height:6px; }
        QSpinBox::down-arrow,QDoubleSpinBox::down-arrow { image:url(:/ui/down.xpm); width:9px; height:6px; }
        QPushButton:enabled:hover,QComboBox:enabled:hover { background:#374252; border-color:#58667a; }
        QPushButton:enabled:pressed,QPushButton:enabled:checked { background:#424e5d; border-color:#d1ad76; }
        QPushButton#primary,QPushButton#recognize,QPushButton#apply {
            background:#e9bc73; color:#211e19; border-color:#f3cc8a; font-weight:600; padding:8px 12px;
        }
        QPushButton#primary:enabled:hover,QPushButton#recognize:enabled:hover,QPushButton#apply:enabled:hover { background:#f4ce90; }
        QPushButton:disabled, QAbstractSpinBox:disabled, QLineEdit:disabled,QComboBox:disabled,
        QPushButton#primary:disabled,QPushButton#recognize:disabled,QPushButton#apply:disabled,
        QToolButton#terrainSizePresets:disabled {
            color:#818b98; background:#232a33; border-color:#313946;
        }
        QPushButton:focus,QLineEdit:focus,QAbstractSpinBox:focus,QComboBox:focus { border-color:#d4b27a; }
        QMessageBox QPushButton { min-width:54px; }
        QMessageBox QPushButton:default { background:#e9bc73; color:#211e19; border-color:#f3cc8a; font-weight:600; }
        QMessageBox QPushButton:default:hover { background:#f4ce90; }
        QMessageBox QPushButton:default:pressed { background:#d4a865; }
        QToolButton[panelSection="true"] { background:transparent; border:none; border-top:1px solid #333c48;
            border-radius:0; text-align:left; font-weight:600; padding:9px 0 4px 0; }
        QToolButton#terrainSizePresets { padding:5px 22px 5px 8px; }
        QToolButton#terrainSizePresets::menu-indicator {
            image:url(:/ui/down.xpm); subcontrol-origin:padding; subcontrol-position:right center;
            right:6px; width:10px; height:7px;
        }
        QToolButton[panelSection="true"]:enabled:hover,QToolButton#terrainSizePresets:enabled:hover {
            background:#374252; border-color:#58667a;
        }
        QTabWidget,QTabBar,QWidget#panelPage { background:#171c23; }
        QTabWidget::pane { border:none; border-left:1px solid #303945; background:#1d242d; }
        QTabBar::tab { background:#171c23; padding:12px 20px; border-bottom:2px solid #323a45; color:#aebaca; }
        QTabBar::tab:selected { color:#f0c583; border-bottom:2px solid #e9bc73; }
        QTabBar::tab:enabled:hover { color:#fff; }
        QTabBar::tab:disabled { color:#7d899a; border-color:#323a45; }
        QScrollArea, QScrollArea > QWidget > QWidget { background:#1d242d; }
        QCheckBox { spacing:7px; padding:3px 0; }
        QCheckBox:disabled { color:#8b97a6; }
        QCheckBox::indicator,QListView::indicator {
            width:13px; height:13px; border:1px solid #49596e; border-radius:4px; background:#151b22;
        }
        QCheckBox::indicator:hover,QListView::indicator:hover { border-color:#e9bc73; }
        QCheckBox::indicator:checked,QListView::indicator:checked {
            image:url(:/ui/check_dark.png); background:#39485b; border-color:#596d82;
        }
        QScrollBar { background:transparent; border:none; margin:0; }
        QScrollBar:vertical { width:14px; }
        QScrollBar:horizontal { height:14px; }
        QScrollBar::handle { background:#48576a; border:none; border-radius:3px; }
        QScrollBar::handle:vertical { min-height:32px; margin:2px 4px; }
        QScrollBar::handle:horizontal { min-width:32px; margin:4px 2px; }
        QScrollBar::handle:hover { background:#687b93; }
        QScrollBar::handle:pressed { background:#94a6bb; }
        QScrollBar::handle:disabled { background:#364250; }
        QScrollBar::add-line,QScrollBar::sub-line,QScrollBar::up-arrow,QScrollBar::down-arrow,
        QScrollBar::left-arrow,QScrollBar::right-arrow {
            height:0; width:0; border:none; background:transparent; image:none;
        }
        QScrollBar::add-page,QScrollBar::sub-page,QAbstractScrollArea::corner { background:transparent; }
        QListWidget,QComboBox QAbstractItemView,QAbstractItemView#featureSuggestions {
            background:#151b22; border:1px solid #35404f; border-radius:5px; outline:none; padding:3px;
            selection-background-color:#394c61; selection-color:white;
        }
        QListWidget::item,QComboBox QAbstractItemView::item,QAbstractItemView#featureSuggestions::item { padding:5px; }
        QListWidget::item:selected,QComboBox QAbstractItemView::item:selected,
        QAbstractItemView#featureSuggestions::item:selected { background:#394c61; color:white; }
        QListWidget::item:disabled { color:#8b97a6; }
        QSlider::groove:horizontal { height:4px; background:#434d58; border-radius:2px; }
        QSlider::sub-page:horizontal { background:#caa264; border-radius:2px; }
        QSlider::handle:horizontal { background:#efc589; width:13px; margin:-5px 0; border-radius:6px; }
        QSlider::sub-page:horizontal:disabled { background:#566271; }
        QSlider::handle:horizontal:disabled { background:#8492a3; }
        QSplitter::handle { background:#323b46; }
        QToolTip { background:#222b37; color:#ffffff; border:1px solid #455161; padding:4px; }
        QWidget#topBar QPushButton {
            background:transparent; color:#c4d0df; border:1px solid transparent;
            border-radius:5px; padding:2px 6px; min-height:20px; min-width:18px;
        }
        QWidget#topBar QPushButton:hover { background:#303b4a; color:#f1f5fb; }
        QWidget#topBar QPushButton:pressed { background:#3b485b; }
        QWidget#topBar QPushButton:focus { border-color:#7088a4; }
        QWidget#topBar QPushButton:disabled { color:#7d899a; }
        QWidget#topBar QPushButton#zoomIn, QWidget#topBar QPushButton#zoomOut {
            padding:0 6px; min-height:24px; font-size:16px;
        }
        QPushButton#cancelTask { min-height:16px; padding:2px 8px; }
    )");
    auto *shell = new QWidget;
    shell->setObjectName("shell");
    auto *layout = new QVBoxLayout(shell);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(0);
    canvas = new Canvas;
    canvas->setObjectName("canvas");
    canvas->installEventFilter(this);
    tabs = new QTabWidget;
    tabs->setObjectName("panels");
    tabs->setMinimumWidth(language=="en" ? 398 : 355);
    tabs->setMaximumWidth(570);
    topBar=toolbar(!view || view->labels, view && view->mask);
    layout->addWidget(topBar);

    auto *split = new QSplitter;
    split->setHandleWidth(1);
    split->setChildrenCollapsible(false);
    split->addWidget(canvas);
    tabs->setDocumentMode(true);
    tabs->tabBar()->setDrawBase(false);
    tabs->tabBar()->setExpanding(true);
    tabs->addTab(calibrationPanel(),ui("校准","Calibrate"));
    tabs->addTab(annotationPanel(),ui("标注","Annotate"));
    tabs->addTab(referencePanel(),ui("参考","Reference"));
    connect(tabs->findChild<QPushButton *>("mapDEM"),&QPushButton::clicked,
            tabs->findChild<QPushButton *>("importDEM"),&QPushButton::click);
    split->addWidget(tabs);
    split->setSizes({900,language=="en" ? 420 : 375});
    split->setStretchFactor(0,1);
    split->setStretchFactor(1,0);
    layout->addWidget(split,1);
    feedback = new QLabel;
    feedback->setObjectName("status");
    feedback->setTextFormat(Qt::PlainText);
    feedback->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    activity = new QProgressBar;
    activity->setRange(0,0);
    activity->setFixedWidth(85);
    activity->setFixedHeight(10);
    stop = button(ui("中止当前任务","Cancel task"),[this]{
        if (!task) return;
        mn_task_cancel(task.get());
        stop->setEnabled(false);
        inform(ui("正在中止当前任务…","Cancelling…"));
    });
    stop->setObjectName("cancelTask");
    zoom = new QLabel;
    zoom->setObjectName("zoom");
    zoom->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    zoom->setMinimumWidth(50);
    zoom->setAccessibleName(ui("缩放比例","Zoom level"));
    auto *bottom = row({feedback,activity,stop,zoom});
    bottom->setObjectName("bottomBar");
    bottom->setFixedHeight(32);
    bottom->layout()->setContentsMargins(14,3,14,3);
    static_cast<QHBoxLayout *>(bottom->layout())->setStretch(0,1);
    layout->addWidget(bottom);
    setCentralWidget(shell);
    updateDocumentUi();
    connections();
    // Process the replacement widget's first resize before restoring the photo centre.
    if (isVisible()) shell->show();
    canvas->setDocument(&project,&scene);
    if (view) canvas->restoreView(*view);
    else canvas->setShowMask(false);
    setCandidates(candidates,selectedCandidate);
    sync();
    inform(ui("照片在本机处理","Photos are processed locally"));
}

void Window::connections() {
    connect(canvas,&Canvas::fileDropped,this,&Window::openInteractive);
    for (auto *slider:tabs->widget(1)->findChildren<QSlider *>()) {
        connect(slider,&QSlider::sliderPressed,canvas,[view=canvas]{view->setAdjustingLayers(true);});
        connect(slider,&QSlider::sliderReleased,canvas,[view=canvas]{view->setAdjustingLayers(false);});
    }
    connect(canvas,&Canvas::zoomChanged,this,[this](double factor){ zoom->setText(QString::number(qRound(factor*100))+"%"); });
    connect(canvas,&Canvas::message,this,&Window::inform);
    connect(canvas,&Canvas::labelMoved,this,[this](QString id,QPointF p){
        change([&]{ project.edit(id,"position",pair(p)); },Update::Moved);
    });
    connect(canvas,&Canvas::decorationMoved,this,[this](QString key,QPointF p){
        change([&]{ project.setStyle(key,pair(p)); },Update::Light);
    });
    connect(canvas,&Canvas::renameRequested,this,&Window::rename);
    connect(canvas,&Canvas::detailsRequested,this,&Window::details);
    connect(canvas,&Canvas::hideRequested,this,[this](QString id){
        change([&]{ project.edit(id,"hidden",true); },Update::Layout);
    });
    connect(canvas,&Canvas::maskAdded,this,&Window::editMask);
    connect(canvas,&Canvas::candidateSelected,this,[this](int index){
        selectedCandidate = index;
        detections->setCurrentRow(index);
    });
    connect(canvas,&Canvas::picked,this,[this](QPointF pos){
        if (!pickedId.isEmpty()) guard([&]{ addPoint(pickedId,pos); });
        pickedId.clear();
        sync();
    });
    connect(canvas,&Canvas::cancelled,this,[this]{ pickedId.clear(); sync(); inform({}); });
    connect(tabs,&QTabWidget::currentChanged,this,[this](int index){
        pickedId.clear();
        canvas->setTool(Canvas::Tool::Pan);
        canvas->setShowAnchors(!index);
        canvas->setCandidates(index ? QList<MNCandidate>{} : candidates);
        if (!index) canvas->selectCandidate(selectedCandidate);
        sync();
    });
}

void Window::switchLanguage(const QString &code) {
    if (code==language || task) return;
    commitEditor();
    if (featureDialog) featureDialog->close();
    for (const auto name : {"editorHelp","editorCredits"})
        if (auto *dialog=findChild<QDialog *>(name,Qt::FindDirectChildrenOnly)) dialog->close();
    const int index=tabs->currentIndex();
    const bool maskVisible=canvas->view().mask;
    const auto query=filter->text(), name=search->text();
    const auto sizes=centralWidget()->findChild<QSplitter *>()->sizes();
    const int referenceTab=tabs->findChild<QTabWidget *>("referenceTabs")->currentIndex();
    // The controls are rebuilt in the same order for all three languages.
    // Keep the disclosure and scroll states independently for each page.
    QList<bool> expanded;
    QList<int> positions;
    for (int i=0;i<tabs->count();++i) {
        auto *page=tabs->widget(i);
        for (auto *button:page->findChildren<QToolButton *>())
            if (button->property("panelSection").toBool()) expanded.append(button->isChecked());
        for (auto *scroll:page->findChildren<QScrollArea *>()) positions.append(scroll->verticalScrollBar()->value());
    }
    language = code;
    QSettings().setValue("locale",code);
    setLanguage(code);
    pickedId.clear();
    setup();
    centralWidget()->findChild<QSplitter *>()->setSizes(sizes);
    tabs->setCurrentIndex(index);
    tabs->findChild<QTabWidget *>("referenceTabs")->setCurrentIndex(referenceTab);
    // A real tab change hides the overlay. Recreating the same tab should not.
    centralWidget()->findChild<QCheckBox *>("showMask")->setChecked(maskVisible);
    filter->setText(query);
    search->setText(name);
    for (int i=0;i<tabs->count();++i) {
        auto *page=tabs->widget(i);
        for (auto *button:page->findChildren<QToolButton *>())
            if (button->property("panelSection").toBool() && !expanded.isEmpty()) button->setChecked(expanded.takeFirst());
        for (auto *scroll:page->findChildren<QScrollArea *>()) {
            if (positions.isEmpty()) break;
            const int value=positions.takeFirst();
            if (value) QTimer::singleShot(0,scroll,[scroll,value]{scroll->verticalScrollBar()->setValue(value);});
        }
    }
}

void Window::sync(bool labelsChanged) {
    QScopedValueRollback<bool> lock(syncing,true);
    for (const auto &read : readers) read();
    if (labelsChanged) refreshLabels();
    refreshAnchors();
    refreshReference();
    actions();
}

void Window::actions() {
    const bool enabled = !project.image.isNull() && !task;
    activity->setVisible(bool(task));
    stop->setVisible(bool(task));
    stop->setEnabled(task && !mn_task_cancelled(task.get()));
    tabs->setEnabled(!task);
    {
        const QSignalBlocker block(tabs);
        // The terrain simulator can work with a time and a DEM alone.
        tabs->setTabEnabled(0,!project.image.isNull());
        tabs->setTabEnabled(1,!project.image.isNull());
    }
    canvas->setEnabled(!task || canvas->navigationOnly());
    fileTools->setEnabled(!task);
    settingsTools->setEnabled(!task);
    viewTools->setEnabled(!project.image.isNull() && canvas->isEnabled());
    menuBar()->setEnabled(!task);
    for (auto *action : documentActions) action->setEnabled(enabled);
    const bool registered=enabled && project.camera.has_value();
    for (auto *action : {exportPngAction,exportSvgAction}) {
        action->setEnabled(registered);
        action->setToolTip(project.camera ? action->text()
                          : ui("请先自动识别或手动校准。","Run recognition or calibrate the photo first."));
    }
    undo->setEnabled(enabled && !past.isEmpty());
    redo->setEnabled(enabled && !future.isEmpty());
    undoMask->setEnabled(enabled && !maskPast.isEmpty());
    redoMask->setEnabled(enabled && !maskFuture.isEmpty());
    setWindowModified(!project.image.isNull() && saved!=project.json);
}

void Window::updateDocumentUi() {
    const bool loaded=!project.image.isNull();
    showToolbar->setEnabled(loaded);
    topBar->setVisible(loaded && showToolbar->isChecked());
    if (!loaded) {
#ifdef Q_OS_MACOS
        // macOS already displays the application name in the system menu.
        setWindowTitle(ui("月面照片标注","Lunar photo annotation"));
#else
        setWindowTitle("MoonLabeler");
#endif
        return;
    }
#ifdef Q_OS_MACOS
    const QString modifier="Cmd";
#else
    const QString modifier="Ctrl";
#endif
    const auto drag=ui("按住 %1 拖动标签","Hold %1 and drag labels").arg(modifier);
    canvas->setToolTip(ui("滚轮缩放 · 拖动平移\n%1 · 双击编辑文字",
                          "Scroll to zoom · Drag to pan\n%1 · Double-click to edit text").arg(drag));
    const auto name=QFileInfo(project.imagePath).fileName();
    const QLocale numbers(QLocale::English);
    setWindowTitle(QStringLiteral("%1[*]  ·  %2 × %3 px")
                   .arg(name.isEmpty() ? ui("月面照片","Lunar photo") : name,
                        numbers.toString(project.image.width()),numbers.toString(project.image.height())));
}

void Window::inform(const QString &text) {
    feedback->setText(text);
    feedback->setToolTip(text);
}

void Window::showError(const QString &text) {
    inform(text);
    if (!isVisible()) { qWarning().noquote() << text; return; }
    QMessageBox prompt(QMessageBox::Warning,"MoonLabeler",text,QMessageBox::Ok,this);
    prompt.setTextFormat(Qt::PlainText);
    prompt.button(QMessageBox::Ok)->setText(ui("确定","OK"));
    prompt.exec();
}

void Window::guard(std::function<void()> action) {
    try { action(); }
    catch (const std::exception &ex) { showError(QString::fromUtf8(ex.what())); }
}

bool Window::confirmClose() {
    commitEditor();
    if (project.json==saved) return true;
    QMessageBox prompt(QMessageBox::NoIcon,"MoonLabeler",ui("是否保存当前工程的修改？","Save changes to this project?"),
                       QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,this);
    prompt.setDefaultButton(QMessageBox::Save);
    prompt.button(QMessageBox::Save)->setText(ui("保存","Save"));
    prompt.button(QMessageBox::Discard)->setText(ui("不保存","Don't Save"));
    prompt.button(QMessageBox::Cancel)->setText(ui("取消","Cancel"));
    const auto answer=prompt.exec();
    return answer==QMessageBox::Discard || (answer==QMessageBox::Save && save());
}

void Window::closeEvent(QCloseEvent *event) {
    if (task) {
        closing = true;
        mn_task_cancel(task.get());
        event->ignore();
    } else if (confirmClose()) event->accept();
    else event->ignore();
}

static QString projectFilter() {
    return ui("工程文件","Projects")+" (*.moonlabel)";
}

static QString photoFilter(bool includeProjects=false) {
    const auto formats=QImageReader::supportedImageFormats();
    QStringList patterns;
    if (formats.contains("png")) patterns<<"*.png";
    if (formats.contains("jpeg") || formats.contains("jpg")) patterns<<"*.jpg"<<"*.jpeg";
    // Scientific TIFF and FITS readers are linked independently of Qt plugins.
    patterns<<"*.tif"<<"*.tiff"<<"*.fit"<<"*.fits"<<"*.fts";
    for (auto extension:{"heic","heif","avif","webp","bmp"})
        if (formats.contains(extension)) patterns<<"*."+QString::fromLatin1(extension);
    auto suffixes=patterns.join(' ');
    auto images=ui("照片","Images")+" ("+suffixes+")";
    if (!includeProjects) return images;
    return ui("照片与工程","Photos and projects")+" (*.moonlabel "+suffixes+
           ");;"+projectFilter()+";;"+images+";;"+ui("所有文件","All files")+" (*)";
}

void Window::choose(bool projectsOnly) {
    if (task) return;
    QString filter=projectsOnly ? projectFilter() : QString{};
    const auto path=QFileDialog::getOpenFileName(this,ui("打开","Open"),{},photoFilter(true),&filter);
    if (!path.isEmpty()) openInteractive(path);
}

static QString locatePhoto(Window *window,const QString &missing) {
    return QFileDialog::getOpenFileName(window,ui("重选原照片","Locate original photo")+" · "+
                                       QFileInfo(missing).fileName(),{},photoFilter());
}

// Both the interactive loader and the startup check use the same image decoder,
// project migration and layout. A failed or cancelled load leaves the old editor intact.
Window::Document Window::prepareDocument(const QString &path,const QString &replacement,const Project &current) const {
    Document document;
    auto &next=document.project;
    if (path.endsWith(".moonlabel",Qt::CaseInsensitive)) {
        next=Project::load(path,replacement);
        document.relocated=!replacement.isEmpty();
        if (document.relocated || path==resource("demo.moonlabel")) next.filePath.clear();
        if (next.json.value("utc").toString().isEmpty()) {
            auto utc=QDateTime::fromString(next.json.value("geometry").toObject().value("utc").toString(),Qt::ISODate);
            if (!utc.isValid()) utc=QDateTime(QDateTime::currentDateTimeUtc().date(),QTime(15,0),QTimeZone::UTC);
            next.json["utc"]=utc.toUTC().toString(utc.time().msec() ? Qt::ISODateWithMs : Qt::ISODate);
        }
    } else {
        next=Project::photo(path);
        document.filenameTime=captureTime(path);
        if (language=="zh_TW") next.setStyle("language","双语（繁体）");
        // A filename with a WinJUPOS timestamp takes precedence over the last chosen UTC.
        const auto chosen=QDateTime::fromString(current.json.value("utc").toString(),Qt::ISODate);
        if (!document.filenameTime.isValid() && chosen.isValid())
            next.json["utc"]=chosen.toUTC().toString(chosen.time().msec() ? Qt::ISODateWithMs : Qt::ISODate);
    }
    document.scene.rebuild(next,catalog);
    document.scene.saveRims(next);
    return document;
}

void Window::acceptDocument(Document &&document) {
    if (featureDialog) featureDialog->close();
    project = std::move(document.project);
    scene = std::move(document.scene);
    past.clear();
    future.clear();
    maskPast.clear();
    maskFuture.clear();
    maskSource.remember(project);
    recentKey.clear();
    saved = document.relocated ? QJsonObject{} : project.json;
    pendingStyle={};
    reference.reset();
    referenceInputs={};
    pickedId.clear();
    {
        const QSignalBlocker blockFilter(filter), blockLabels(labels), blockPoints(anchors);
        filter->clear();
        labels->setCurrentRow(-1);
        anchors->setCurrentRow(-1);
    }
    canvas->setDocument(&project,&scene);
    updateDocumentUi();
    centralWidget()->findChild<QCheckBox *>("showMask")->setChecked(false);
    resetCalibrationPanel();
    actions();
    const int target=project.camera ? 1 : 0;
    if (tabs->currentIndex()==target) sync();
    else tabs->setCurrentIndex(target); // currentChanged runs sync().
    const auto &filenameTime=document.filenameTime;
    inform(filenameTime.isValid() ? ui("文件名时间","Timestamp from filename")+"  "+
                                    filenameTime.toString("yyyy-MM-dd HH:mm:ss")+" UTC"
                          : project.camera ? ui("已载入配准和标注","Loaded registration and labels")
                          : ui("请核对拍摄时间（UTC）","Check the capture time in UTC"));
}

bool Window::open(const QString &path) {
    if (task || !confirmClose()) return false;
    try {
        try {
            acceptDocument(prepareDocument(path,{},project));
        } catch (const MissingPhoto &missing) {
            if (!isVisible()) throw;
            const auto file=locatePhoto(this,missing.path);
            if (file.isEmpty()) return false;
            acceptDocument(prepareDocument(path,file,project));
        }
        return true;
    } catch (const std::exception &ex) { showError(QString::fromUtf8(ex.what())); return false; }
}

void Window::openInteractive(const QString &path) {
    if (!task && !path.isEmpty() && confirmClose()) loadInteractive(path);
}

void Window::loadInteractive(const QString &path,const QString &replacement) {
    run(ui("正在打开…","Opening…")+"  "+QFileInfo(path).fileName(),
        [this,path,replacement](const Project &current,MNTask *token){
            Result result;
            try {
                auto document=std::make_shared<Document>(prepareDocument(path,replacement,current));
                document->scene.warmPreviews(token);
                result.accept=[this,document]{ acceptDocument(std::move(*document)); };
            } catch (const MissingPhoto &missing) {
                result.accept=[this,path,missingPath=missing.path]{
                    const auto file=locatePhoto(this,missingPath);
                    if (!file.isEmpty()) loadInteractive(path,file);
                    else inform(ui("操作已取消。","Cancelled."));
                };
            }
            return result;
        },true);
}

bool confirmReplace(QWidget *owner,const QString &title,const QString &question,const QString &files) {
    QMessageBox prompt(QMessageBox::Warning,title,question,QMessageBox::Yes|QMessageBox::Cancel,owner);
    prompt.setTextFormat(Qt::PlainText);
    prompt.setInformativeText(files);
    prompt.setDefaultButton(QMessageBox::Cancel);
    prompt.button(QMessageBox::Yes)->setText(ui("替换","Replace"));
    prompt.button(QMessageBox::Cancel)->setText(ui("取消","Cancel"));
    return prompt.exec()==QMessageBox::Yes;
}

static QString saveFileName(QWidget *owner,const QString &title,const QString &suggested,
                            const QString &filter,const QString &suffix) {
    QFileDialog dialog(owner,title,suggested,filter);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(suffix);
    if (dialog.exec()!=QDialog::Accepted) return {};
    const auto path=dialog.selectedFiles().value(0);
    if (path.isEmpty() || path.endsWith("."+suffix,Qt::CaseInsensitive)) return path;
    // A different extension may have bypassed the dialog's overwrite check.
    const auto output=path+"."+suffix;
    if (QFileInfo::exists(output) &&
        !confirmReplace(owner,title,ui("文件已存在，是否替换？","Replace existing file?"),output)) return {};
    return output;
}

static QString basePath(const Project &p) {
    const QFileInfo f(p.filePath.isEmpty() ? p.imagePath : p.filePath);
    const QDir dir = p.imagePath==resource("synthetic-moon.png") && p.filePath.isEmpty()
                     ? QDir::home() : f.absoluteDir();
    return dir.absoluteFilePath(f.completeBaseName());
}

void Window::exportCandidates() {
    if (candidates.isEmpty()) return;
    const auto path=saveFileName(this,ui("导出疑似坑候选","Export candidate craters"),
                                 basePath(project)+"-crater-candidates.csv","CSV (*.csv)","csv");
    if (path.isEmpty()) return;
    if (QFileInfo(path)==QFileInfo(project.imagePath)) fail(ui("不能覆盖原照片。","Cannot overwrite the source photograph."));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) fail(file.errorString());
    writeCandidatesCsv(file,QFileInfo(project.imagePath).fileName(),candidates);
    if (!file.commit()) fail(file.errorString());
    inform(ui("CSV 已保存","CSV saved")+"  "+path);
}

void Window::recognizePhoto() {
    if (task || !commitCaptureTime()) return;
    bool guided=false;
    for (const auto &value:project.anchors()) {
        const auto anchor=value.toObject();
        if (anchor.value("enabled").toBool(true) && anchor.value("source")!="automatic") {
            guided=true;
            break;
        }
    }
    recognitionGuided=guided;
    run(ui("正在匹配月面纹理和地形…","Matching lunar surface features…"),
        [this,reviewed=candidates](const Project &p,MNTask *t){
            Result r;
            r.craters=reviewed;
            r.solution=recognize(p,catalog,t,reviewed,&*r.craters);
            return r;
        },true);
}

bool Window::save(bool as) {
    if (project.image.isNull() || task) return false;
    commitEditor();
    if (!commitCaptureTime()) return false;
    auto path = project.filePath;
    if (path.isEmpty() || as)
        path = saveFileName(this,ui("保存工程","Save project"),basePath(project)+".moonlabel",
                            "MoonLabeler (*.moonlabel)","moonlabel");
    if (path.isEmpty()) return false;
    try {
        scene.saveRims(project);
        project.save(path);
        saved = project.json;
        recentKey.clear();
        actions();
        inform(ui("已保存","Saved")+"  "+path);
        return true;
    } catch (const std::exception &ex) { showError(QString::fromUtf8(ex.what())); return false; }
}

void Window::exportFile(bool svg) {
    if (task || !project.camera) return;
    commitEditor();
    if (!project.camera) return;
    const QString ext = svg ? ".svg" : ".png";
    auto path = saveFileName(this,ui("导出","Export"),basePath(project)+"-annotated"+ext,
                             svg ? "SVG (*.svg)" : "PNG (*.png)",ext.mid(1));
    exportTo(path,svg);
}

void Window::exportTo(const QString &path,bool svg) {
    if (task || path.isEmpty() || !project.camera) return;
    commitEditor();
    if (!project.camera) return;
    if (QFileInfo(path)==QFileInfo(project.imagePath) ||
        (!project.filePath.isEmpty() && QFileInfo(path)==QFileInfo(project.filePath))) {
        showError(ui("请另选文件名以保留原照片和工程。","Choose a different name to preserve the photo and project."));
        return;
    }
    run(svg ? ui("正在导出 SVG…","Exporting SVG…") : ui("正在导出 PNG…","Exporting PNG…"),
        [this,path,svg,snapshot=scene](const Project &,MNTask *token){
            Result result;
            result.committed=svg ? snapshot.exportSvg(path,token) : snapshot.exportPng(path,token);
            result.accept=[this,path]{ inform(ui("已导出","Exported")+"  "+path); };
            return result;
        },true);
}

void Window::updateScene(Update mode) {
    if (mode==Update::Layout) {
        Scene prepared;
        prepared.map = scene.map;
        prepared.rebuild(project,catalog);
        prepared.saveRims(project);
        prepared.reusePreviews(scene);
        scene = std::move(prepared);
    } else if (mode==Update::Light) scene.refresh(project);
    if (mode==Update::Light || mode==Update::Moved) canvas->refreshLayers();
    else canvas->refresh(mode!=Update::Values);
}

Window::State::State(const Window &w, Update update)
    : json(w.project.json), camera(w.project.camera), importedDem(w.project.importedDem),
      importedDemPath(w.project.importedDemPath), maskSource(w.maskSource), mode(update) {}

void Window::State::apply(Project &p) const {
    p.json=json;
    p.camera=camera;
    p.importedDem=importedDem;
    p.importedDemPath=importedDemPath;
}

void Window::change(std::function<void()> edit,Update mode,const QString &key,MaskStep maskStep) {
    if (syncing || task || project.image.isNull()) return;
    State previous(*this);
    try {
        edit();
        if (project.json==previous.json && project.importedDem==previous.importedDem) return;
        const bool pointsChanged=project.json.value("anchors")!=previous.json.value("anchors");
        const bool captureChanged=project.json.value("utc")!=previous.json.value("utc")
            || project.json.value("observer")!=previous.json.value("observer");
        if ((project.camera && pointsChanged) ||
            (captureChanged && (project.camera || project.json.value("geometry").isObject()))) {
            project.invalidateRegistration(true);
            if (pointsChanged && !captureChanged) project.json["geometry"]=previous.json.value("geometry");
            mode=Update::Layout;
            inform(pointsChanged ? ui("参考点已更改，请重新校准。","Control points changed. Recalibrate the photo.")
                                 : ui("拍摄条件已更改，请重新配准。","Capture settings changed. Register the image again."));
        }
        updateScene(mode);
    } catch (const std::exception &ex) {
        previous.apply(project);
        if (mode==Update::Light) scene.refresh(project);
        sync();
        showError(QString::fromUtf8(ex.what()));
        return;
    }
    if (maskStep!=MaskStep::None)
        recordMask(previous.json.value("recognition_mask"),project.json.value("recognition_mask"),maskStep);
    previous.maskStep=maskStep;
    if (past.isEmpty() || key.isEmpty() || recentKey!=key || !coalesce.isValid() || coalesce.elapsed()>600) {
        if (past.size()>=128) past.removeFirst();
        previous.mode=mode;
        past.append(std::move(previous));
    } else if (past.constLast().mode!=mode) {
        // The first edit of a capture setting can invalidate registration.
        // Later edits in the same group may only touch the input values.
        past.last().mode=Update::Layout;
    }
    recentKey = key;
    coalesce.start();
    future.clear();
    if (mode==Update::Light && !key.isEmpty()) {
        // Continuous sliders keep their interaction and their existing text layout.
        QScopedValueRollback<bool> lock(syncing,true);
        if (key=="map_light_threshold") refreshLabels(true);
        actions();
    } else sync(mode!=Update::Values);
}

bool Window::eventFilter(QObject *object,QEvent *event) {
    // Keep the document menu chronological. Only the active mask canvas
    // captures Undo/Redo, even when there is no brush stroke left to undo.
    if (object==canvas && canvas->maskTool() &&
        (event->type()==QEvent::ShortcutOverride || event->type()==QEvent::KeyPress)) {
        auto *key=static_cast<QKeyEvent *>(event);
        const bool forward=key->matches(QKeySequence::Redo);
        if (forward || key->matches(QKeySequence::Undo)) {
            event->accept();
            if (event->type()==QEvent::KeyPress) restoreMask(forward);
            return true;
        }
    }
    return QMainWindow::eventFilter(object,event);
}

void Window::MaskSource::remember(const Project &p) {
    mask=p.json.value("recognition_mask");
    report=p.json.value("automatic_recognition");
}

void Window::writeMask(const QJsonValue &mask) {
    // Inserting Undefined removes the key, preserving legacy projects.
    project.json.insert("recognition_mask",mask);
    if (!project.camera) return;
    auto info=project.json.value("automatic_recognition").toObject();
    if (info.isEmpty() || info.value("method")=="manual") return;
    info.insert("mask_changed",mask==maskSource.mask
                ? maskSource.report.toObject().value("mask_changed") : QJsonValue(true));
    project.json.insert("automatic_recognition",info);
}

void Window::recordMask(const QJsonValue &before,const QJsonValue &after,MaskStep step) {
    if (before==after) return;
    auto &from=step==MaskStep::Undo ? maskPast : maskFuture;
    auto &to=step==MaskStep::Undo ? maskFuture : maskPast;
    // The two histories have different limits. A document undo can travel
    // beyond the brush history or return to an earlier branch.
    if (step!=MaskStep::Edit && !from.isEmpty() && from.constLast()==after) from.removeLast();
    else from.clear();
    if (to.size()>=50) to.removeFirst();
    to.append(before);
}

void Window::restoreMask(bool forward) {
    const auto &local=forward ? maskFuture : maskPast;
    if (task || local.isEmpty()) return;
    const auto mask=local.constLast();
    const auto &history=forward ? future : past;
    if (!history.isEmpty() && history.constLast().maskStep!=MaskStep::None &&
        history.constLast().maskStep!=MaskStep::Undo &&
        history.constLast().json.value("recognition_mask")==mask) {
        restore(forward);
        return;
    }
    // Other edits intervened. Change just the mask and keep this selective
    // operation undoable from the document menu as well.
    if (canvas->maskTool())
        canvas->setTool(mask.toObject().value("enabled").toBool(true) ? canvas->tool() : Canvas::Tool::Pan);
    change([&]{writeMask(mask);},Update::Values,{},forward ? MaskStep::Redo : MaskStep::Undo);
}

void Window::restore(bool forward) {
    auto &from = forward ? future : past;
    auto &to = forward ? past : future;
    if (task || from.isEmpty()) return;
    guard([&]{
        const auto mode=from.constLast().mode;
        auto next = project;
        from.constLast().apply(next);
        const auto mask=next.json.value("recognition_mask");
        const bool keepBrush=canvas->maskTool() && mask!=project.json.value("recognition_mask")
                             && mask.toObject().value("enabled").toBool(true);
        pickedId.clear();
        canvas->setTool(keepBrush ? canvas->tool() : Canvas::Tool::Pan);
        Scene restored;
        if (mode==Update::Light) {
            restored=scene;
            restored.refresh(next);
        } else if (mode!=Update::Values) {
            restored.map=scene.map;
            restored.rebuild(next,catalog);
            restored.reusePreviews(scene);
        }
        const auto &entry=from.constLast();
        // A selective Undo recorded on top of a later edit runs in reverse
        // when the user traverses that entry via the document history.
        if (entry.maskStep!=MaskStep::None)
            recordMask(project.json.value("recognition_mask"),mask,
                       forward!=(entry.maskStep==MaskStep::Undo) ? MaskStep::Redo : MaskStep::Undo);
        to.append(State(*this,mode));
        to.last().maskStep=entry.maskStep;
        maskSource=entry.maskSource;
        from.removeLast();
        project = std::move(next);
        if (mode!=Update::Values) scene = std::move(restored);
        recentKey.clear();
        if (mode==Update::Light) canvas->refreshLayers();
        else canvas->refresh(mode!=Update::Values);
        sync(mode!=Update::Values);
    });
}

void Window::run(const QString &description,std::function<Result(const Project &,MNTask *)> operation,
                 bool allowNavigation) {
    if (task) return;
    commitEditor();
    task = makeTask();
    pickedId.clear();
    canvas->setTool(Canvas::Tool::Pan);
    canvas->setNavigationOnly(allowNavigation);
    inform(description);
    actions();
    watcher.setFuture(QtConcurrent::run([this,operation=std::move(operation),snapshot=project,token=task]{
        Result result;
        try {
            result = operation(snapshot,token.get());
            if (result.match && result.reference && !mn_task_cancelled(token.get()))
                result.solution = matchReference(snapshot,*result.reference,token.get(),&catalog);
            if (result.solution && !mn_task_cancelled(token.get())) {
                auto prepared=std::make_shared<Document>();
                auto &next=prepared->project;
                next=snapshot;
                auto &solution=*result.solution;
                if (result.reference) applyReference(next,*result.reference,solution,true);
                else if (solution.report["method"]=="manual") {
                    next.calibrate(solution.camera,solution.report);
                    next.json["labels"]=QJsonObject{};
                } else next.acceptRecognition(solution,catalog);
                if (!mn_task_cancelled(token.get())) {
                    prepared->scene.rebuild(next,catalog);
                    prepared->scene.saveRims(next);
                    prepared->scene.warmPreviews(token.get());
                    result.prepared=std::move(prepared);
                }
            }
        } catch (const std::exception &ex) {
            result.error = QString::fromUtf8(ex.what());
        } catch (...) {
            result.error = ui("任务未能完成。","Task failed.");
        }
        return result;
    }));
}

// Catalogue revisions can move or add features. Only regenerate portable
// heights if the original terrain source is available on this computer.
static bool canRefreshRelief(const Project &p) {
    const auto relief=p.json.value("annotation_relief").toObject();
    if (!p.camera || relief.isEmpty() || p.json.value("projection_surface")!="terrain") return false;
    const auto source=relief.value("source").toString();
    auto path=p.json.value("terrain").toObject().value("dem_path").toString();
    if (path.isEmpty()) return source=="LDEM_16";
    path.replace('\\','/');
    if (QDir::isRelativePath(path) && !p.filePath.isEmpty())
        path=QFileInfo(p.filePath).dir().filePath(path);
    const QFileInfo file(path);
    return file.isFile() && file.fileName()==source;
}

void Window::updateCatalog(const QString &localFile) {
    const auto progress=localFile.isEmpty() ? ui("正在更新地名库…","Updating catalog…") : ui("正在导入…","Importing…");
    run(progress,[this,localFile,base=scene.map](const Project &snapshot,MNTask *token) {
        Result result;
        Catalog next=catalog;
        next.features=localFile.isEmpty() ? updatedCatalog(catalog,token,&next.details)
                                         : importCatalogArchive(localFile,catalog,token,&next.details);
        if (mn_task_cancelled(token)) return result;
        next.byId.clear();
        for (int i=0;i<next.features.size();++i) next.byId.insert(next.features.at(i).id,i);
        auto updated=snapshot;
        Scene prepared;
        prepared.map=base;
        const bool refreshRelief=canRefreshRelief(snapshot);
        if (refreshRelief) {
            prepared.map.refresh(snapshot);
            const auto source=snapshot.json.value("annotation_relief").toObject().value("source").toString();
            updated.json["annotation_relief"]=reliefSnapshot(next,*snapshot.camera,snapshot.image.size(),
                                                           prepared.map.elevation(),source,token);
        }
        if (!updated.image.isNull() && !mn_task_cancelled(token)) {
            prepared.rebuild(updated,next);
            prepared.warmPreviews(token);
        }
        if (mn_task_cancelled(token)) return result;
        saveCachedCatalog(next.features,next.details);
        result.committed=true;
        result.accept=[this,next=std::move(next),updated=std::move(updated),
                       prepared=std::move(prepared),refreshRelief]() mutable {
            if (featureDialog) featureDialog->close();
            if (reference && reference->isTerrain()) {
                reference.reset();
                referenceInputs={};
            }
            if (refreshRelief) {
                // Undoing an unrelated slider or mask must keep the same
                // snapshot as the frame rebuilt for the updated catalogue.
                const auto old=project.json.value("annotation_relief");
                for (auto *history:{&past,&future})
                    for (auto &state:*history)
                        if (state.json.value("annotation_relief")==old)
                            state.json["annotation_relief"]=updated.json.value("annotation_relief");
            }
            project=std::move(updated);
            catalog = std::move(next);
            resetCatalogSearch();
            scene = std::move(prepared);
            canvas->refresh();
            inform(ui("地名库已更新","Catalog updated")+"  ·  "+QString::number(catalog.features.size()));
            sync();
        };
        return result;
    });
}

void Window::acceptPrepared(Document &&document,bool resetPending) {
    if (past.size()>=128) past.removeFirst();
    past.append(State(*this));
    future.clear();
    project=std::move(document.project);
    scene=std::move(document.scene);
    recentKey.clear();
    if (resetPending) {
        maskSource.remember(project);
        pendingStyle={};
    }
    canvas->refresh();
}

void Window::finished() {
    const bool cancelled = mn_task_cancelled(task.get());
    // Consume cancelled and completed jobs alike. The watcher otherwise holds
    // the last reference image, imported DEM or catalogue until the next run.
    auto result=watcher.future().takeResult();
    const auto guided=recognitionGuided;
    recognitionGuided.reset();
    task.reset();
    canvas->setNavigationOnly(false);
    actions();
    if (closing) { closing=false; close(); return; }
    if (cancelled && !result.committed) { inform(ui("操作已取消。","Cancelled.")); return; }
    if (!result.error.isEmpty()) {
        if (guided) recognitionFailed(*guided,result.error);
        showError(result.error);
        return;
    }
    guard([&]{
        if (result.accept) { result.accept(); return; }
        const bool previewTerrain = result.reference && result.reference->resolutionKm>0 &&
                                    !result.match && !result.solution;
        if (result.craters && !result.solution) {
            setCandidates(*result.craters);
            inform(ui("候选坑","Candidates")+"  ·  "+QString::number(candidates.size()));
        } else if (result.solution) {
            const auto &sol=*result.solution;
            acceptPrepared(std::move(*result.prepared));
            if (result.craters) setCandidates(*result.craters,selectedCandidate);
            const auto &report=sol.report;
            const auto title=result.reference ? ui("参考影像配准完成","Reference matched")
                : report["method"]=="manual" ? ui("手动校准完成","Calibration complete")
                                            : ui("自动识别完成","Recognition complete");
            auto points=QString::number(report["matches"].toInt());
            if (report.contains("reference_matches")) points+="/"+QString::number(report["reference_matches"].toInt());
            inform(title+"  ·  "+ui("匹配点 ","Matches ")+points+
                   QString("  ·  RMS %1 px").arg(report["rms"].toDouble(),0,'f',2)+
                   (report["reference_mirrored"].toBool() ? ui("  ·  镜像","  ·  Mirrored") : ""));
        } else if (result.reference) {
            if (previewTerrain && !project.storedGeometry()) {
                const auto &geometry=result.reference->camera.g;
                if (project.image.isNull()) {
                    project.setGeometry(geometry);
                    saved=project.json;
                } else change([&]{ project.setGeometry(geometry); });
            }
            inform(ui("参考影像已生成","Reference ready"));
        }
        if (result.reference) {
            reference = std::move(result.reference);
            referenceInputs={};
            for (auto key:{"utc","observer","terrain","geometry"})
                referenceInputs.insert(key,project.json.value(key));
        }
        if (result.solution && tabs->currentIndex()!=1) tabs->setCurrentIndex(1);
        else sync();
        if (previewTerrain && isVisible()) previewReference();
    });
}

#include "FeatureDetails.inl"

QString Window::editableName(const Feature &feature) const {
    const auto text=project.edits().value(feature.id).toObject().value("text");
    if (text.isString()) return text.toString();
    return feature.display(project.style().value("language").toString("双语"));
}

void Window::rename(const QString &id) {
    auto *feature = catalog.find(id);
    if (!feature) return;
    const auto text=editableName(*feature);
    QInputDialog edit(this);
    edit.setWindowTitle(ui("编辑标注名称","Edit label"));
    edit.setLabelText(feature->name);
    edit.setTextValue(text);
    edit.setOkButtonText(ui("确定","OK"));
    edit.setCancelButtonText(ui("取消","Cancel"));
    if (edit.exec()!=QDialog::Accepted) return;
    const auto updated=edit.textValue().trimmed();
    if (!updated.isEmpty() && updated!=text)
        change([&]{ project.edit(id,"text",updated); },Update::Layout);
}
} // namespace moon
