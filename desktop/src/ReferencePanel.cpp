// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "CaptureTime.h"
#include "TerrainCompute.h"
#include <QtWidgets>

namespace moon {
namespace {
QJsonObject settings(const Project &p) {
    return p.json.value("terrain").toObject().value("settings").toObject();
}

QString demPath(const Project &p) {
    return p.json.value("terrain").toObject().value("dem_path").toString();
}

QDir outputFolder(const Project &p) {
    if (!p.filePath.isEmpty()) return QFileInfo(p.filePath).absoluteDir();
    if (p.imagePath.isEmpty() || p.imagePath == resource("synthetic-moon.png")) return QDir::home();
    return QFileInfo(p.imagePath).absoluteDir();
}

// Reuse the photo canvas so zoom, trackpad and drag gestures are consistent.
// The dialog owns its render state, independently of subsequent project edits.
class ReferenceViewer final : public QDialog {
public:
    explicit ReferenceViewer(const QImage &image, QWidget *parent) : QDialog(parent) {
        setObjectName("referenceViewer");
        setAttribute(Qt::WA_DeleteOnClose);
        setProperty("imageKey", image.cacheKey());
        setStyleSheet("QDialog#referenceViewer { background:#1d242d; }");
        display.image = image;
        scene.refresh(display);
        view = new Canvas(this);
        view->setObjectName("referenceCanvas");
        view->setAcceptDrops(false);
        view->setDocument(&display, &scene);
        view->setShowLabels(false);
        connect(view, &Canvas::cancelled, this, &QDialog::close);
    }

    Canvas *view;
private:
    Project display;
    Scene scene;
};
} // namespace

QWidget *Window::referencePanel() {
    QVBoxLayout *layout, *images;
    auto *panel = new QTabWidget;
    panel->setObjectName("referenceTabs");
    panel->setDocumentMode(true);
    panel->tabBar()->setDrawBase(false);
    panel->setStyleSheet("QTabBar::tab { padding:7px 12px; }");
    panel->addTab(page(images), ui("影像匹配","Image matching"));
    panel->addTab(page(layout), ui("DEM 模拟","DEM simulation"));
    auto *local = button(ui("用本地参考工程配准","Match a local project"), [this] {
        if (!commitCaptureTime()) return;
        const auto file = QFileDialog::getOpenFileName(this,
            ui("选择已校准参考工程","Select a registered project"), outputFolder(project).absolutePath(),
            "MoonLabeler (*.moonlabel)");
        if (file.isEmpty()) return;
        run(ui("正在匹配本地参考照片…","Matching the local reference…"),
            [file](const Project &photo, MNTask *task) {
                Result result;
                result.reference = localReference(photo, file, task);
                result.match = true;
                return result;
            });
    }, "localReference");
    auto *nasa = button(ui("用 NASA 同时刻影像配准","Match the hourly NASA frame"), [this] {
        if (!commitCaptureTime()) return;
        const auto observer = project.json.value("observer").toObject();
        if (observer.value("latitude").isDouble() || observer.value("longitude").isDouble())
            fail(ui("NASA 参考使用地心视角。请取消“使用拍摄地点”，或用地形参考点做站心配准。",
                    "NASA uses a geocentric view. Disable the observing location or use control points."));
        run(ui("下载 NASA 同时刻影像并匹配…","Loading and matching the hourly NASA frame…"),
            [this](const Project &photo, MNTask *task) {
                Result result;
                try {
                    auto frame = nasaReference(photo, task);
                    result.solution = matchReference(photo, frame, task, &catalog);
                    result.reference = std::move(frame);
                } catch (const std::exception &error) {
                    result.accept = [this, message = QString::fromUtf8(error.what())] {
                        showCandidates();
                        showError(message + "\n\n" + ui("NASA 配准失败，可检测候选坑并手动校准。",
                            "NASA registration failed. Find candidate craters and calibrate manually."));
                    };
                }
                return result;
            });
    }, "nasaReference");
    nasa->setToolTip(ui("高倍局部照片可能因 NASA 参考细节不足而无法匹配。",
                        "The hourly image may lack enough detail to match a close-up."));
    images->addWidget(nasa);
    images->addWidget(note(ui("NASA 参考使用 2026 年的地心视角。首次获取影像需要联网。",
                             "NASA frames use the 2026 geocentric view. New frames require internet access.")));
    images->addWidget(local);
    images->addWidget(note(ui("请选择已校准的工程，拍摄时间与当前照片相差不超过一小时。",
                             "Choose a calibrated project taken within an hour of the current photo.")));
    auto *capture = note({});
    capture->setObjectName("referenceCapture");
    images->addWidget(capture);
    images->addWidget(button(ui("检查拍摄时间和地点","Review capture time and location"),
                             [this] { tabs->setCurrentIndex(0); }, "referenceReviewCapture"));
    images->addStretch();

    // With a photograph open, the calibration panel owns these fields. With
    // no document the same values drive a standalone terrain simulation.
    auto *standalone = new QWidget;
    auto *observing = new QVBoxLayout(standalone);
    observing->setContentsMargins(0,0,0,0);
    observing->addWidget(note(ui("无需打开照片即可生成并保存地形模拟图和参考工程。",
                                 "Render and save a simulated image and project without opening a photo.")));
    simulationTime=new CaptureTime("terrainUtc",ui("模拟日期","Date"));
    observing->addWidget(simulationTime);
    auto *utc=simulationTime->utc;
    auto *location = panelCheckBox(ui("使用观测地点","Use observer location"));
    location->setObjectName("terrainObserver");
    observing->addWidget(location);
    auto coordinate = [&](const QString &key, double limit) {
        auto *spin = new QDoubleSpinBox;
        spin->setObjectName(key);
        spin->setDecimals(5);
        spin->setRange(-limit, limit);
        spin->setKeyboardTracking(false);
        spin->setSuffix("°");
        return spin;
    };
    auto *lat = coordinate("terrainLatitude",90), *lon = coordinate("terrainLongitude",180);
    auto *site = row({new QLabel(ui("纬度","Lat")), lat, new QLabel(ui("经度","Lon")), lon});
    site->setToolTip(ui("北纬和东经为正。","Use positive values for north and east."));
    observing->addWidget(site);
    layout->addWidget(standalone);
    if (project.image.isNull() && !project.json.contains("utc")) {
        project.json["utc"] = QDateTime(QDateTime::currentDateTimeUtc().date(), QTime(15,0), QTimeZone::UTC)
                                  .toString(Qt::ISODate);
        saved = project.json;
    }
    onSync([this, standalone, panel, capture, utc, location, site, lat, lon] {
        const bool photo = !project.image.isNull();
        if (panel->isTabEnabled(0) != photo) {
            panel->setTabEnabled(0, photo);
            panel->setCurrentIndex(photo ? 0 : 1);
        }
        standalone->setVisible(!photo);
        const auto observer = project.json.value("observer").toObject();
        const auto time = QDateTime::fromString(project.json.value("utc").toString(), Qt::ISODate).toUTC();
        if (photo) {
            auto where = ui("地心","Geocentric");
            if (observer.value("latitude").isDouble())
                where = QString("%1°, %2°").arg(observer.value("latitude").toDouble(), 0, 'f', 5)
                                            .arg(observer.value("longitude").toDouble(), 0, 'f', 5);
            capture->setText(time.toString("yyyy-MM-dd HH:mm:ss") + " UTC  ·  " + where);
            return;
        }
        utc->setDateTime(time);
        location->setChecked(observer.value("latitude").isDouble());
        site->setVisible(location->isChecked());
        if (location->isChecked()) {
            lat->setValue(observer.value("latitude").toDouble());
            lon->setValue(observer.value("longitude").toDouble());
        }
    });
    auto observe = [this, location, lat, lon] {
        if (syncing || task || !project.image.isNull()) return;
        const bool use = location->isChecked();
        const auto time = simulationTime->iso();
        const QJsonObject observer{
            {"latitude", use ? QJsonValue(lat->value()) : QJsonValue(QJsonValue::Null)},
            {"longitude", use ? QJsonValue(lon->value()) : QJsonValue(QJsonValue::Null)}
        };
        if (project.json.value("utc") == time && project.json.value("observer") == observer) return;
        project.json["utc"] = time;
        project.json["observer"] = observer;
        project.json["geometry"] = QJsonValue::Null;
        saved = project.json;
        sync();
    };
    connect(utc, &QDateTimeEdit::dateTimeChanged, this, observe);
    connect(location, &QCheckBox::toggled, this, observe);
    for (auto *coordinate : {lat, lon}) connect(coordinate, &QDoubleSpinBox::valueChanged, this, observe);

    auto *source = note({});
    source->setObjectName("terrainSource");
    auto *loadDem = button(ui("导入高程","Import DEM"), [this] {
        const auto folder = demPath(project).isEmpty() ? outputFolder(project) : QFileInfo(demPath(project)).absoluteDir();
        const auto path = QFileDialog::getOpenFileName(this, ui("选择月面高程","Choose a lunar DEM"),
            folder.absolutePath(), "LOLA (*.lbl *.LBL *.img *.IMG *.npz *.NPZ)");
        if (!path.isEmpty()) importElevation(path);
    }, "importDEM");
    loadDem->setToolTip(ui("支持 LOLA 柱面高程数据 LBL / IMG 和 NPZ 文件。",
                          "Select a LOLA cylindrical DEM in LBL / IMG or NPZ format."));
    auto *builtin = button(ui("使用内置 LOLA","Use bundled LOLA"), [this] {
        importElevation({});
    }, "builtinDEM");
    layout->addWidget(source);
    layout->addWidget(row({loadDem, builtin}));
    region = finder();
    region->setObjectName("terrainCenter");
    field(layout, ui("区域中心","Center"), region);
    connect(region, &QComboBox::activated, this, [this](int) {
        if (!syncing && !selectedName(region).isEmpty())
            setTerrain("center_id", selectedName(region));
    });
    connect(region->lineEdit(), &QLineEdit::textEdited, this, [this] {
        // Keep the user's search draft across unrelated parameter edits.
        region->lineEdit()->setModified(true);
        if (reference && reference->isTerrain()) {
            reference.reset();
            referenceInputs = {};
            refreshReference();
        }
    });
    auto chooseFirst = [this] {
        if (region->currentIndex() < 0 && region->count() && !region->currentText().trimmed().isEmpty())
            region->setCurrentIndex(0);
    };
    connect(region->lineEdit(), &QLineEdit::editingFinished, this, [this, chooseFirst] {
        if (syncing || task || region->currentIndex() >= 0 || region->completer()->popup()->isVisible()) return;
        chooseFirst();
        if (!selectedName(region).isEmpty()) setTerrain("center_id", selectedName(region));
    });
    auto *width = new QDoubleSpinBox;
    width->setRange(10, 2000);
    width->setDecimals(2);
    width->setSuffix(" km");
    width->setKeyboardTracking(false);
    width->setObjectName("terrainWidth");
    field(layout, ui("视野宽度","Field width"), width);
    connect(width, &QDoubleSpinBox::valueChanged, this, [this](double v) { setTerrain("width_km", v); });
    auto *lighting = section(layout, ui("图像尺寸与光照","Image size and lighting"));
    auto *size = new QSpinBox;
    size->setObjectName("terrainSize");
    size->setRange(128, 1536);
    size->setSingleStep(128);
    size->setSuffix(" px");
    size->setKeyboardTracking(false);
    auto *presets = new QToolButton;
    presets->setObjectName("terrainSizePresets");
    presets->setText(ui("常用","Presets"));
    presets->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(presets);
    for (const int pixels : {512, 768, 1024, 1536})
        menu->addAction(QString::number(pixels) + " px", size, [size, pixels] { size->setValue(pixels); });
    presets->setMenu(menu);
    field(lighting, ui("图像边长","Side length"), row({size, presets}));
    connect(size, &QSpinBox::valueChanged, this, [this](int v) { setTerrain("size", v); });
    auto *model = selector({{"Lommel-Seeliger","Lommel-Seeliger"},{"Lambert","Lambert"}},
        [this] { return settings(project).value("model").toString("Lommel-Seeliger"); },
        [this](const QVariant &v) { setTerrain("model", v.toString()); });
    model->setObjectName("terrainModel");
    field(lighting, ui("光照模型","Lighting"), model);
    auto *gamma = new QDoubleSpinBox;
    gamma->setObjectName("terrainGamma");
    gamma->setRange(.3, 4.);
    gamma->setSingleStep(.1);
    gamma->setKeyboardTracking(false);
    field(lighting, ui("提亮 Gamma","Gamma"), gamma);
    connect(gamma, &QDoubleSpinBox::valueChanged, this, [this](double v) { setTerrain("gamma", v); });
    auto *shadows = toggle(ui("计算地形投影","Cast terrain shadows"),
        [this] { return settings(project).value("shadows").toBool(true); },
        [this](bool v) { setTerrain("shadows", v); });
    shadows->setObjectName("terrainShadows");
    lighting->addWidget(shadows);

    onSync([this, source, builtin, width, size, gamma, imageKey=qint64{}, center=QString{}]() mutable {
        const auto path = demPath(project);
        const QFileInfo file(path);
        if (path.isEmpty()) source->setText(ui("内置 LOLA · 赤道采样间隔约 1.895 km","Bundled LOLA · 1.895 km equatorial spacing"));
        else if (file.isFile()) {
            auto label = file.fileName();
            const auto *dem = project.importedDem && project.importedDemPath == path ? project.importedDem.get()
                              : project.camera ? &scene.map.elevation() : nullptr;
            if (dem) label += ui(" · 赤道采样约 %1 km", " · %1 km equatorial spacing")
                                  .arg(dem->resolutionKm(), 0, 'f', 3);
            source->setText(label);
        } else source->setText(ui("找不到高程文件，请重新选择。","DEM missing. Select another file.") + "  " + file.fileName());
        source->setToolTip(path);
        builtin->setEnabled(!path.isEmpty());
        const auto parameters = settings(project);
        width->setValue(parameters.value("width_km").toDouble(300));
        size->setValue(parameters.value("size").toInt(768));
        gamma->setValue(parameters.value("gamma").toDouble(1.6));
        const auto id = parameters.value("center_id").toString("380"); // Aristarchus
        const bool sameCenter = imageKey == project.image.cacheKey() && center == id;
        imageKey = project.image.cacheKey();
        center = id;
        if (sameCenter && region->currentIndex() < 0 && region->lineEdit()->isModified()) return;
        if (region->currentData().toString() == id) return;
        const QSignalBlocker block(region);
        region->clear();
        if (const auto *feature = catalog.find(id)) {
            region->addItem(feature->display(language == "zh_TW" ? "双语（繁体）" : "双语"), id);
            region->setCurrentIndex(0);
        }
    });
    auto *render = button(ui("生成模拟图","Render terrain"), [this, chooseFirst] {
        if (!commitCaptureTime()) return;
        chooseFirst();
        const auto id = selectedName(region);
        if (id.isEmpty()) fail(ui("请搜索并选择模拟区域。", "Choose a feature to center the simulation."));
        setTerrain("center_id", id);
        run(ui("生成模拟图…","Rendering terrain…"), [this](const Project &photo, MNTask *task) {
            Result result;
            result.reference = terrainReference(photo, catalog, task);
            return result;
        });
    }, "primary");
    render->setToolTip(ui("球面投影与坡度光照模拟。增大输出尺寸不会增加地形细节。",
                          "Spherical projection and slope lighting. A larger image cannot add terrain detail."));
    layout->addWidget(render);
    layout->addWidget(note(ui("近月缘区域不适用。高倍照片请导入更高分辨率的 DEM。",
                              "Avoid the lunar limb. For close-ups, import a higher resolution DEM.")));

    auto *output = new QWidget;
    output->setObjectName("referenceOutput");
    auto *box = new QVBoxLayout(output);
    box->setContentsMargins(0, 0, 0, 0);
    preview = new QLabel;
    preview->setObjectName("referenceImage");
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    preview->setAlignment(Qt::AlignCenter);
    referenceStatus = note({});
    referenceStatus->setObjectName("referenceStatus");
    auto *enlarge = button(ui("放大预览","Open preview"), [this] { previewReference(); }, "openReferencePreview");
    auto *match = button(ui("匹配照片","Match photo"), [this] {
        if (!commitCaptureTime() || !reference) return;
        run(ui("匹配参考图…","Matching the reference…"), [ref = *reference](const Project &, MNTask *) {
            Result result;
            result.reference = ref;
            result.match = true;
            return result;
        });
    }, "matchReference");
    auto *save = button(ui("保存参考图和工程","Save PNG and project"), [this] { saveReferenceFiles(); }, "saveReference");
    onSync([this, match, output, images, layout] {
        match->setEnabled(!project.image.isNull() && reference && reference->canMatch());
        if (!reference) return;
        auto *target = reference->isTerrain() ? layout : images;
        if (target->parentWidget() != output->parentWidget())
            target->insertWidget(target->count() - 1, output);
    });
    box->addWidget(preview);
    box->addWidget(referenceStatus);
    box->addWidget(enlarge);
    box->addWidget(row({match, save}));
    auto *compute = button(ui("识别计算设置","Recognition compute settings"), [this] {
        showComputeSettings(this);
    }, "terrainCompute");
    compute->setToolTip(ui("设置自动识别时生成全月地形图使用的计算设备。区域模拟使用 CPU。",
                           "Choose a device for full-disk terrain matching. Regional previews use the CPU."));
    layout->addWidget(compute);
    layout->addWidget(output);
    layout->addStretch();
    return panel;
}

void Window::importElevation(const QString &path) {
    const auto source = path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
    run(ui("读取高程数据…", "Loading elevation data…"), [this, source](const Project &photo, MNTask *token) {
        Result result;
        if (mn_task_cancelled(token)) return result;
        auto next = std::make_shared<Document>();
        auto &p = next->project;
        p = photo;
        p.importedDem = std::make_shared<const Elevation>(source, token);
        if (mn_task_cancelled(token)) return result;
        p.importedDemPath = source;
        auto terrain = p.json.value("terrain").toObject();
        terrain["dem_path"] = source;
        p.json["terrain"] = terrain;
        if (!p.camera) p.json["annotation_relief"] = QJsonObject{};
        // Reprojecting map layers and labels can take longer than reading the
        // DEM. Publish a complete scene only after both operations succeed.
        if (!p.image.isNull()) {
            next->scene.rebuild(p, catalog);
            if (mn_task_cancelled(token)) return result;
            next->scene.saveRims(p);
            next->scene.warmPreviews(token);
        }
        result.accept = [this, next] {
            if (next->project.image.isNull()) {
                project = std::move(next->project);
                saved = project.json;
            } else acceptPrepared(std::move(*next), false);
            sync();
            inform(ui("高程数据已加载", "Elevation data loaded"));
        };
        return result;
    });
}

void Window::setTerrain(const QString &field, QJsonValue value) {
    if (syncing || task) return;
    auto edit = [&] {
        auto terrain = project.json.value("terrain").toObject();
        auto parameters = terrain.value("settings").toObject();
        const QJsonObject defaults{{"center_id","380"}, {"width_km",300.}, {"size",768},
                                   {"model","Lommel-Seeliger"}, {"gamma",1.6}, {"shadows",true}};
        for (auto it = defaults.begin(); it != defaults.end(); ++it)
            if (!parameters.contains(it.key())) parameters.insert(it.key(), it.value());
        parameters[field] = value;
        terrain["settings"] = parameters;
        project.json["terrain"] = terrain;
    };
    if (project.image.isNull()) {
        edit();
        saved = project.json;
        sync();
    } else change(edit, Update::Values, "terrain/" + field);
}

void Window::refreshReference() {
    auto changed = [this](const QString &key) {
        return project.json.value(key) != referenceInputs.value(key);
    };
    if (reference && (changed("utc") || changed("observer") || changed("geometry") ||
                      (reference->isTerrain() && (changed("terrain") || reference->importedDem != project.importedDem)))) {
        reference.reset();
        referenceInputs = {};
    }
    for (auto *dialog : preview->findChildren<QDialog *>("referenceViewer", Qt::FindDirectChildrenOnly))
        if (!reference || dialog->property("imageKey").toLongLong() != reference->image.cacheKey())
            dialog->close();
    preview->parentWidget()->setVisible(bool(reference));
    preview->parentWidget()->setEnabled(bool(reference));
    if (!reference) {
        preview->clear();
        preview->setProperty("imageKey", {});
        referenceStatus->clear();
        return;
    }
    const auto &ref = *reference;
    QString status = QString("%1   ·   %2 × %3").arg(ref.source).arg(ref.image.width()).arg(ref.image.height());
    status += "   ·   " + ref.utc;
    if (ref.isTerrain()) {
        status += ui("\n视野 %1 km   ·   采样 %2 km   ·   覆盖 %3%","\n%1 km field   ·   %2 km spacing   ·   %3% coverage")
                      .arg(ref.widthKm, 0, 'f', 2).arg(ref.resolutionKm, 0, 'f', 3).arg(qRound(ref.validFraction*100));
        if (!ref.canMatch())
            status += "\n" + ui("可保存预览。自动匹配需至少 64 个高程采样点，请扩大视野或导入更精细的 DEM。",
                                 "Preview only. Matching needs 64 terrain samples. Widen the field or use a finer DEM.");
    }
    const auto report = project.json.value("automatic_recognition").toObject();
    const int matches = report.value("reference_matches").toInt();
    if (matches > 0) {
        status += ui("\n当前照片配准 %1 · %2/%3 个内点 · RMS %4 px · %5",
                     "\nPhoto alignment %1 · %2/%3 inliers · RMS %4 px · %5")
            .arg(report.value("method").toString()).arg(report.value("matches").toInt()).arg(matches)
            .arg(report.value("rms").toDouble(), 0, 'f', 2)
            .arg(report.value("reference_mirrored").toBool() ? ui("镜像","mirrored") : ui("不镜像","unmirrored"));
    }
    if (referenceStatus->text() != status) {
        referenceStatus->setText(status);
        for (auto *summary : preview->findChildren<QLabel *>("previewSummary")) summary->setText(status);
    }
    if (preview->property("imageKey").toLongLong() == ref.image.cacheKey()) return;
    preview->setProperty("imageKey", ref.image.cacheKey());
    const double dpr = preview->devicePixelRatioF();
    auto icon = QPixmap::fromImage(ref.image.scaled(QSize(290, 210)*dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    icon.setDevicePixelRatio(dpr);
    preview->setPixmap(icon);
    preview->setFixedHeight(qRound(icon.height()/dpr));
    QTimer::singleShot(0, preview, [image = preview] {
        if (!image->isVisible()) return;
        for (auto *parent = image->parentWidget(); parent; parent = parent->parentWidget()) {
            if (auto *scroll = qobject_cast<QScrollArea *>(parent)) {
                scroll->ensureWidgetVisible(image->parentWidget(), 0, 8);
                break;
            }
        }
    });
}

void Window::previewReference() {
    if (task || !commitCaptureTime() || !reference) return;
    for (auto *dialog : preview->findChildren<QDialog *>("referenceViewer", Qt::FindDirectChildrenOnly)) {
        if (dialog->isVisible()) {
            dialog->raise();
            dialog->activateWindow();
            return;
        }
    }
    auto *viewer = new ReferenceViewer(reference->image, preview);
    viewer->setWindowTitle(reference->isTerrain() ? ui("DEM 模拟","Terrain simulation") :
                                                    ui("参考影像","Reference image"));
    viewer->resize(QSize(900, 880).boundedTo(screen()->availableGeometry().size() - QSize(40,80)));
    auto *layout = new QVBoxLayout(viewer);
    auto *summary = note(referenceStatus->text());
    summary->setObjectName("previewSummary");
    if (reference->isTerrain())
        summary->setToolTip(ui("球面光照模拟，未加入反照率纹理。细节和阴影可能与实拍不同。",
                               "Spherical shading excludes albedo texture. Details and shadows can differ from the photo."));
    layout->addWidget(summary);
    auto *view = viewer->view;
    layout->addWidget(view,1);
    auto *ratio = new QLabel;
    ratio->setAlignment(Qt::AlignCenter);
    ratio->setMinimumWidth(54);
    auto showZoom = [ratio](double scale) { ratio->setText(QString::number(qRound(scale*100))+"%"); };
    connect(view, &Canvas::zoomChanged, ratio, showZoom);
    showZoom(view->scale());
    auto *match = button(ui("匹配照片","Match photo"), [this] {
        if (task) return;
        preview->parentWidget()->findChild<QPushButton *>("matchReference")->click();
    }, "previewMatch");
    match->setEnabled(!project.image.isNull() && reference->canMatch());
    layout->addWidget(row({
        button("−", [view] { view->zoomBy(.8); }, "previewZoomOut"), ratio,
        button("+", [view] { view->zoomBy(1.25); }, "previewZoomIn"),
        button(ui("适合窗口","Fit"), [view] { view->fit(); }, "previewFit"),
        button("1:1", [view] { view->actualSize(); }, "previewActual"), nullptr,
        button(ui("保存参考图和工程","Save PNG and project"), [this] { saveReferenceFiles(); }, "previewSave"),
        match, button(ui("关闭","Close"), [viewer] { viewer->close(); }, "previewClose")
    }));
    viewer->show();
    view->setFocus();
}

void Window::saveReferenceFiles() {
    if (task || !commitCaptureTime() || !reference) return;
    const QFileInfo original(project.imagePath);
    const auto stem = project.imagePath.isEmpty() ? QStringLiteral("moon") : original.completeBaseName();
    const auto suggestion = outputFolder(project).filePath(stem + (reference->isTerrain() ? "-dem-reference.png" : "-reference.png"));
    auto path = QFileDialog::getSaveFileName(this, ui("保存参考图和工程","Save reference image and project"),
                                            suggestion, "PNG (*.png)", nullptr, QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return;
    if (!path.endsWith(".png", Qt::CaseInsensitive)) path += ".png";
    const QFileInfo png(path);
    const QFileInfo sidecar(png.absoluteDir(), png.completeBaseName()+".moonlabel");
    if ((!project.imagePath.isEmpty() && png == original) ||
        (!project.filePath.isEmpty() && sidecar == QFileInfo(project.filePath)))
        fail(ui("请更改文件名，避免覆盖当前照片或工程。", "Choose a different name to preserve the current photo and project."));
    if (png.exists() || sidecar.exists()) {
        const auto question = ui("以下文件已存在，是否覆盖？","Replace the existing files?");
        QStringList names;
        for (const auto &file : {png, sidecar}) if (file.exists()) names.append(file.fileName());
        if (QMessageBox::question(this, "MoonLabeler", question + "\n" + names.join('\n'),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
    }
    const auto message = ui("已保存","Saved") + "  " + png.fileName() + "  ·  " + sidecar.fileName();
    const QString names = language == "zh_TW" ? "双语（繁体）" : "双语";
    run(ui("保存参考图和工程…","Saving reference image and project…"),
        [this, ref = *reference, path, names, message](const Project &, MNTask *token) {
            Result result;
            saveReference(ref, path, names, token);
            result.committed = true;
            result.accept = [this, message] { inform(message); };
            return result;
        }, true);
}
} // namespace moon
