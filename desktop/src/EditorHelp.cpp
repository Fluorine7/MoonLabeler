// SPDX-License-Identifier: GPL-3.0-or-later
#include "EditorHelp.h"
#include "Project.h"
#include <QJsonDocument>
#include <QtWidgets>

namespace moon {
namespace {
const QString texturePath = QStringLiteral("moonlabeler/data/moon_albedo_2k.provenance.json");

QString key(const char *sequence) {
    return QKeySequence(QString::fromLatin1(sequence)).toString(QKeySequence::NativeText);
}

// Only the inline syntax used by our notices is needed. Escape the input first
// so even a replacement document cannot load images or inject raw HTML.
QString rich(QString text) {
    static const QRegularExpression bold(R"(\*\*([^*]+)\*\*)");
    static const QRegularExpression code(R"(`([^`]+)`)");
    static const QRegularExpression link(R"(\[([^\]]+)\]\(([^()\s]+)\))");
    return text.toHtmlEscaped().replace(bold,"<b>\\1</b>").replace(code,"<code>\\1</code>")
        .replace(link,"<a href=\"\\2\">\\1</a>");
}

QString section(const QString &heading, const QString &body) {
    return "<h2>" + rich(heading) + "</h2><p>" + rich(body) + "</p>";
}

QString notice(const QString &source) {
    QString html, paragraph;
    auto flush = [&] {
        if (!paragraph.isEmpty()) html += "<p>" + rich(paragraph) + "</p>";
        paragraph.clear();
    };
    for (const auto &raw : source.split('\n')) {
        const auto line = raw.trimmed();
        if (line.isEmpty()) {
            flush();
        } else if (line.startsWith('#')) {
            flush();
            html += "<h2>" + rich(line.section(' ',1)) + "</h2>";
        } else if (line.startsWith('|')) {
            // Stack the two columns of the contributor table on narrow screens.
            flush();
            const auto fields = line.split('|',Qt::SkipEmptyParts);
            if (fields.size()==2 && !fields.first().contains("Contributors") && !fields.first().contains("---"))
                html += section(fields.first().trimmed(),fields.last().trimmed());
        } else if (line.startsWith("- ")) {
            flush();
            html += "<p>• &nbsp;" + rich(line.mid(2)) + "</p>";
        } else {
            if (!paragraph.isEmpty()) paragraph += ' ';
            paragraph += line;
        }
    }
    flush();
    return html;
}

QString textureNotice() {
    QString html = "<h2><a name=\"texture\">" + ui("月面纹理来源记录","Lunar texture provenance") + "</a></h2>";
    try {
        const auto data = QJsonDocument::fromJson(readFile(resource("moon_albedo_2k.provenance.json"),65536)).object();
        if (data.isEmpty()) fail(ui("纹理来源记录格式无效。","Invalid texture provenance record."));
        const auto value = [&](const QString &k){ return data.value(k).toString().toHtmlEscaped(); };
        html += "<p>" + value("credit") + "</p><p>" + value("processing") + "</p>";
        auto link = [&](const QString &field, const QString &name) {
            return "<a href=\"" + value(field) + "\">" + name.toHtmlEscaped() + "</a>";
        };
        html += "<p>" + link("source_page","NASA SVS") + " &nbsp; · &nbsp; " +
                link("canonical",ui("原始图像","Original image")) + " &nbsp; · &nbsp; " +
                link("mirror",ui("重压缩副本","Recompressed copy")) + "</p>";
        html += "<p>" + ui("镜像版本","Mirror revision") + " &nbsp; " + value("mirror_commit") + "</p>";
    } catch (const std::exception &error) {
        html += "<p>" + QString::fromUtf8(error.what()).toHtmlEscaped() + "</p>";
    }
    return html;
}

class Guide final : public QDialog {
    QTabWidget *tabs = new QTabWidget;
    QHash<QString,int> documents;
public:
    Guide(QWidget *parent, const QString &name, const QString &title) : QDialog(parent) {
        setObjectName(name);
        setWindowTitle(title);
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowFlag(Qt::WindowContextHelpButtonHint,false);
        setStyleSheet(R"(
            QDialog { background:#171c23; }
            QTabWidget::pane { background:#1d242d; border:0; }
            QTabBar::tab { background:#171c23; color:#b8c3d1; padding:11px 13px;
                           border-bottom:2px solid #303945; }
            QTabBar::tab:selected { color:#f1ca87; border-color:#e9bc73; }
            QTabBar::tab:hover { color:white; }
            QTextBrowser { background:#1d242d; color:#e2e7ed; font-size:14px; border:0;
                           selection-background-color:#4b607a; selection-color:white; }
            QLabel { color:#b1bece; font-size:12px; }
            QPushButton { min-width:65px; }
        )");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(0);
        tabs->setObjectName(name + "Tabs");
        tabs->setDocumentMode(true);
        tabs->tabBar()->setDrawBase(false);
        tabs->setUsesScrollButtons(true);
        tabs->setElideMode(Qt::ElideNone);
        layout->addWidget(tabs,1);
        auto *footer = new QHBoxLayout;
        footer->setContentsMargins(20,10,16,10);
        auto *version = new QLabel(ui("版本 ","Version ") + QCoreApplication::applicationVersion() +
                                   "    ·    Qt " + QString::fromLatin1(qVersion()));
        version->setObjectName(name + "Version");
        version->setTextFormat(Qt::PlainText);
        version->setWordWrap(true);
        version->setTextInteractionFlags(Qt::TextSelectableByMouse);
        footer->addWidget(version,1);
        auto *done = new QPushButton(ui("关闭","Close"));
        done->setObjectName(name + "Close");
        connect(done,&QPushButton::clicked,this,&QDialog::accept);
        footer->addWidget(done);
        layout->addLayout(footer);
        resize(QSize(660,570).boundedTo(screen()->availableGeometry().size()-QSize(40,80)));
    }

    QTextBrowser *page(const QString &name, const QString &title, const QString &html) {
        auto *view = new QTextBrowser;
        view->setObjectName(name);
        view->setOpenExternalLinks(false);
        view->setOpenLinks(false);
        view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        view->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        view->document()->setDocumentMargin(20);
        view->document()->setDefaultStyleSheet(R"(
            h2 { font-size:16px; font-weight:600; color:#f2cb8e; margin:15px 0 5px; }
            p { line-height:145%; margin:0 0 12px; }
            b { color:#fff0d6; }
            a { color:#8fcdfc; text-decoration:underline; }
            code { color:#cfdeef; }
        )");
        view->setHtml(html);
        tabs->addTab(view,title);
        if (tabs->count()==1) view->setFocus(Qt::OtherFocusReason);
        connect(view,&QTextBrowser::anchorClicked,this,[this](const QUrl &url) {
            if (!url.isValid()) return;
            if ((url.scheme()=="https" || url.scheme()=="http") && !url.host().isEmpty()) {
                QDesktopServices::openUrl(url);
                return;
            }
            // Relative references can only switch to a page already in this dialog.
            const int index=documents.value(url.toString(),-1);
            if (index<0) return;
            tabs->setCurrentIndex(index);
            auto *target = qobject_cast<QTextBrowser *>(tabs->widget(index));
            if (url.toString()==texturePath) target->scrollToAnchor("texture");
            else target->verticalScrollBar()->setValue(0);
        });
        return view;
    }

    void document(const QString &name, const QString &title, const QString &file) {
        auto *view = page(name,title,{});
        documents.insert(file,tabs->indexOf(view));
        if (file=="DATA_SOURCES.md") documents.insert(texturePath,tabs->indexOf(view));
        try {
            const auto text = QString::fromUtf8(readFile(resource(file),2*1024*1024));
            if (file=="LICENSE") {
                view->setPlainText(text);
                return;
            }
            QString intro;
            if (file=="DATA_SOURCES.md" || file=="ACKNOWLEDGEMENTS.md")
                intro = "<p>" + rich(ui(
                    "这份资料涵盖 MoonLabeler 的多个版本。当前桌面版使用的组件见[第三方声明](THIRD_PARTY_NOTICES.md)。",
                    "These notes cover multiple MoonLabeler editions. See [third-party notices](THIRD_PARTY_NOTICES.md) for components used by this desktop app.")) + "</p>";
            auto html = intro + notice(text);
            if (file=="DATA_SOURCES.md") html += textureNotice();
            view->setHtml(html);
        } catch (const std::exception &error) {
            view->setPlainText(ui("无法读取随包文件 %1。","Unable to read bundled file %1.").arg(file)
                               + "\n" + QString::fromUtf8(error.what()));
        }
    }
};

bool showExisting(QWidget *parent, const QString &name) {
    if (auto *dialog=parent->findChild<QDialog *>(name,Qt::FindDirectChildrenOnly)) {
        // A closed WA_DeleteOnClose dialog can still await deferred deletion.
        if (dialog->isHidden()) {
            dialog->setObjectName({});
            return false;
        }
        if (dialog->isMinimized()) dialog->showNormal();
        dialog->raise();
        dialog->activateWindow();
        return true;
    }
    return false;
}

QString start() {
    return section(ui("打开照片或工程","Open a photo or project"),ui(
        "在欢迎页点击“打开…”或按 %1 选择月面照片或 .moonlabel 工程。点击“打开示例”可试用缩放、拖动和编辑标签。点击“适合窗口”可重新查看全图。",
        "Choose Open… on the welcome screen or press %1 to select a lunar photo or a .moonlabel project. Choose Open example to try zooming, panning and editing labels. Click Fit to window to see the whole photo again.").arg(key("Ctrl+O")))
    + section(ui("核对拍摄时间","Check the capture time"),ui(
        "在“校准”页填写日期，展开“具体时间”可改时、分、秒。初始时间为 15:00 UTC。普通新照片沿用上次的时间，工程和带 WinJUPOS 时间的文件名会提供自己的时间。",
        "On Calibrate, enter the date and expand Time to change hours, minutes and seconds. The initial time is 15:00 UTC. New photos reuse the last time unless a project or WinJUPOS filename supplies one."))
    + section(ui("输入当地时间","Enter a local time"),ui(
        "北京时间减 8 小时为 UTC，凌晨拍摄时留意日期。也可以粘贴 2026-08-31T21:37:42+08:00，程序会换算为 UTC。没有时区的输入按 UTC 处理。回车确认，Esc 还原未提交的修改。",
        "Paste a timestamp with its offset, such as 2026-08-31T21:37:42+08:00, to convert it to UTC. Times without an offset are read as UTC. Press Return to confirm or Esc to restore the previous value."))
    + section(ui("自动识别并标注","Recognize and annotate"),ui(
        "核对拍摄方式。需要按拍摄地点计算时，输入纬度和经度，北纬、东经为正。点击“自动识别并标注”，在照片的不同区域核对地名。更改拍摄条件后请重新配准。",
        "Check the capture mode. To use an observing location, enter latitude and longitude with north and east positive. Click Recognize and annotate, then check names in several parts of the photo. Register again after changing the capture conditions."))
    + section(ui("保存和分享","Save and share"),ui(
        "保存工程可继续编辑。移动工程时，请带上原照片和自选高程文件。PNG 保留照片像素尺寸并使用 sRGB。SVG 中的文字和图线可编辑，照片、着色和示意图以图像嵌入。",
        "Save a project to keep editing. Keep the original photo and any custom elevation files with it. PNG preserves the photo’s pixel dimensions in sRGB. SVG keeps text and linework editable and embeds the photo, shading and overview as images."));
}

QString calibration() {
    return section(ui("排除干扰区域","Mask distractions"),ui(
        "在“校准”页展开蒙版，用画笔或多边形遮住插图、文字等干扰。双击或回车闭合多边形，退格删除顶点。工具栏的“显示蒙版”只控制预览。修改蒙版后请重新识别，导出图不含蒙版。",
        "On Calibrate, use the exclusion mask brush or polygon to cover inserts and text. Double-click or press Return to close a polygon. Backspace removes a vertex. Show mask on the toolbar only changes the preview. Run recognition again after editing the mask. Exports omit it."))
    + section(ui("辅助找坑","Crater detection"),ui(
        "自动识别失败时，展开“辅助找坑”，点击“检测候选坑”或“框选找坑”。选中候选，必要时重选中心。搜索环形山名称，回车选择首项，再确认加入参考点。请排除阴影和山脊造成的误检。",
        "If recognition fails, open Crater detection and choose Find craters or Select area. Select a candidate and repick its center if needed. Search for a crater name, press Return for the first result, then confirm the point. Check for false detections on shadows and ridges."))
    + section(ui("用参考点辅助自动识别","Recognize using confirmed points"),ui(
        "确认一两个已知点后，点击“用参考点辅助自动识别”。程序会搜索附近地形，匹配通过验证后生成标注。顶部的自动识别也会优先使用已确认的点。",
        "After confirming one or two points, choose Recognize using confirmed points. MoonLabeler searches nearby terrain and labels the photo after validation. The main recognition button also uses confirmed points."))
    + section(ui("参考点校准","Control points"),ui(
        "按 %1 搜索地名或别名，月溪、山脉也可在这里选择。双击结果，或用 ↑ ↓ 选择后按回车，再点照片中同一地形。环形山请选择完整坑缘的中心，避开亮斑和阴影中心。取点后可直接输入下一个地名。",
        "Press %1 to search for names or aliases, including rilles and mountain ranges. Double-click a result or use ↑ ↓ and Return, then click the feature in the photo. For a crater, mark the center of its full rim. Avoid bright spots and shadow centers. Type the next name to continue.").arg(key("Ctrl+F")))
    + section(ui("核对参考点","Review the fit"),ui(
        "选取 3–6 个分散、不共线的点，再点击“按参考点手动校准”。仅用两点时须指定镜像方向，也无法独立检验误差。请核对橙色行，双击可重选中心，取消勾选可停用。修改后请重新校准。",
        "Choose 3–6 well-spaced points off a single line, then click Calibrate from points. With only two points you must specify the mirror orientation and cannot independently check the fit. Review orange rows. Double-click to repick a center or uncheck to disable it, then recalibrate."));
}

QString labels() {
#ifdef Q_OS_MACOS
    const QString modifier = "⌘";
#else
    const QString modifier = "Ctrl";
#endif
    return section(ui("选择标注内容","Choose what to label"),ui(
        "在“标注”页设置地形类别、大小和地名语言。地名语言可以与界面语言不同。出现待应用的设置时，点击“重新生成标注”。字号按照片短边计算，按视直径分三档，字号递减设为 0 可统一字号。",
        "In Annotate, choose feature types, sizes and the label language independently of the interface language. Click Regenerate labels to apply pending settings. Sizes scale with the shorter side of the photo and use three apparent-diameter tiers. Set Size step to 0 for a single size."))
    + section(ui("移动、改名和隐藏","Move, rename and hide"),ui(
        "按住 %1 拖动标签、图例或示意图。双击标签修改文字，单击选中后按退格键隐藏。工具栏的“显示标注”仅控制预览，导出仍包含已启用的标签。",
        "Hold %1 and drag a label, legend or overview to move it. Double-click a label to edit its text. Click once and press Backspace to hide it. Show labels on the toolbar only affects the preview. Exports still include enabled labels.").arg(modifier))
    + section(ui("恢复排版","Restore the layout"),ui(
        "“重新自动排布标签”只重置手工位置，保留改名和隐藏状态。“重置手工编辑”会一并清除这些改动。两项都可以撤销。",
        "Reset label positions keeps renamed and hidden labels. Reset manual edits also clears those changes. Both actions can be undone."))
    + section(ui("地形介绍","Feature details"),ui(
        "点击“地形介绍”，再点照片上的地名。按 Esc 退出。也可右键点击地名，或从标签列表查看。介绍支持离线阅读，点击来源链接才会打开网页。",
        "Choose Feature details and click a name on the photo. Press Esc to exit. You can also right-click a name or use the label list. Details are available offline. Select a source link to open its web page."))
    + section(ui("地图和受光范围","Map layers and illumination"),ui(
        "高程着色、等高线和经纬网可只覆盖受光区域。地名与地图独立开关，共用按照片亮度估计的阈值。调高阈值会缩小受光范围，拖动时标签位置不变。可随时恢复自动值。",
        "Elevation shading, contours and the grid can be limited to illuminated areas. Labels and map layers have separate switches and share a brightness threshold estimated from the photo. Raise it to shrink the illuminated area. Labels stay in place. Restore the automatic value at any time."));
}

QString references() {
    return section(ui("影像匹配","Image matching"),ui(
        "在“参考”页选择已校准的本地参考工程。两张照片的拍摄时间差应在一小时以内。NASA 同时刻影像适用于 2026 年的地心视角，首次获取需要联网。高倍局部照片可能缺少可匹配的细节。",
        "On Reference, choose a calibrated local project taken within an hour of your photo. NASA hourly images use a geocentric view for 2026 and require internet access on first use. A close-up may lack enough common detail to match."))
    + section(ui("DEM 模拟","DEM simulation"),ui(
        "无需打开照片即可模拟月面光照。输入时间和地点，搜索区域中心，设置视野宽度。展开光照设置可选模型、提亮程度和地形投影。生成后可缩放、平移，保存 PNG 和参考工程，或匹配当前照片。",
        "You can simulate lunar lighting without opening a photo. Enter the time and optional location, find a feature and set the field width. Expand the lighting settings to choose the model, gamma and terrain shadows. Zoom or pan the result, save a PNG and project, or match the current photo."))
    + section(ui("选择高程数据","Choose elevation data"),ui(
        "内置 LOLA 数字高程模型在赤道附近约每 1.9 km 采样一次。匹配要求视野宽度至少覆盖 64 个采样间隔。细节不足时，请扩大视野或导入更精细的 LBL / IMG 或 NPZ 数据。增大输出图像无法补充地形细节。",
        "The bundled LOLA digital elevation model samples about every 1.9 km at the equator. Matching needs at least 64 sample intervals across the field. Widen the field or import a finer LBL / IMG pair or NPZ file. Increasing the output size cannot add terrain detail."))
    + section(ui("如何判断结果","Interpret the result"),ui(
        "区域模拟采用球面投影和坡度光照，未加入反照率纹理，近月缘时不适用。坑缘圈可能偏离实际边缘。拟合残差 RMS 只反映匹配点的一致性，请用其他已知地形核对位置。",
        "Regional simulations use spherical projection and slope lighting without albedo texture. Avoid regions near the lunar limb. Crater outlines can differ from the actual rims. RMS residuals measure consistency among matched points. Verify positions against other known features."))
    + section(ui("离线使用与数据更新","Offline use and data updates"),ui(
        "JPL DE421 星历、基础高程和地名库已内置，照片在本机处理。可从“帮助”菜单在线更新 USGS 地名库，或导入本地 ZIP 和旧版 catalog.json。来源和许可见“关于 MoonLabeler”。",
        "JPL DE421 ephemerides, basic elevation and the name catalog are bundled. Photos are processed locally. Use Help to update from USGS or import a local ZIP or legacy catalog.json. See About MoonLabeler for sources and licenses."));
}

QString shortcuts() {
    auto command=[](const QString &shortcut, const QString &description) {
        return "<p><b>" + shortcut.toHtmlEscaped() + "</b> &nbsp; · &nbsp; " + description.toHtmlEscaped() + "</p>";
    };
    QStringList redo;
    for (const auto &binding : QKeySequence::keyBindings(QKeySequence::Redo))
        redo << binding.toString(QKeySequence::NativeText);
    return section(ui("画布和参数","Canvas and controls"),ui(
        "滚轮或触控板缩放画布，拖动平移。取点或绘制蒙版时，可按住空格拖动。滚动列表或参数面板不会改值。用键盘、加减按钮、滑块或下拉菜单修改参数。",
        "Zoom with the wheel or trackpad and drag to pan. Hold Space and drag while picking points or editing a mask. Scrolling lists and settings leaves parameters unchanged. Use the keyboard, step buttons, sliders or drop-down menus to edit values."))
    + command(key("Ctrl+O"),ui("打开照片或工程","Open photo or project"))
    + command(key("Ctrl+Shift+O"),ui("打开时只列出工程文件","Show only project files in the Open dialog"))
    + command(key("Ctrl+S"),ui("保存工程","Save project"))
    + command(key("Ctrl+E"),ui("导出 PNG","Export PNG"))
    + command(key("Ctrl+Shift+E"),ui("导出 SVG","Export SVG"))
    + command(key("Ctrl+F"),ui("搜索参考点","Find a control point"))
    + command(key("Ctrl++")+" / "+key("Ctrl+="),ui("放大","Zoom in"))
    + command(key("Ctrl+-"),ui("缩小","Zoom out"))
    + command(key("Ctrl+0"),ui("适合窗口","Fit to window"))
    + command(key("Ctrl+1"),ui("原始大小","Actual size"))
    + command(key("Ctrl+Alt+T"),ui("载入照片后显示或隐藏工具栏","Show or hide the toolbar with a photo open"))
    + command(key("Ctrl+Z"),ui("撤销","Undo"))
    + command(redo.join(" / "),ui("重做","Redo"))
    + command(key("Ctrl+Shift+L"),ui("选择界面语言","Choose interface language"))
    + command("F1",ui("使用说明","Using MoonLabeler"))
    + command("Esc",ui("取消取点、退出点选或取消当前操作","Cancel picking, leave inspection or cancel the current action"));
}

QString credits() {
    // The author's pen name is a proper name. Do not convert its characters.
    return section(ui("版权与许可","Copyright and license"),ui(
        "© 2026 [Fluorine Zhu](https://github.com/Fluorine7)（%1）。[项目源码](https://github.com/Fluorine7/MoonLabeler)采用 [GNU GPL v3.0 或更新版本](LICENSE)许可。Windows 和 macOS 桌面版使用 C++ 与 Qt 6。",
        "© 2026 [Fluorine Zhu](https://github.com/Fluorine7) (%1). The [source code](https://github.com/Fluorine7/MoonLabeler) is licensed under [GNU GPL v3.0 or later](LICENSE). The Windows and macOS desktop app uses C++ and Qt 6.").arg("正七价的氟离子"))
    + section(ui("方法与贡献","Methods and contributors"),ui(
        "致敬 Jim Mosher 和 Henrik Bondo 创建的 Lunar Terminator Visualization Tool。MoonLabeler 参考了其中的[地形点校准](https://github.com/pavolgaj/ltvt/wiki/User-Photo-Calibration-Window)与 [DEM 光照](https://github.com/pavolgaj/ltvt/wiki/DEM-Options)方法，并独立实现。",
        "Jim Mosher and Henrik Bondo created the Lunar Terminator Visualization Tool. Its approaches to [control-point calibration](https://github.com/pavolgaj/ltvt/wiki/User-Photo-Calibration-Window) and [DEM lighting](https://github.com/pavolgaj/ltvt/wiki/DEM-Options) inspired MoonLabeler’s independent implementation."))
    + "<p>" + rich(ui(
        "感谢樊仕达（[10deg](https://github.com/10deg/tsukikage)）提供 moonlib 代码参考、LPND 中文地名和地貌轮廓资料。",
        "Thanks to 樊仕达 (Fan Shida, [10deg](https://github.com/10deg/tsukikage)) for moonlib code references, LPND Chinese names and landform outlines.")) + "</p>"
    + "<p>" + rich(ui(
        "感谢蔡明翰（[Evan Tsai](https://www.facebook.com/mjrt.mj)）贡献繁体中文支持并修复 Windows 问题，感谢 [sothic](https://github.com/sothic) 贡献工具栏缩放、原始大小按钮和快捷键。",
        "蔡明翰 ([Evan Tsai](https://www.facebook.com/mjrt.mj)) contributed Traditional Chinese support and Windows fixes. [sothic](https://github.com/sothic) contributed toolbar zoom controls, the actual-size button and keyboard shortcuts.")) + "</p>"
    + "<p>" + rich(ui(
        "候选坑检测改编自 Ram Maruboina 的 [Lunar Crater Detector](https://github.com/rammaruboina-rgb/lunar-crater-detector)（MIT）。",
        "Crater-candidate detection is adapted from Ram Maruboina’s [Lunar Crater Detector](https://github.com/rammaruboina-rgb/lunar-crater-detector) (MIT).")) + "</p>"
    + section(ui("月面数据","Lunar data"),ui(
        "地名来自 USGS / IAU，中文译名优先采用 LPND，其他来源单独记录。高程来自 LRO / LOLA，星历采用 JPL DE421，着陆点坐标来自 NASA NSSDCA / LROC。详见[完整致谢](ACKNOWLEDGEMENTS.md)、[数据来源](DATA_SOURCES.md)和[第三方声明](THIRD_PARTY_NOTICES.md)。",
        "Feature names come from USGS / IAU. Chinese names favor LPND with other sources recorded separately. Elevation comes from LRO / LOLA, ephemerides from JPL DE421 and landing coordinates from NASA NSSDCA / LROC. See [full credits](ACKNOWLEDGEMENTS.md), [data sources](DATA_SOURCES.md) and [third-party notices](THIRD_PARTY_NOTICES.md)."));
}
} // namespace

void showEditorHelp(QWidget *parent) {
    if (showExisting(parent,"editorHelp")) return;
    auto *dialog = new Guide(parent,"editorHelp",ui("使用 MoonLabeler","Using MoonLabeler"));
    dialog->page("editorHelpStart",ui("入门","Start"),start());
    dialog->page("editorHelpCalibration",ui("校准","Calibration"),calibration());
    dialog->page("editorHelpLabels",ui("标注","Labels"),labels());
    dialog->page("editorHelpReference",ui("参考","References"),references());
    dialog->page("editorHelpShortcuts",ui("快捷键","Shortcuts"),shortcuts());
    dialog->show();
}

void showEditorCredits(QWidget *parent) {
    if (showExisting(parent,"editorCredits")) return;
    auto *dialog = new Guide(parent,"editorCredits",ui("关于 MoonLabeler","About MoonLabeler"));
    dialog->page("editorCreditsOverview",ui("关于","About"),credits());
    dialog->document("editorAcknowledgements",ui("完整致谢","Full credits"),"ACKNOWLEDGEMENTS.md");
    dialog->document("editorDataSources",ui("数据来源","Data sources"),"DATA_SOURCES.md");
    dialog->document("editorThirdParty",ui("第三方声明","Third-party notices"),"THIRD_PARTY_NOTICES.md");
    dialog->document("editorLicense","GPL","LICENSE");
    dialog->show();
}
} // namespace moon
