// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "EditorHelp.h"
#include "TerrainCompute.h"
#include <QtWidgets>

namespace moon {
namespace {
// Use the same glyphs on both platforms, including systems without an icon theme.
enum class Glyph { Folder, Save, Export, Fit };
QIcon toolIcon(Glyph glyph) {
    QIcon icon;
    for (int scale : {1,2,3}) {
        QPixmap pixmap(18*scale,18*scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter pen(&pixmap);
        pen.setRenderHint(QPainter::Antialiasing);
        pen.setPen(QPen(QColor("#c4d0df"),1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        switch (glyph) {
        case Glyph::Folder:
            pen.drawPolyline(QPolygonF{{1.5,14.5},{1.5,3.5},{6.5,3.5},{8.5,5.5},{14.5,5.5},{14.5,8}});
            pen.drawPolygon(QPolygonF{{1.5,14.5},{4,8},{16.5,8},{14,14.5}});
            break;
        case Glyph::Save:
            pen.drawPolygon(QPolygonF{{2.5,2.5},{12,2.5},{15.5,6},{15.5,15.5},{2.5,15.5}});
            pen.drawPolyline(QPolygonF{{5.5,2.5},{5.5,6},{11.5,6},{11.5,2.5}});
            pen.drawPolyline(QPolygonF{{5.5,15.5},{5.5,10},{12.5,10},{12.5,15.5}});
            break;
        case Glyph::Export:
            pen.drawLine(QLineF(9,2,9,11));
            pen.drawPolyline(QPolygonF{{5,7.5},{9,11.5},{13,7.5}});
            pen.drawPolyline(QPolygonF{{2.5,11.5},{2.5,15},{15.5,15},{15.5,11.5}});
            break;
        case Glyph::Fit:
            pen.translate(9,9);
            for (int i=0;i<4;++i) {
                pen.drawPolyline(QPolygonF{{-6.5,-2.5},{-6.5,-6.5},{-2.5,-6.5}});
                pen.rotate(90);
            }
            break;
        }
        pen.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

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
    file->setObjectName("fileMenu");
    auto *open = file->addAction(ui("打开…","Open…"),QKeySequence::Open,this,[this]{ choose(); });
    open->setObjectName("openFile");
    open->setToolTip(ui("打开照片或工程","Open a photo or project"));
    connect(canvas,&Canvas::openRequested,open,&QAction::trigger);
    // Keep the original projects-only shortcut without duplicating Open in the UI.
    auto *openProject = new QAction(bar);
    openProject->setObjectName("openProject");
    openProject->setShortcut(QKeySequence("Ctrl+Shift+O"));
    connect(openProject,&QAction::triggered,this,[this]{choose(true);});
    canvas->addAction(openProject);
    auto *demo=file->addAction(ui("打开示例","Open example"),this,[this]{openInteractive(resource("demo.moonlabel"));});
    connect(canvas,&Canvas::demoRequested,demo,&QAction::trigger);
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
    auto *compute=edit->addAction(ui("计算设置…","Compute settings…"),this,[this]{ showComputeSettings(this); });
    compute->setObjectName("computeSettings");
    compute->setToolTip(ui("设置自动识别时生成全月地形图使用的计算设备。区域模拟使用 CPU。",
                           "Choose a device for full-disk terrain matching. Regional previews use the CPU."));
    auto *locale=edit->addMenu(ui("界面语言 / Language","Language / 中文"));
    locale->setObjectName("language");
    auto *choices=new QActionGroup(locale);
    auto addLanguage=[this,locale,choices](const QString &name,const QString &code) {
        auto *item=locale->addAction(name,this,[this,code]{switchLanguage(code);});
        choices->addAction(item);
        item->setData(code);
        item->setCheckable(true);
        item->setChecked(code==language);
    };
    addLanguage("简体中文","zh_CN");
    addLanguage("繁體中文","zh_TW");
    addLanguage("English","en");
    // Native submenu titles do not consistently receive keyboard shortcuts.
    auto *switchLanguageAction=new QAction(bar);
    switchLanguageAction->setObjectName("switchLanguage");
    switchLanguageAction->setShortcut(QKeySequence("Ctrl+Shift+L"));
    connect(switchLanguageAction,&QAction::triggered,locale,[this,locale]{
        if (!task) locale->popup(mapToGlobal(QPoint(12,menuBar()->isNativeMenuBar() ? 0 : menuBar()->height())));
    });
    canvas->addAction(switchLanguageAction);

    auto *view = bar->addMenu(ui("视图","View"));
    auto *actual=view->addAction(ui("原始大小","Actual size"),QKeySequence("Ctrl+1"),canvas,&Canvas::actualSize);
    actual->setToolTip(ui("以原始大小显示","Show at actual size")+" (1:1)");
    auto *fit=view->addAction(ui("适合窗口","Fit to window"),QKeySequence("Ctrl+0"),canvas,&Canvas::fit);
    auto *larger=view->addAction(ui("放大","Zoom in"),canvas,[this]{canvas->zoomBy(1.2);});
    larger->setShortcuts({QKeySequence("Ctrl++"),QKeySequence("Ctrl+=")});
    larger->setObjectName("zoomInAction");
    auto *smaller=view->addAction(ui("缩小","Zoom out"),QKeySequence("Ctrl+-"),canvas,[this]{canvas->zoomBy(1./1.2);});
    smaller->setObjectName("zoomOutAction");
    const auto zoomActions=view->actions();
    canvas->addActions(zoomActions);
    onSync([this,zoomActions]{
        for (auto *action:zoomActions) action->setEnabled(!project.image.isNull());
    });

    auto *help = bar->addMenu(ui("帮助","Help"));
    auto *guide=help->addAction(ui("使用说明","Using MoonLabeler"),QKeySequence("F1"),this,[this]{showEditorHelp(this);});
    auto *credits=help->addAction(ui("关于 MoonLabeler","About MoonLabeler"),this,[this]{showEditorCredits(this);});
    guide->setObjectName("help");
    credits->setObjectName("credits");
    credits->setMenuRole(QAction::AboutRole);
    help->addSeparator();
    help->addAction(ui("导入本地 USGS 地名库","Import a USGS catalog"),this,[this]{
        const auto path=QFileDialog::getOpenFileName(this,ui("导入地名库","Import catalog"),{},"USGS (*.zip *.json)");
        if (!path.isEmpty()) updateCatalog(path);
    });
    help->addAction(ui("从 USGS 更新地名库","Update catalog from USGS"),this,[this]{updateCatalog();});

    // Share the command, shortcuts and enabled state with the corresponding menu.
    auto tool=[this](QAction *action,const QString &name,const QString &caption,std::optional<Glyph> glyph={}){
        auto *b=button(caption,[action]{action->trigger();},name);
        if (glyph) {
            b->setIcon(toolIcon(*glyph));
            b->setIconSize({18,18});
        }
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
    auto group=[](std::initializer_list<QWidget *> items) {
        auto *tools=row(items);
        tools->layout()->setSpacing(4);
        return tools;
    };
    fileTools=group({tool(open,"open",{},Glyph::Folder),tool(saveAction,"save",{},Glyph::Save),
                     divider(),tool(exportPngAction,"export","PNG",Glyph::Export),
                     tool(exportSvgAction,"exportSvgButton","SVG",Glyph::Export)});
    viewTools=group({tool(actual,"actualSize","1:1"),tool(fit,"fitWindow",{},Glyph::Fit),
                     tool(larger,"zoomIn","+"),tool(smaller,"zoomOut","−")});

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
    settingsTools=row({showLabels,showMask});
    settingsTools->layout()->setSpacing(16);
    view->addSeparator();
    for (auto *toggle:{showLabels,showMask}) {
        auto *action=view->addAction(toggle->text());
        action->setObjectName(toggle->objectName()+"Action");
        action->setCheckable(true);
        action->setChecked(toggle->isChecked());
        connect(action,&QAction::toggled,toggle,&QCheckBox::setChecked);
        connect(toggle,&QCheckBox::toggled,action,&QAction::setChecked);
        documentActions << action;
    }
    auto *tools=row({fileTools,divider(),viewTools,nullptr,settingsTools});
    tools->setObjectName("topBar");
    tools->setAttribute(Qt::WA_StyledBackground);
    tools->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    tools->layout()->setContentsMargins(10,4,14,4);
    view->addSeparator();
    showToolbar=view->addAction(ui("显示工具栏","Show toolbar"));
    showToolbar->setObjectName("showToolbar");
    showToolbar->setShortcut(QKeySequence("Ctrl+Alt+T"));
    showToolbar->setCheckable(true);
    showToolbar->setChecked(QSettings().value("showToolbar",true).toBool());
    connect(showToolbar,&QAction::toggled,tools,[this,tools](bool checked){
        tools->setVisible(checked && !project.image.isNull());
        QSettings().setValue("showToolbar",checked);
    });
    return tools;
}
} // namespace moon
