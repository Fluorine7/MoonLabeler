// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "EditorHelp.h"
#include "TerrainCompute.h"
#include <QtWidgets>

namespace moon {
namespace {
// Keep the language selector recognisable even if the user has just selected
// a language they cannot read. The popup still lists each language by name.
class LanguageMenu final : public QComboBox {
    const QString caption = ui("界面语言 / Language","Language / 中文");
public:
    explicit LanguageMenu(const QString &language) {
        setObjectName("language");
        setAccessibleName(caption);
        addItem("简体中文","zh_CN");
        addItem("繁體中文","zh_TW");
        addItem("English","en");
        setCurrentIndex(std::max(0,findData(language)));
        setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    }
    QSize sizeHint() const override {
        auto hint=QComboBox::sizeHint();
        hint.setWidth(std::max(hint.width(),fontMetrics().horizontalAdvance(caption)+36));
        return hint;
    }
    void initStyleOption(QStyleOptionComboBox *option) const override {
        QComboBox::initStyleOption(option);
        option->currentText=caption;
    }
};

// Wrap only between the canvas commands and the preview/settings group.
// Measuring both groups keeps all buttons reachable with wider translations.
class EditorToolbar final : public QWidget {
    QBoxLayout *line = new QHBoxLayout(this);
    QWidget *const toggles;
    QWidget *const details;
    QWidget *const overflow;
public:
    EditorToolbar(QWidget *commands,QWidget *settings,QWidget *toggles=nullptr,QWidget *details=nullptr,QWidget *overflow=nullptr)
        : toggles(toggles),details(details),overflow(overflow) {
        setObjectName("topBar");
        setAttribute(Qt::WA_StyledBackground);
        setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
#ifdef Q_OS_MACOS
        // Keep one compact row below the native title bar. The document and
        // zoom tools stay put even when the settings move to the overflow.
        line->setContentsMargins(10,4,10,4);
        setStyleSheet(R"(
            QPushButton, QComboBox#language { padding:2px 4px; min-height:20px; }
            QPushButton#open { padding:2px 11px; }
            QPushButton#zoomIn, QPushButton#zoomOut { padding:1px 6px; min-height:22px; }
            QPushButton#toolbarOverflow { padding:1px 6px; min-width:20px; font-size:17px; }
            QPushButton#toolbarOverflow::menu-indicator { image:none; width:0px; }
        )");
#else
        line->setContentsMargins(14,8,14,8);
#endif
        line->setSpacing(16);
        line->addWidget(commands,1);
        line->addWidget(settings);
    }
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        if (overflow) {
            const auto margins=line->contentsMargins();
            const int available=width()-margins.left()-margins.right()-line->itemAt(0)->minimumSize().width()-line->spacing();
            const int checks=toggles->minimumSizeHint().width()+toggles->parentWidget()->layout()->spacing();
            const bool compact=checks+details->minimumSizeHint().width()>available;
            toggles->setVisible(!compact || checks+overflow->sizeHint().width()<=available);
            details->setVisible(!compact);
            overflow->setVisible(compact);
            return;
        }
        const auto needed=line->itemAt(0)->minimumSize().width()+line->itemAt(1)->minimumSize().width()+16;
        const bool wrap=needed>contentsRect().width()-line->contentsMargins().left()-line->contentsMargins().right();
        const auto direction=wrap ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (line->direction()==direction) return;
        line->setDirection(direction);
        line->setSpacing(wrap ? 4 : 16);
        line->setStretch(0,wrap ? 0 : 1);
        updateGeometry();
    }
};

QWidget *divider() {
    auto *rule = new QWidget;
    rule->setObjectName("toolbarDivider");
    rule->setFixedSize(1,22);
    return rule;
}
} // namespace

QWidget *Window::toolbar(bool labelsVisible,bool maskVisible) {
    auto *bar = new QMenuBar(this);
#ifdef Q_OS_MACOS
    if (QGuiApplication::platformName()=="cocoa") bar->setNativeMenuBar(true);
#endif
    setMenuBar(bar);
    auto *file = bar->addMenu(ui("文件","File"));
    auto *open = file->addAction(ui("打开照片或工程","Open photo or project"),QKeySequence::Open,this,[this]{ choose(); });
    auto *openProject = file->addAction(ui("打开工程","Open project"),QKeySequence("Ctrl+Shift+O"),this,[this]{ choose(true); });
    openProject->setObjectName("openProject");
    auto *demo = file->addAction(ui("打开示例","Open example"),this,[this]{openInteractive(resource("demo.moonlabel"));});
    file->addSeparator();
    auto *saveAction = file->addAction(ui("保存工程","Save project"),QKeySequence::Save,this,[this]{save();});
    documentActions << saveAction
        << file->addAction(ui("另存为","Save as"),QKeySequence::SaveAs,this,[this]{save(true);});
    exportPngAction=file->addAction(ui("导出 PNG","Export PNG"),QKeySequence("Ctrl+E"),this,[this]{exportFile(false);});
    exportSvgAction=file->addAction(ui("导出 SVG","Export SVG"),QKeySequence("Ctrl+Shift+E"),this,[this]{exportFile(true);});
    exportPngAction->setObjectName("exportPng");
    exportSvgAction->setObjectName("exportSvg");
    file->addSeparator();
    file->addAction(ui("关闭","Close"),this,&QWidget::close)->setShortcuts(QKeySequence::Close);

    auto *edit = bar->addMenu(ui("编辑","Edit"));
    undo = edit->addAction(ui("撤销","Undo"),QKeySequence::Undo,this,[this]{restore(false);});
    undo->setObjectName("undo");
    redo = edit->addAction(ui("重做","Redo"),QKeySequence::Redo,this,[this]{restore(true);});
    redo->setShortcuts(QKeySequence::Redo);
    redo->setObjectName("redo");
    edit->addSeparator();
    auto *compute=edit->addAction(ui("计算设置","Compute settings"),this,[this]{ showComputeSettings(this); });
    auto *locale = new LanguageMenu(language);
    connect(locale,&QComboBox::activated,this,[this,locale](int index){switchLanguage(locale->itemData(index).toString());});
    auto *switchLanguageAction=edit->addAction(locale->accessibleName(),QKeySequence("Ctrl+Shift+L"),locale,[locale]{
#ifdef Q_OS_MACOS
        // A hidden combo cannot position or open its popup on Cocoa.
        if (!locale->isVisible()) {
            auto *window=locale->window();
            QMenu menu(window);
            for (int i=0;i<locale->count();++i) {
                auto *item=menu.addAction(locale->itemText(i));
                item->setCheckable(true);
                item->setChecked(i==locale->currentIndex());
                item->setData(i);
            }
            if (auto *choice=menu.exec(window->mapToGlobal(QPoint(window->width()-menu.sizeHint().width()-10,0))))
                locale->activated(choice->data().toInt());
            return;
        }
#endif
        locale->setFocus(Qt::ShortcutFocusReason);
        locale->showPopup();
    });
    switchLanguageAction->setObjectName("switchLanguage");
    locale->setToolTip(locale->currentText()+"  "+switchLanguageAction->shortcut().toString(QKeySequence::NativeText));

    auto *view = bar->addMenu(ui("视图","View"));
    auto *actual=view->addAction(ui("原始大小","Actual size"),QKeySequence("Ctrl+1"),canvas,&Canvas::actualSize);
    actual->setToolTip(ui("以原始大小显示","Show at actual size")+" (1:1)");
    auto *fit=view->addAction(ui("适合窗口","Fit to window"),QKeySequence("Ctrl+0"),canvas,&Canvas::fit);
    auto *larger=view->addAction(ui("放大","Zoom in"),canvas,[this]{canvas->zoomBy(1.2);});
    larger->setShortcuts({QKeySequence("Ctrl++"),QKeySequence("Ctrl+=")});
    larger->setObjectName("zoomInAction");
    auto *smaller=view->addAction(ui("缩小","Zoom out"),QKeySequence("Ctrl+-"),canvas,[this]{canvas->zoomBy(1./1.2);});
    smaller->setObjectName("zoomOutAction");
    canvas->addActions(view->actions());

    auto *help = bar->addMenu(ui("帮助","Help"));
    auto *guide=help->addAction(ui("使用说明","Using MoonLabeler"),QKeySequence("F1"),this,[this]{showEditorHelp(this);});
    auto *credits=help->addAction(ui("关于 MoonLabeler","About MoonLabeler"),this,[this]{showEditorCredits(this);});
    credits->setMenuRole(QAction::AboutRole);
    help->addSeparator();
    help->addAction(ui("导入本地 USGS 地名库","Import a USGS catalog"),this,[this]{
        const auto path=QFileDialog::getOpenFileName(this,ui("导入地名库","Import catalog"),{},"USGS (*.zip *.json)");
        if (!path.isEmpty()) updateCatalog(path);
    });
    help->addAction(ui("从 USGS 更新地名库","Update catalog from USGS"),this,[this]{updateCatalog();});

    // Share the command, shortcuts and enabled state with the corresponding menu.
    auto tool=[this](QAction *action,const QString &name,const QString &caption=QString{}){
        auto *b=button(caption.isEmpty() ? action->text() : caption,[action]{action->trigger();},name);
        b->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        b->setAccessibleName(action->text());
        auto update=[b,action]{
            b->setEnabled(action->isEnabled());
            auto tip=action->toolTip();
            if (!action->shortcut().isEmpty()) tip+="  "+action->shortcut().toString(QKeySequence::NativeText);
            b->setToolTip(tip);
        };
        connect(action,&QAction::changed,b,update);
        update();
        return b;
    };
    // Give up extra padding between commands before wrapping the toolbar.
    auto group=[](std::initializer_list<QWidget *> items,int gap=0) {
        auto *w=new QWidget;
        auto *line=new QHBoxLayout(w);
        line->setContentsMargins(0,0,0,0);
        line->setSpacing(gap);
        for (auto *item : items) {
            if (!item) { line->addStretch(); continue; }
            if (line->count()) line->addSpacerItem(new QSpacerItem(8,0,QSizePolicy::Preferred,QSizePolicy::Minimum));
            line->addWidget(item);
        }
        return w;
    };
    auto *documents=group({tool(open,"open",ui("打开照片","Open photo")),
                           tool(openProject,"openProjectButton"),tool(saveAction,"save")});
    auto *outputs=group({tool(exportPngAction,"export"),tool(exportSvgAction,"exportSvgButton")});
    fileTools=group({documents,divider(),outputs},4);
    viewTools=group({tool(actual,"actualSize"),tool(fit,"fitWindow"),tool(larger,"zoomIn","+"),tool(smaller,"zoomOut","−")});
    auto *commands=group({fileTools,divider(),viewTools,nullptr},4);
    commands->setObjectName("mainToolbar");

    auto *showLabels=panelCheckBox(ui("显示标注","Show labels"));
    auto *showMask=panelCheckBox(ui("显示蒙版","Show mask"));
    showLabels->setObjectName("showLabels");
    showMask->setObjectName("showMask");
    showLabels->setToolTip(ui("仅切换画布上的地名、引线和坑缘，导出不受影响。","Toggle labels, leaders and rims in the preview. This does not change exports."));
    showMask->setToolTip(ui("仅切换红色蒙版的显示。隐藏后仍排除已启用的区域。",
                            "Change the red preview only. Enabled areas stay excluded when hidden."));
    showLabels->setChecked(labelsVisible);
    showMask->setChecked(maskVisible);
    connect(showLabels,&QCheckBox::toggled,canvas,&Canvas::setShowLabels);
    connect(showMask,&QCheckBox::toggled,canvas,&Canvas::setShowMask);
    connect(canvas,&Canvas::toolChanged,showMask,[view=canvas,showMask]{
        if (view->maskTool()) showMask->setChecked(true);
    });
    connect(tabs,&QTabWidget::currentChanged,showMask,[showMask](int index){
        if (index!=0) showMask->setChecked(false);
    });
    auto *settings=group({tool(demo,"openExample"),tool(compute,"computeSettings"),locale,
                          tool(guide,"help",ui("帮助","Help")),tool(credits,"credits",ui("致谢","Credits"))});
    settings->setObjectName("settingsToolbar");
    auto *toggles=row({showLabels,showMask});
    toggles->layout()->setSpacing(16);
#ifdef Q_OS_MACOS
    auto *more=new QPushButton(QStringLiteral("»"));
    more->setObjectName("toolbarOverflow");
    more->setAccessibleName(ui("更多操作","More actions"));
    more->setToolTip(more->accessibleName());
    more->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    auto *popup=new QMenu(more);
    more->setMenu(popup);
    more->hide();
    view->addSeparator();
    for (auto *toggle:{showLabels,showMask}) {
        auto *action=view->addAction(toggle->text());
        action->setObjectName(toggle->objectName()+"Action");
        action->setCheckable(true);
        action->setChecked(toggle->isChecked());
        connect(action,&QAction::toggled,toggle,&QCheckBox::setChecked);
        connect(toggle,&QCheckBox::toggled,action,&QAction::setChecked);
        popup->addAction(action);
    }
    popup->addSeparator();
    popup->addActions({demo,compute,switchLanguageAction,guide,credits});
    auto *details=group({divider(),settings},7);
    settingsTools=row({toggles,details,more});
    auto *tools=new EditorToolbar(commands,settingsTools,toggles,details,more);
    view->addSeparator();
    auto *visible=view->addAction(ui("显示工具栏","Show toolbar"));
    visible->setObjectName("showToolbar");
    visible->setShortcut(QKeySequence("Ctrl+Alt+T"));
    visible->setCheckable(true);
    visible->setChecked(QSettings().value("showToolbar",true).toBool());
    if (!visible->isChecked()) tools->hide();
    connect(visible,&QAction::toggled,tools,[tools](bool checked){
        tools->setVisible(checked);
        QSettings().setValue("showToolbar",checked);
    });
    return tools;
#else
    settingsTools=group({toggles,nullptr,divider(),settings},7);
    return new EditorToolbar(commands,settingsTools);
#endif
}
} // namespace moon
