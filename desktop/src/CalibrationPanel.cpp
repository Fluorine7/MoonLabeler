// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "CaptureTime.h"
#include <QtWidgets>
#include <algorithm>
#include <limits>

namespace moon {
namespace {
using Tool = Canvas::Tool;

QString normalized(const QString &value) {
    auto text = value.toCaseFolded().normalized(QString::NormalizationForm_KD);
    text.removeIf([](QChar ch){return ch.combiningClass() != 0;});
    return text;
}

// Hold a shared catalogue snapshot so a USGS update invalidates the whole
// index, including aliases, even if the replacement has the same item count.
struct NameIndex {
    struct Entry { QString name, words; };
    QList<Feature> snapshot;
    QList<Entry> keys;
    bool indexedTraditional=false;

    QList<int> lookup(const Catalog &catalog,const QString &query,bool cratersOnly) {
        const auto word=normalized(query.trimmed());
        if (word.isEmpty()) return {};
        if (snapshot.constData()!=catalog.features.constData()) {
            snapshot=catalog.features;
            indexedTraditional=false;
            keys.clear();
            keys.reserve(snapshot.size());
            for (const auto &f:std::as_const(snapshot)) {
                const QString other=f.chinese+" "+f.aliases;
                keys.append({normalized(f.name),normalized(other)});
            }
        }
        // English queries and numeric IDs need no conversion of the entire
        // Chinese catalogue. Build the additional keys on the first Han query.
        if (!indexedTraditional && std::any_of(word.cbegin(),word.cend(),[](QChar c){
            return c.script()==QChar::Script_Han;
        })) {
            for (int i=0;i<keys.size();++i) {
                const auto &f=snapshot.at(i);
                if (f.chinese.isEmpty() && f.aliases.isEmpty()) continue;
                keys[i].words+=" "+normalized(traditionalName(f.chinese+" "+f.aliases));
            }
            indexedTraditional=true;
        }
        QList<int> found;
        for (int i=0; i<keys.size(); ++i) {
            const auto &f=snapshot.at(i);
            if (cratersOnly && f.kind!="Crater, craters" && f.kind!="Satellite Feature") continue;
            const auto &k=keys.at(i);
            if (k.name.contains(word) || k.words.contains(word) || f.id==word) found.append(i);
        }
        auto rank=[&](int i) {
            const auto &f=snapshot.at(i);
            return std::make_tuple(keys.at(i).name!=word && f.id!=word && f.chinese!=word,
                                   -f.diameter, i);
        };
        const int count=std::min<int>(100,found.size());
        std::partial_sort(found.begin(),found.begin()+count,found.end(),
                          [&](int a,int b){return rank(a)<rank(b);});
        found.resize(count);
        return found;
    }
};

QString candidateNumber(int row) {
    return QString("%1").arg(row+1,2,10,QLatin1Char('0'));
}

QString methodName(int method) {
    switch (method) {
    case 0: return ui("椭圆","Ellipse");
    case 1: return ui("圆形","Circle");
    case 2: return ui("坑缘","Edge Drawing");
    case 3: return ui("粗拟合","Coarse ellipse");
    case 4: return ui("手动","Manual");
    default: return ui("检测","Detected");
    }
}

void candidateItem(QListWidgetItem *item,int row,const MNCandidate &c) {
    const auto method=methodName(c.method);
    const auto radius=(c.major+c.minor)/2;
    item->setText(QString("%1   (%2, %3)   ·   %4    %5")
                  .arg(candidateNumber(row)).arg(qRound(c.x)).arg(qRound(c.y))
                  .arg(c.method==4 ? QString() : QString("r %1 px").arg(qRound(radius)),method));
    QString hint;
    if (c.method==4)
        hint=ui("中心已手动调整，原坑缘拟合不再适用。","Center adjusted manually. The original fit no longer applies.");
    else {
        hint=ui("长短半轴 %1 / %2 px，方向 %3°","Semiaxes %1 / %2 px, angle %3°")
             .arg(c.major,0,'f',1).arg(c.minor,0,'f',1).arg(c.angle,0,'f',1);
        hint+="\n"+(c.method==2 ? ui("由坑缘拟合，请核对地形。","Check the detected rim against the photo.") :
            ui("边缘支持度 %1，仅用于排序。","Edge support %1, used for ranking only.").arg(c.support,0,'f',2));
    }
    item->setToolTip(hint);
    item->setData(Qt::UserRole,c.method);
    item->setData(Qt::UserRole+1,QPointF(c.x,c.y));
}

class ReviewList final : public QListWidget {
public:
    QPushButton *remove = nullptr;
protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (remove && event->modifiers()==Qt::NoModifier &&
            (event->key()==Qt::Key_Delete || event->key()==Qt::Key_Backspace)) {
            if (!event->isAutoRepeat()) remove->click();
            return;
        }
        QListWidget::keyPressEvent(event);
    }
};

// A table row corresponds to the original point, while the registration fit
// only contains enabled points. Preserve that mapping for check errors too.
struct Diagnostics {
    struct Error { double residual = NAN, check = NAN; };
    QList<Error> errors;
    QList<QLineF> offsets;
    int suspect = -1;
    QJsonObject inputs;
    QList<Feature> features;

    void update(const Project &project,const Catalog &catalog,const Scene &scene,int mirror) {
        const auto points=project.anchors();
        const auto &json=project.json;
        const auto report=json["automatic_recognition"].toObject();
        const QJsonObject state{{"anchors",points},{"mirror",mirror},{"method",report["method"]},
            {"residuals",report["residuals"]},{"checks",report["checks"]},{"suspect",report["suspect"]},
            {"lens",report["lens_distortion"]},
            {"matrix",json["matrix"]},{"geometry",json["geometry"]},{"surface",json["projection_surface"]},
            {"relief",json["annotation_relief"]},{"rims",json["terrain_rims"]},{"terrain",json["terrain"]}};
        if (inputs==state && features.constData()==catalog.features.constData()) return;
        inputs=state;
        features=catalog.features;
        errors=QList<Error>(points.size());
        offsets.clear();
        suspect=-1;
        if (!project.camera || points.isEmpty()) return;
        QList<int> rows;
        for (int i=0;i<points.size();++i)
            if (points.at(i).toObject()["enabled"].toBool(true)) rows.append(i);
        const int n=int(rows.size());
        const auto residuals=report["residuals"].toArray(), checks=report["checks"].toArray();
        const bool reported=report["method"]=="manual" && residuals.size()==n && checks.size()==n && mirror==-1;
        if (reported) {
            for (int i=0;i<n;++i) {
                errors[rows[i]]={residuals.at(i).toDouble(NAN),checks.at(i).toDouble(NAN)};
                if (report["suspect"].toInt(-1)==i) suspect=rows[i];
            }
        }

        // Older files and automatic fits may not carry a manual report. Use
        // the same terrain-aware centers as the scene, in original pixels.
        const bool checkFit=!reported && n>=4 && !project.camera->k && !project.camera->k2;
        QList<double> source,target;
        for (int i:std::as_const(rows)) {
            const auto pointInfo=points.at(i).toObject();
            const auto *f=catalog.find(pointInfo["id"].toString());
            if (!f) continue;
            const auto pixel=point(pointInfo["pixel"]);
            auto projected=annotationAnchor(project,scene.map.elevation(),*f);
            if (!projected) continue;
            const QLineF offset(pixel,*projected);
            if (offset.length()>1) offsets.append(offset);
            if (reported) continue;
            errors[i].residual=offset.length();
            if (!checkFit) continue;
            if (const auto model=project.camera->unproject(*projected)) {
                source << model->x() << model->y();
                target << pixel.x() << pixel.y();
            }
        }
        if (!checkFit || source.size()!=2*n) return;
        Matrix matrix{};
        double rms=0;
        int index=-1;
        char error[1024]{};
        QList<double> heldOut(n);
        if (mn_fit_similarity(source.data(),target.data(),n,mirror,matrix.data(),&rms,
                              nullptr,heldOut.data(),&index,error)) {
            for (int i=0;i<n;++i) errors[rows[i]].check=heldOut[i];
            if (index>=0 && index<n) suspect=rows[index];
        }
    }
};
} // namespace

struct Window::Calibration final : QObject {
    Calibration(Window &window,QWidget *tab) : QObject(tab), w(window), scroll(tab->findChild<QScrollArea *>()) {
        revealTimer.setSingleShot(true);
        connect(&revealTimer,&QTimer::timeout,this,[this]{
            if (target && target->isVisible()) scroll->ensureWidgetVisible(target,0,18);
        });
    }
    Window &w;
    QScrollArea *scroll;
    QTimer revealTimer;
    QPointer<QWidget> target;
    NameIndex names;
    Diagnostics diagnostics;
    QListWidget *matches;
    QString selectedFeature() const {
        const auto *item=matches->currentItem();
        return item && item->isSelected() ? item->data(Qt::UserRole).toString() : QString();
    }
    void searchFeatures(const QString &query);
    QToolButton *assisted, *manual, *maskSection, *detectionOptions, *geometry;
    QComboBox *candidateSearch, *mirror;
    QCheckBox *viewport, *showPoints;
    QDoubleSpinBox *latitude, *longitude;
    QPushButton *find, *selectArea, *remove, *repick, *exportCsv, *confirm, *reviewPoints;
    QPushButton *cancel, *solve, *guided, *repickPoint, *removePoint;
    QLabel *selection, *choice, *guide, *report, *count, *craterStatus, *radiusSummary;
    QWidget *footer, *candidateTools, *candidateOptions;
    QJsonObject detectionSettings, mask;
    qint64 photo=0;
    bool detected=false;

    void refresh();
    void review();
    void clearCandidateName() {
        const QSignalBlocker block(candidateSearch);
        candidateSearch->completer()->popup()->hide();
        candidateSearch->clear();
        candidateSearch->clearEditText(); // An unmatched query has no model rows to clear.
    }
    void cancelPick() {
        auto *canvas=w.canvas;
        if (canvas->tool()==Tool::Pick || canvas->tool()==Tool::Repick || canvas->tool()==Tool::Region) {
            w.pickedId.clear();
            canvas->setTool(Tool::Pan);
            w.inform(ui("已取消取点","Selection cancelled"));
        }
    }
    void reveal(QWidget *widget) {
        target=widget;
        revealTimer.start(0);
    }
    bool eventFilter(QObject *watched,QEvent *event) override {
        if (watched==choice && event->type()==QEvent::Resize) {
            const auto width=static_cast<QResizeEvent *>(event)->size().width();
            choice->setText(choice->fontMetrics().elidedText(choice->toolTip(),Qt::ElideRight,width));
        }
        return false;
    }
};

QComboBox *Window::finder() {
    auto *box = new QComboBox;
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->setMinimumContentsLength(10);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->lineEdit()->setPlaceholderText(ui("搜索中文名、英文名或别名","Search names and aliases"));
    box->setMaxVisibleItems(12);
    auto *results = new QCompleter(box->model(),box);
    results->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
    results->setMaxVisibleItems(10);
    box->setCompleter(results);
    // QCompleter owns a top-level list outside the window's style and font tree.
    auto *suggestions=results->popup();
    suggestions->setObjectName("featureSuggestions");
    suggestions->setFont(font());
    suggestions->setStyleSheet(styleSheet());
    connect(box->lineEdit(),&QLineEdit::textEdited,this,[this,box,results](QString text){
        const auto found=calibration->names.lookup(catalog,text,box==calibration->candidateSearch);
        // Publish the replacement suggestions together. Otherwise QComboBox
        // writes the first row into its editor during insertion, clearing the
        // native undo history and the IME's active selection on every key.
        auto *model=box->model();
        emit model->layoutAboutToBeChanged();
        {
            const QSignalBlocker batch(model);
            model->removeRows(0,model->rowCount());
            for (int hit:found) {
                const auto &f=catalog.features.at(hit);
                auto title=f.display(language=="zh_TW" ? "双语（繁体）" : "双语");
                if (f.diameter>0) title+=QString("  ·  %1 km").arg(qRound(f.diameter));
                box->addItem(title,f.id);
                box->setItemData(box->count()-1,title,Qt::ToolTipRole);
            }
        }
        emit model->layoutChanged();
        if (found.isEmpty()) results->popup()->hide();
        else results->complete();
    });
    connect(box->lineEdit(),&QLineEdit::returnPressed,this,[box]{
        if (box->currentIndex()<0 && box->count()) {
            box->setCurrentIndex(0);
            emit box->activated(0);
        }
    });
    return box;
}

QString Window::selectedName(QComboBox *box) const {
    const int i=box->currentIndex();
    return i>=0 && box->currentText()==box->itemText(i) ? box->itemData(i).toString() : QString();
}

void Window::resetCatalogSearch() {
    calibration->names = {};
    search->clear();
    for (auto *box : {calibration->candidateSearch, region}) {
        const QSignalBlocker block(box);
        box->clear();
        box->clearEditText();
    }
}

void Window::Calibration::searchFeatures(const QString &query) {
    if (w.canvas->tool()==Tool::Pick) cancelPick();
    const auto found=names.lookup(w.catalog,query,false);
    QSignalBlocker lock(matches);
    matches->clear();
    for (int index:found) {
        const auto &f=w.catalog.features.at(index);
        auto title=f.display(w.language=="zh_TW" ? "双语（繁体）" : "双语");
        if (f.diameter>0) title+=QString("  ·  %1 km").arg(qRound(f.diameter));
        auto *item=new QListWidgetItem(title,matches);
        item->setData(Qt::UserRole,f.id);
        item->setToolTip(title);
    }
    matches->setVisible(!found.isEmpty());
    if (!found.isEmpty()) {
        matches->setFixedHeight(10+std::min<int>(4,found.size())*matches->sizeHintForRow(0));
        matches->scrollToTop();
        reveal(w.pick);
    }
    refresh();
}

QWidget *Window::calibrationPanel() {
    QVBoxLayout *layout;
    auto *tab = page(layout);
    auto *panel=new Calibration(*this,tab);
    if (calibration) {
        // A language switch reconstructs just the controls. Preserve the
        // provenance of existing detections, including genuinely stale ones.
        panel->detectionSettings=calibration->detectionSettings;
        panel->mask=calibration->mask;
        panel->photo=calibration->photo;
        panel->detected=calibration->detected;
    }
    calibration=panel;
    photoTime=new CaptureTime("utc",ui("拍摄日期","Date"),language);
    layout->addWidget(photoTime);
    auto *utc=photoTime->utc;
    onSync([this,utc]{
        auto d = QDateTime::fromString(project.json.value("utc").toString(),Qt::ISODate);
        utc->setDateTime(d.isValid() ? d.toUTC() : QDateTime(QDateTime::currentDateTimeUtc().date(),QTime(15,0),QTimeZone::UTC));
    });
    connect(utc,&QDateTimeEdit::dateTimeChanged,this,[this]{
        change([&]{ project.json["utc"]=photoTime->iso(); },Update::Values,"utc");
    });
    auto *mode=selector({
        {ui("自动","Auto"),"auto"},{ui("相机直拍","Direct"),"direct"},{ui("目镜后","Afocal"),"afocal"}},
        [this]{return project.json.value("capture_mode").toString("auto");},
        [this](QVariant v){
            if (project.json.value("capture_mode").toString("auto")==v.toString()) return;
            change([&]{project.json["capture_mode"]=v.toString();});
            inform(ui("拍摄方式将在下次自动识别时生效。","Capture mode applies on the next automatic recognition."));
        });
    mode->setObjectName("captureMode");
    mode->setToolTip(ui("自动模式会在必要时尝试目镜畸变校正。相机直拍跳过该校正，目镜后允许校正。切换后重新自动识别即可应用。参考点配准和手动校准不受影响。",
                        "Auto tries eyepiece correction when needed. Direct skips it. Afocal permits it. Run recognition again to apply. Point-based calibration is unaffected."));
    field(layout,ui("拍摄方式","Capture mode"),mode);
    auto *site=new QWidget;
    site->setObjectName("observerLocation");
    auto *location=new QVBoxLayout(site);
    location->setContentsMargins(0,0,0,0);
    auto *useLocation=toggle(ui("使用拍摄地点","Use location"),[this]{
        return project.json.value("observer").toObject()["latitude"].isDouble();
    },[this,panel](bool enabled){
        change([&]{
            QJsonObject observer=project.json.value("observer").toObject();
            observer["latitude"]=enabled ? QJsonValue(panel->latitude->value()) : QJsonValue(QJsonValue::Null);
            observer["longitude"]=enabled ? QJsonValue(panel->longitude->value()) : QJsonValue(QJsonValue::Null);
            project.json["observer"]=observer;
        });
    });
    useLocation->setObjectName("useLocation");
    useLocation->setToolTip(ui("启用后按拍摄地计算月面几何。关闭后使用地心视角，保留本张照片输入的经纬度。",
                               "Use the observer's position. Uncheck for a geocentric view while keeping the entered coordinates for this photo."));
    layout->addWidget(useLocation);
    layout->addWidget(site);
    onSync([site,useLocation]{ site->setVisible(useLocation->isChecked()); });
    for (auto key : {"latitude","longitude"}) {
        bool latitude = QString(key)=="latitude";
        auto *box=new QDoubleSpinBox;
        (latitude ? panel->latitude : panel->longitude)=box;
        box->setObjectName(key);
        box->setDecimals(5);
        box->setRange(latitude ? -90 : -180,latitude ? 90 : 180);
        box->setKeyboardTracking(false);
        box->setSuffix("°");
        onSync([this,box,key]{
            const auto value=project.json.value("observer").toObject().value(key);
            if (value.isDouble()) box->setValue(value.toDouble());
        });
        connect(box,&QDoubleSpinBox::valueChanged,this,[this,key](double value){
            change([&]{
                auto data=project.json.value("observer").toObject();
                data[key]=value;
                project.json["observer"]=data;
            },Update::Values,key);
        });
        field(location,latitude ? ui("纬度（北为正）","Latitude (+N)") : ui("经度（东为正）","Longitude (+E)"),box);
    }

    QToolButton *maskToggle;
    auto *mask=section(layout,ui("排除干扰区域（蒙版）","Exclusion mask"),false,&maskToggle);
    panel->maskSection=maskToggle;
    maskToggle->setObjectName("maskSection");
    maskToggle->setToolTip(ui("用蒙版排除照片中的文字、插图等干扰。","Mask out text, insets and other distractions."));
    auto *maskEnabled=toggle(ui("启用排除区域","Use exclusion mask"),[this]{
        return project.json.value("recognition_mask").toObject()["enabled"].toBool(true);
    },[this](bool checked){
        if (!checked && canvas->maskTool()) canvas->setTool(Tool::Pan);
        change([&]{
            auto m = project.json.value("recognition_mask").toObject();
            m["enabled"]=checked;
            if (!m.contains("operations")) m["operations"]=QJsonArray{};
            writeMask(m);
        },Update::Values,{},MaskStep::Edit);
    });
    maskEnabled->setObjectName("maskEnabled");
    maskEnabled->setToolTip(ui("控制识别和找坑时是否排除红色区域。顶部的蒙版开关只控制显示。",
                               "Exclude red areas during recognition and crater detection. The top bar only controls visibility."));
    mask->addWidget(maskEnabled);
    auto *tools = row({});
    auto *modes=new QButtonGroup(tools);
    for (auto entry : QList<QPair<QString,Canvas::Tool>>{
            {ui("平移","Pan"),Canvas::Tool::Pan},{ui("画笔","Paint"),Canvas::Tool::Paint},
            {ui("橡皮","Erase"),Canvas::Tool::Erase},{ui("多边形","Polygon"),Canvas::Tool::Polygon}}) {
        auto *b=button(entry.first,[this,entry,maskEnabled]{
            pickedId.clear();
            if (entry.second!=Tool::Pan) maskEnabled->setChecked(true);
            canvas->setTool(entry.second);
        });
        b->setCheckable(true);
        modes->addButton(b,int(entry.second));
        b->setObjectName(entry.second==Tool::Pan ? "maskPan" : entry.second==Tool::Paint ? "maskBrush" :
                         entry.second==Tool::Erase ? "maskEraser" : "maskPolygon");
        if (entry.second==Canvas::Tool::Paint)
            b->setToolTip(ui("拖动涂抹要排除的区域，松开提交一笔。","Drag to exclude an area. Release to finish a stroke."));
        else if (entry.second==Canvas::Tool::Erase)
            b->setToolTip(ui("拖动擦除红色蒙版，保留照片内容。","Drag to erase the red mask and keep the photo intact."));
        else if (entry.second==Canvas::Tool::Polygon)
            b->setToolTip(ui("依次点击顶点，双击或回车闭合选区。","Click vertices, then double-click or press Return to close."));
        else b->setToolTip(ui("结束蒙版编辑，拖动平移照片。","Finish editing the mask and drag to pan."));
        tools->layout()->addWidget(b);
    }
    mask->addWidget(tools);
    connect(maskToggle,&QToolButton::toggled,tab,[this](bool expanded){
        if (!expanded && canvas->maskTool()) canvas->setTool(Tool::Pan);
    });
    auto *brush = new QSpinBox;
    brush->setObjectName("brushDiameter");
    brush->setRange(1,8000);
    brush->setValue(80);
    brush->setSuffix(" px");
    brush->setFixedWidth(90);
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setObjectName("brushSlider");
    slider->setAccessibleName(ui("画笔直径","Brush diameter"));
    slider->setToolTip(ui("拖动调整画笔和橡皮的直径，按原图像素计算。",
                          "Drag to change brush and eraser diameter in original photo pixels."));
    brush->setToolTip(slider->toolTip());
    slider->setRange(1,8000);
    slider->setValue(80);
    connect(slider,&QSlider::valueChanged,brush,&QSpinBox::setValue);
    connect(brush,&QSpinBox::valueChanged,slider,&QSlider::setValue);
    connect(brush,&QSpinBox::valueChanged,canvas,&Canvas::setBrushDiameter);
    field(mask,ui("画笔直径","Brush"),row({slider,brush}));
    mask->addWidget(note(ui("空格拖动平移，Esc 取消。多边形可双击或按回车闭合，退格删除顶点。蒙版不参与导出。",
                            "Space-drag to pan. Esc cancels. Double-click or press Return to close a polygon. Backspace removes a vertex. Masks stay out of exports.")));
    undoMask=button(ui("撤销","Undo"),[this]{restoreMask(false);},"undoMask");
    redoMask=button(ui("重做","Redo"),[this]{restoreMask(true);},"redoMask");
    undoMask->setToolTip(ui("只撤销蒙版操作，保留参考点和拍摄时间。","Undo only the mask edit. Keep control points and capture time."));
    redoMask->setToolTip(ui("只重做蒙版操作，保留其他修改。","Redo only the mask edit. Keep other changes."));
    auto *clearMask=button(ui("清空蒙版","Clear mask"),[this]{editMask({});},"clearMask");
    clearMask->setToolTip(ui("清空所有排除区域，可撤销。","Clear all excluded regions. This can be undone."));
    auto *finish=button(ui("完成","Done"),[this]{canvas->setTool(Tool::Pan);},"finishMask");
    mask->addWidget(row({undoMask,redoMask,clearMask,finish}));
    auto *maskStatus=note({});
    maskStatus->setObjectName("maskStatus");
    mask->addWidget(maskStatus);
    auto maskControls=[this,clearMask,finish,modes,maskStatus]{
        const auto mask=project.json.value("recognition_mask").toObject();
        const auto count=mask["operations"].toArray().size();
        const auto tool=canvas->tool();
        if (auto *active=modes->button(int(tool))) active->setChecked(true);
        else if (auto *old=modes->checkedButton()) {
            modes->setExclusive(false);
            old->setChecked(false);
            modes->setExclusive(true);
        }
        clearMask->setEnabled(count>0);
        finish->setEnabled(canvas->maskTool());
        QString text;
        if (tool==Tool::Paint) text=ui("拖动涂抹，松开后生效。每一笔都可撤销。","Drag to paint. Release to apply. Each stroke can be undone.");
        else if (tool==Tool::Erase) text=ui("拖动擦除红色选区，松开后生效。","Drag to erase red areas. Release to apply.");
        else if (tool==Tool::Polygon) text=ui("逐点勾勒选区，双击或按回车完成。","Click to add vertices. Double-click or press Return to close.");
        else if (!count) text=ui("未设置排除区域。","No exclusion areas set.");
        else if (!mask["enabled"].toBool(true)) text=ui("排除区域已暂停，识别将使用整张照片。","Mask paused. Recognition uses the full photo.");
        else text=ui("排除区域已启用，下次识别和找坑时生效。","Mask enabled for the next recognition and crater search.");
        maskStatus->setText(text);
    };
    onSync(maskControls);
    connect(canvas,&Canvas::toolChanged,panel,maskControls);

    identify=button(ui("自动识别并标注","Recognize and annotate"),[this]{recognizePhoto();},"recognize");
    identify->setToolTip(ui("请先核对 UTC。若已手动确认参考点，将优先用它们配准。","Check UTC first. Confirmed control points guide recognition when available."));
    layout->addWidget(identify);
    panel->report=note({});
    panel->report->setObjectName("registrationStatus");
    layout->addWidget(panel->report);

    auto *assisted=section(layout,ui("辅助找坑","Crater detection"),false,&panel->assisted);
    panel->assisted->setObjectName("craterReview");
    panel->assisted->setToolTip(ui("自动识别失败或结果不准时，检测候选坑并手动确认地名。",
                                  "If automatic recognition fails or is inaccurate, find craters and confirm their names."));
    auto *settings=section(assisted,ui("检测设置","Detection settings"),false,&panel->detectionOptions);
    panel->detectionOptions->setObjectName("detectionSettings");
    auto *rangeRow=new QHBoxLayout(panel->detectionOptions);
    rangeRow->setContentsMargins(0,0,3,0);
    rangeRow->addStretch();
    panel->radiusSummary=new QLabel;
    panel->radiusSummary->setObjectName("radiusSummary");
    panel->radiusSummary->setAttribute(Qt::WA_TransparentForMouseEvents);
    rangeRow->addWidget(panel->radiusSummary);
    auto detectionSetting=[this,settings](const QString &caption,const QString &key,int low,int high,int initial) {
        auto *box = new QSpinBox;
        box->setObjectName(key);
        box->setRange(low,high);
        box->setKeyboardTracking(false);
        if (key=="sensitivity") box->setToolTip(ui("调高灵敏度可保留更多候选，也可能增加误检。",
            "Higher sensitivity retains more candidates and can increase false detections."));
        else if (key=="max_candidates") box->setToolTip(ui("按边缘支持度排序后最多保留的候选数。",
            "Maximum candidates kept after ranking by edge support."));
        else box->setToolTip(ui("按原图像素计算。最大半径必须大于最小半径。",
            "Measured in original photo pixels. The maximum radius must exceed the minimum."));
        onSync([this,box,key,initial]{box->setValue(project.json.value("crater_detection").toObject()[key].toInt(initial));});
        connect(box,&QSpinBox::valueChanged,this,[this,key](int v){
            change([&]{auto data=project.json.value("crater_detection").toObject(); data[key]=v;
                       project.json["crater_detection"]=data;},Update::Values,key);
        });
        field(settings,caption,box);
    };
    detectionSetting(ui("最小半径 (px)","Min radius (px)"),"min_radius",3,4000,8);
    detectionSetting(ui("最大半径 (px)","Max radius (px)"),"max_radius",3,4000,180);
    detectionSetting(ui("灵敏度","Sensitivity"),"sensitivity",0,100,50);
    detectionSetting(ui("候选数量","Candidate count"),"max_candidates",1,500,80);
    panel->viewport=toggle(ui("仅检测当前视野","Search visible area only"),[this]{
        return project.json.value("crater_detection").toObject()["viewport"].toBool();
    },[this](bool value){
        change([&]{
            auto data=project.json.value("crater_detection").toObject();
            data["viewport"]=value;
            project.json["crater_detection"]=data;
        });
    });
    panel->viewport->setObjectName("craterViewport");
    panel->viewport->setToolTip(ui("先放大感兴趣的区域，减少边框、水印和大片阴影的干扰。",
                                  "Zoom in first to avoid borders, watermarks and large shadows."));
    assisted->addWidget(panel->viewport);
    auto detect=[this](QRectF area) {
        const auto options=project.json.value("crater_detection").toObject();
        if (options["max_radius"].toInt(180)<=options["min_radius"].toInt(8))
            fail(ui("最大半径必须大于最小半径。","Maximum radius must exceed minimum radius."));
        pickedId.clear();
        run(ui("正在检测坑缘…","Detecting rims…"),[area](const Project &p,MNTask *t){
            Result r; r.craters=craters(p,t,area); return r;
        });
    };
    panel->find=button(ui("检测候选坑","Find craters"),[this,panel,detect]{
        const auto area=panel->viewport->isChecked() ? canvas->visiblePhotoRect() : QRectF{};
        if (panel->viewport->isChecked() && area.isEmpty())
            fail(ui("当前视野没有照片，请先回到照片范围。","Pan back to the photo before searching."));
        detect(area);
    },"detectCraters");
    panel->find->setToolTip(ui("仅检测疑似坑，地名需手动确认。阴影或山脊也可能被选中，中心有偏差时可重选。",
                              "Detect possible craters, then confirm each name. Check shadows and ridges and correct centers as needed."));
    panel->selectArea=button(ui("框选找坑","Select area"),[this]{
        pickedId.clear();
        canvas->setTool(Tool::Region);
        inform(ui("拖动框选找坑区域，Esc 取消。","Drag over the search area. Esc cancels."));
    },"selectCraterArea");
    assisted->addWidget(row({panel->find,panel->selectArea}));
    connect(canvas,&Canvas::regionPicked,panel,[this,detect](QRectF area){ guard([&]{detect(area);}); });

    panel->craterStatus=note({});
    panel->craterStatus->setObjectName("craterStatus");
    assisted->addWidget(panel->craterStatus);
    auto *candidateList=new ReviewList;
    detections=candidateList;
    detections->setObjectName("candidates");
    detections->setUniformItemSizes(true);
    detections->setToolTip(ui("从列表选择编号，或点击照片中的候选坑。双击可定位，删除键可移除。",
                              "Select here or click a crater on the photo. Double-click to center or press Delete to remove."));
    detections->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    assisted->addWidget(detections);
    auto *outlines=panelCheckBox(ui("坑缘","Rims"));
    auto *numbers=panelCheckBox(ui("编号","Numbers"));
    panel->showPoints=panelCheckBox(ui("参考点","Points"));
    outlines->setObjectName("candidateOutlines");
    numbers->setObjectName("candidateNumbers");
    panel->showPoints->setObjectName("candidatePoints");
    connect(outlines,&QCheckBox::toggled,canvas,&Canvas::setCandidateOutlines);
    connect(numbers,&QCheckBox::toggled,canvas,&Canvas::setCandidateNumbers);
    connect(panel->showPoints,&QCheckBox::toggled,panel,&Calibration::review);
    panel->candidateOptions=row({outlines,numbers,panel->showPoints});
    assisted->addWidget(panel->candidateOptions);

    panel->repick=button(ui("重选中心","Repick"),[this]{
        if (selectedCandidate<0 || selectedCandidate>=candidates.size()) return;
        pickedId.clear();
        const auto &c=candidates.at(selectedCandidate);
        if (!canvas->visiblePhotoRect().contains({c.x,c.y})) canvas->centerOn({c.x,c.y});
        canvas->setTool(Tool::Repick);
        inform(ui("点击候选 %1 的坑中心，Esc 取消。","Click the center of candidate %1. Esc cancels.")
               .arg(candidateNumber(selectedCandidate)));
    },"repickCandidate");
    panel->remove=button(ui("移除","Remove"),[this,panel]{
        if (selectedCandidate<0 || selectedCandidate>=candidates.size()) return;
        panel->cancelPick();
        auto remaining=candidates;
        remaining.removeAt(selectedCandidate);
        const auto settings=panel->detectionSettings, mask=panel->mask;
        setCandidates(remaining,std::min<int>(selectedCandidate,remaining.size()-1));
        panel->detectionSettings=settings;
        panel->mask=mask;
        panel->review();
        inform(ui("保留 %1 个候选","Kept %1 candidates").arg(candidates.size()));
    },"removeCandidate");
    candidateList->remove=panel->remove;
    panel->exportCsv=button(ui("导出 CSV","Export CSV"),[this]{exportCandidates();},"exportCandidates");
    panel->candidateTools=row({panel->repick,panel->remove,panel->exportCsv});
    assisted->addWidget(panel->candidateTools);
    panel->candidateSearch=finder();
    panel->candidateSearch->setObjectName("candidateSearch");
    panel->candidateSearch->lineEdit()->setClearButtonEnabled(true);
    panel->candidateSearch->lineEdit()->setPlaceholderText(ui("搜索环形山或卫星坑名称","Search craters and satellite features"));
    panel->candidateSearch->setToolTip(ui("输入中英文地名，按回车选择首项。月溪、山脉等可在参考点校准中选择。",
                                          "Search by name and press Return for the first hit. Use Control points for other landforms."));
    assisted->addWidget(panel->candidateSearch);
    connect(panel->candidateSearch,&QComboBox::currentTextChanged,panel,&Calibration::review);
    connect(panel->candidateSearch,&QComboBox::currentIndexChanged,panel,&Calibration::review);
    connect(detections,&QListWidget::currentRowChanged,panel,[this,panel](int index){
        if (canvas->tool()==Tool::Repick) panel->cancelPick();
        selectedCandidate=index;
        canvas->selectCandidate(index);
        // A name belongs to the selected proposal only.
        panel->clearCandidateName();
        panel->review();
    });
    connect(detections,&QListWidget::itemDoubleClicked,panel,[this]{
        if (selectedCandidate<0 || selectedCandidate>=candidates.size()) return;
        const auto &c=candidates.at(selectedCandidate);
        canvas->centerOn({c.x,c.y});
    });
    connect(canvas,&Canvas::candidateRepicked,panel,[this,panel](int index,QPointF pixel) {
        if (index<0 || index>=candidates.size() || index!=selectedCandidate) return;
        auto &c=candidates[index];
        c.x=pixel.x();
        c.y=pixel.y();
        c.method=4;
        c.support=NAN;
        candidateItem(detections->item(index),index,c);
        canvas->setCandidates(candidates);
        canvas->selectCandidate(index);
        panel->review();
        inform(ui("已更新候选 %1 的中心","Updated center of candidate %1").arg(candidateNumber(index)));
    });

    // Keep the visible candidate/name pair and the confirmation action together,
    // even when the settings or the result list scroll out of view.
    panel->footer=new QWidget;
    panel->footer->setObjectName("candidateConfirmation");
    auto *footer=new QVBoxLayout(panel->footer);
    footer->setContentsMargins(15,4,15,11);
    footer->setSpacing(5);
    panel->selection=note({});
    panel->selection->setObjectName("count");
    panel->choice=note({});
    panel->choice->setObjectName("candidateChoice");
    panel->choice->setWordWrap(false);
    panel->choice->installEventFilter(panel);
    footer->addWidget(panel->selection);
    footer->addWidget(panel->choice);
    panel->confirm=button(ui("加入参考点","Add point"),[this,panel]{
        const int index=selectedCandidate;
        const auto id=selectedName(panel->candidateSearch);
        const auto *f=catalog.find(id);
        if (!f || index<0 || index>=candidates.size()) return;
        // Adding the first control point clears the fit but retains geometry.
        // Check subsequent candidates against that same view of the Moon.
        const auto geometry=project.storedGeometry();
        Camera camera;
        if (geometry) camera.g=*geometry;
        if (geometry && !camera.model(surface(f->lat,f->lon)))
            fail(ui("此地形位于月球背面，请核对拍摄时间或地名。","This feature is on the far side. Check the capture time or name."));
        const auto &c=candidates.at(index);
        addPoint(id,{c.x,c.y});
        const auto message=ui("已确认候选 %1 · %2","Confirmed candidate %1 · %2")
               .arg(candidateNumber(index),f->display(language=="zh_TW" ? "双语（繁体）" : "双语"));
        panel->craterStatus->setText(message);
        inform(message);
    },"confirmCandidate");
    panel->reviewPoints=button({},[panel]{
        panel->assisted->setChecked(false);
        panel->manual->setChecked(true);
        panel->reveal(panel->guided);
    },"reviewPoints");
    footer->addWidget(row({panel->confirm,panel->reviewPoints}));
    tab->layout()->addWidget(panel->footer);
    panel->footer->hide();

    auto *manualBox=section(layout,ui("参考点校准","Control points"),false,&panel->manual);
    panel->manual->setObjectName("manualCalibration");
    panel->manual->setToolTip(ui("搜索地名并在照片中补充或核对参考点。","Search by name to add or review control points."));
    panel->guide=note({});
    panel->guide->setObjectName("pointGuide");
    manualBox->addWidget(panel->guide);
    search=new QLineEdit;
    search->setObjectName("featureSearch");
    search->setPlaceholderText(ui("搜索地名，如哥白尼或 Copernicus","Search names, e.g. Copernicus"));
    search->setClearButtonEnabled(true);
    manualBox->addWidget(search);
    auto *matches=panel->matches=new QListWidget;
    matches->setObjectName("featureResults");
    matches->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    matches->setUniformItemSizes(true);
    matches->hide();
    manualBox->addWidget(matches);
    auto startPick=[this,panel](const QString &id) {
        if (!catalog.find(id)) fail(ui("请先选择搜索结果。","Select a search result first."));
        pickedId=id;
        canvas->setTool(Tool::Pick);
        canvas->setFocus();
        panel->refresh();
        inform(panel->guide->text());
        panel->reveal(panel->cancel);
    };
    connect(search,&QLineEdit::textChanged,panel,&Calibration::searchFeatures);
    connect(matches,&QListWidget::itemSelectionChanged,panel,[this,panel] {
        // A pick can only commit the name the user most recently armed.
        if (canvas->tool()==Tool::Pick) panel->cancelPick();
        panel->refresh();
    });
    pick=button(ui("在照片上取点","Pick on photo"),[panel,startPick]{startPick(panel->selectedFeature());},"pickPoint");
    pick->setToolTip(ui("按完整坑缘确定中心，避开亮斑和阴影。可先放大照片。同名取点会更新位置。",
                        "Use the center of the entire rim. Ignore bright spots and shadows. Zoom in first if needed. Picking a name again updates its position."));
    connect(search,&QLineEdit::returnPressed,panel,[this,panel,matches]{
        if (panel->selectedFeature().isEmpty()) {
            if (matches->count()) matches->setCurrentRow(0);
        } else pick->click();
    });
    for (int step:{-1,1}) {
        auto *move=new QShortcut(QKeySequence(step<0 ? Qt::Key_Up : Qt::Key_Down),search);
        move->setContext(Qt::WidgetShortcut);
        connect(move,&QShortcut::activated,panel,[matches,step] {
            if (matches->count()) matches->setCurrentRow(std::clamp(matches->currentRow()+step,0,matches->count()-1));
        });
    }
    connect(matches,&QListWidget::itemDoubleClicked,pick,&QPushButton::click);
    for (const auto key:{Qt::Key_Return,Qt::Key_Enter}) {
        auto *accept=new QShortcut(QKeySequence(key),matches);
        accept->setContext(Qt::WidgetShortcut);
        connect(accept,&QShortcut::activated,pick,&QPushButton::click);
    }
    auto *nextName=new QShortcut(QKeySequence::Find,tabs);
    nextName->setObjectName("findControlPoint");
    nextName->setContext(Qt::WindowShortcut);
    connect(nextName,&QShortcut::activated,panel,[this,panel] {
        if (task || project.image.isNull()) return;
        tabs->setCurrentIndex(0);
        panel->manual->setChecked(true);
        panel->cancelPick();
        search->setFocus();
        search->selectAll();
        panel->reveal(search);
    });
    panel->cancel=button(ui("取消取点","Cancel"),[panel]{panel->cancelPick();},"cancelPick");
    manualBox->addWidget(row({pick,panel->cancel}));

    auto *anchorList=new ReviewList;
    anchors=anchorList;
    anchors->setObjectName("anchors");
    anchors->setUniformItemSizes(true);
    anchors->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    anchors->setToolTip(ui("编号对应照片中的十字。双击重选，取消勾选可停用。偏差反映参考点之间的一致性。",
                           "Numbers correspond to crosses on the photo. Double-click to repick or uncheck to disable. Errors measure consistency between points."));
    manualBox->addWidget(anchors);
    connect(anchors,&QListWidget::itemChanged,panel,[this,panel](QListWidgetItem *item){
        if (syncing) return;
        auto data=project.anchors();
        int index=anchors->row(item);
        if (index<0 || index>=data.size()) return;
        auto a=data.at(index).toObject();
        a["enabled"]=item->checkState()==Qt::Checked;
        data[index]=a;
        panel->cancelPick();
        change([&]{project.json["anchors"]=data;});
    });
    auto reselect=[this,panel,startPick]{
        const int row=anchors->currentRow();
        if (row<0 || row>=project.anchors().size()) return;
        const auto a=project.anchors().at(row).toObject();
        const auto id=a["id"].toString();
        const auto *f=catalog.find(id);
        if (!f) return;
        search->setText(f->name);
        const auto found=panel->matches->findItems(f->name,Qt::MatchContains);
        for (auto *item:found) if (item->data(Qt::UserRole)==id) {
            panel->matches->setCurrentItem(item);
            break;
        }
        canvas->centerOn(point(a["pixel"]));
        startPick(id);
    };
    panel->repickPoint=button(ui("重选中心","Repick"),reselect,"repickPoint");
    connect(anchors,&QListWidget::itemDoubleClicked,panel,[this,reselect]{guard(reselect);});
    panel->removePoint=button(ui("移除参考点","Remove point"),[this,panel]{
        const int row=anchors->currentRow();
        if (row<0 || row>=project.anchors().size()) return;
        panel->cancelPick();
        change([&]{auto a=project.anchors(); a.removeAt(row); project.json["anchors"]=a;});
    },"removePoint");
    anchorList->remove=panel->removePoint;
    auto *clearPoints=button(ui("清空","Clear all"),[this,panel]{
        panel->cancelPick();
        change([this]{project.json["anchors"]=QJsonArray{};});
    },"clearPoints");
    auto *anchorActions=row({panel->repickPoint,panel->removePoint,clearPoints});
    manualBox->addWidget(anchorActions);
    onSync([this,anchorActions]{anchorActions->setVisible(!project.anchors().isEmpty());});
    panel->count=note({});
    panel->count->setObjectName("pointCount");
    manualBox->addWidget(panel->count);
    panel->mirror=new QComboBox;
    panel->mirror->setObjectName("mirror");
    panel->mirror->addItem(ui("自动","Auto"),-1);
    panel->mirror->addItem(ui("不镜像","Normal"),0);
    panel->mirror->addItem(ui("镜像","Mirror"),1);
    panel->mirror->setToolTip(ui("自动判断镜像至少需要三个分散且不共线的点。只有两个点时，请根据成像方式指定方向。",
                                 "Automatic orientation needs three well-separated non-collinear points. With only two, choose the orientation of the image."));
    field(manualBox,ui("镜像方向","Orientation"),panel->mirror);
    connect(panel->mirror,&QComboBox::currentIndexChanged,panel,[this]{ if (!syncing) refreshAnchors(); });
    panel->solve=button(ui("按参考点手动校准","Calibrate from points"),[this,panel]{
        if (!commitCaptureTime()) return;
        run(ui("正在校准…","Calibrating…"),[this,mode=panel->mirror->currentData().toInt()](const Project &p,MNTask *){
            Result r; r.solution=manual(p,catalog,mode); return r;
        });
    },"calibrate");
    manualBox->addWidget(panel->solve);
    panel->guided=button(ui("用参考点辅助自动识别","Recognize using confirmed points"),
                         [this]{recognizePhoto();},"guidedRecognition");
    panel->guided->setToolTip(ui("确认一两个已知点后可自动搜索附近地形，周围影像仍需通过验证。",
                                 "One or two confirmed points guide the search. The surrounding image must still pass validation."));
    manualBox->addWidget(panel->guided);
    manualBox->addWidget(note(ui("手动校准建议选取 3–6 个分散且不共线的地形。悬停查看误差，取消勾选可停用可疑点。",
                                 "Choose 3–6 well-spaced, non-collinear points. Hover for errors. Uncheck a point to exclude it.")));
    auto *advanced=section(manualBox,ui("月面几何","Lunar geometry"),false,&panel->geometry);
    panel->geometry->setObjectName("geometrySection");
    auto *geometryStatus=note({});
    geometryStatus->setObjectName("geometryStatus");
    advanced->addWidget(geometryStatus);
    auto *compute=button(ui("重新计算月面几何","Recompute lunar geometry"),[this]{
        if (!commitCaptureTime()) return;
        run(ui("正在计算月面几何…","Calculating lunar geometry…"),[this](const Project &p,MNTask *){
            Result result;
            result.accept=[this,g=ephemeris(p)]{
                change([&]{
                    project.invalidateRegistration(false);
                    project.setGeometry(g);
                },Update::Layout);
                inform(ui("月面几何已计算，需重新校准。","Lunar geometry calculated. Recalibrate the photo."));
            };
            return result;
        });
    },"calculateGeometry");
    advanced->addWidget(compute);
    advanced->addWidget(note(ui("校准时会自动计算。单独重算会清除当前配准，可撤销。",
                                "Calibration computes this automatically. Recomputing clears the alignment and can be undone.")));
    onSync([this,geometryStatus]{
        const auto observer=project.json.value("geometry").toObject()["observer"].toArray();
        if (observer.size()!=3) { geometryStatus->setText(ui("未计算","Not calculated")); return; }
        const auto lat=std::asin(std::clamp(observer[2].toDouble(),-1.,1.))/degree;
        const auto lon=std::atan2(observer[1].toDouble(),observer[0].toDouble())/degree;
        const bool refined=project.json.value("automatic_recognition").toObject()["refinement"].isObject();
        auto angle=[](double v){return (v>=0 ? "+" : "")+QString::number(v,'f',3)+"°";};
        geometryStatus->setText((refined ? ui("投影视角（图像微调）","Image-refined view") : ui("天平动","Libration"))+
            ui("　纬度 %1　经度 %2","  Lat %1  Lon %2").arg(angle(lat),angle(lon)));
    });
    connect(anchors,&QListWidget::currentRowChanged,panel,&Calibration::refresh);
    connect(canvas,&Canvas::toolChanged,panel,&Calibration::refresh);
    connect(panel->assisted,&QToolButton::toggled,panel,[panel](bool expanded){
        panel->cancelPick();
        if (expanded) panel->manual->setChecked(false);
        panel->review();
    });
    connect(panel->manual,&QToolButton::toggled,panel,[panel](bool expanded){
        panel->cancelPick();
        if (expanded) panel->assisted->setChecked(false);
        panel->refresh();
    });
    auto *cancel=new QShortcut(QKeySequence(Qt::Key_Escape),tab);
    cancel->setContext(Qt::WidgetWithChildrenShortcut);
    connect(cancel,&QShortcut::activated,panel,[this,panel]{
        if (canvas->maskTool()) canvas->setTool(Tool::Pan);
        else panel->cancelPick();
    });
    return tab;
}

void Window::resetCalibrationPanel() {
    // Opening another document also cancels deferred reveals belonging to
    // the preceding photo, even when the same file is reopened.
    auto &panel=*calibration;
    panel.revealTimer.stop();
    panel.target.clear();
    photoTime->reset();
    const QSignalBlocker lat(panel.latitude),lon(panel.longitude),orientation(panel.mirror);
    panel.latitude->setValue(0);
    panel.longitude->setValue(0);
    panel.mirror->setCurrentIndex(0);
    for (auto *section:{panel.maskSection,panel.assisted,panel.detectionOptions,panel.manual,panel.geometry})
        section->setChecked(false);
    search->clear();
    setCandidates({});
    panel.detected=false;
    panel.review();
    panel.scroll->verticalScrollBar()->setValue(0);
    panel.scroll->horizontalScrollBar()->setValue(0);
}

void Window::recognitionFailed(bool guided,const QString &error) {
    showCandidates();
    auto *panel=calibration;
    const auto message=guided
        ? ui("参考点配准失败。请核对地名和取点位置，或停用可疑点后重试。",
             "Guided recognition failed. Check the names and positions, or disable suspect points and try again.")
        : ui("自动识别失败。可检测候选坑，或在参考点校准中手动取点。",
             "Recognition failed. Find candidate craters or add known features under Control points.");
    panel->report->setText(message);
    panel->report->setToolTip(error);
}

void Window::showCandidates() {
    tabs->setCurrentIndex(0);
    calibration->assisted->setChecked(true);
    calibration->reveal(calibration->find);
}

void Window::Calibration::review() {
    const auto tool=w.canvas->tool();
    const bool reviewing=w.tabs->currentIndex()==0 && assisted->isChecked();
    const int index=w.selectedCandidate;
    const bool has=index>=0 && index<w.candidates.size();
    const bool selected=has && tool==Tool::Pan;
    w.canvas->setShowCandidates(reviewing);
    w.canvas->setShowAnchors(w.tabs->currentIndex()==0 && (!reviewing || !has || showPoints->isChecked()));
    const bool available=!w.candidates.isEmpty();
    for (QWidget *control:{static_cast<QWidget *>(w.detections),candidateOptions,candidateTools,
                           static_cast<QWidget *>(candidateSearch)}) control->setVisible(available);
    footer->setVisible(reviewing && has);
    repick->setEnabled(selected);
    remove->setEnabled(selected);
    exportCsv->setEnabled(!w.candidates.isEmpty());
    candidateSearch->setEnabled(has);
    const auto id=w.selectedName(candidateSearch);
    confirm->setEnabled(selected && !id.isEmpty());
    const auto options=w.project.json.value("crater_detection").toObject();
    const int low=options["min_radius"].toInt(8),high=options["max_radius"].toInt(180);
    radiusSummary->setText(QString("%1–%2 px").arg(low).arg(high));
    const bool valid=low<high;
    find->setEnabled(valid);
    selectArea->setEnabled(valid);
    if (!valid)
        craterStatus->setText(ui("最大半径必须大于最小半径。","Maximum radius must exceed minimum radius."));
    const bool stale=detectionSettings!=options || mask!=w.project.json.value("recognition_mask").toObject();
    if (!has) {
        if (valid)
            craterStatus->setText(detected ? ui("没有候选坑，可调整参数重新检测。","No candidates. Adjust the settings and try again.")
                                           : ui("检测后请核对坑缘和地名。","Check the rims and names after detection."));
        return;
    }
    if (valid) {
        if (tool==Tool::Repick) craterStatus->setText(ui("点击新的坑中心，Esc 取消。","Click the new center. Esc cancels."));
        else if (stale) craterStatus->setText(ui("设置或蒙版已修改，请重新检测。","Settings or mask changed. Run detection again."));
        else craterStatus->setText(ui("保留 %1 个候选，双击列表可定位。","%1 candidates. Double-click a row to center it.").arg(w.candidates.size()));
    }

    bool existing=false;
    const auto points=w.project.anchors();
    for (const auto &v:points) {
        const auto data=v.toObject();
        if (data["id"]==id) existing=true;
    }
    const auto &candidate=w.candidates.at(index);
    const auto radius=candidate.method==4 ? QString{} : QString(" · r %1 px").arg(qRound((candidate.major+candidate.minor)/2));
    selection->setText(ui("候选 %1/%2  (%3, %4) · %5","Candidate %1/%2  (%3, %4) · %5")
                        .arg(candidateNumber(index)).arg(w.candidates.size())
                        .arg(qRound(candidate.x)).arg(qRound(candidate.y)).arg(methodName(candidate.method))+radius);
    const auto name=id.isEmpty() ? ui("请搜索并选择地名。","Search for a name, then select it.") : candidateSearch->currentText();
    choice->setText(choice->fontMetrics().elidedText(name,Qt::ElideRight,choice->width()));
    choice->setToolTip(name);
    confirm->setText((existing ? ui("候选 %1 · 更新","Update from %1") : ui("候选 %1 · 加入参考点","Add candidate %1")).arg(candidateNumber(index)));
    reviewPoints->setText(ui("查看参考点 (%1)","Review points (%1)").arg(points.size()));
    reviewPoints->setEnabled(tool==Tool::Pan);
}

void Window::Calibration::refresh() {
    const auto tool=w.canvas->tool();
    const bool picking=tool==Tool::Pick;
    const bool selecting=picking || tool==Tool::Repick || tool==Tool::Region;
    const int required=mirror->currentData().toInt()==-1 ? 3 : 2;
    const bool ready=!w.project.image.isNull();
    int enabled=0,manualCount=0;
    bool missing=false,missingManual=false;
    const auto data=w.project.anchors();
    for (const auto &v:data) {
        const auto a=v.toObject();
        if (!a["enabled"].toBool(true)) continue;
        if (!w.catalog.find(a["id"].toString())) {
            missing=true;
            if (a["source"]!="automatic") missingManual=true;
            continue;
        }
        ++enabled;
        if (a["source"]!="automatic") ++manualCount;
    }
    const auto id=selectedFeature();
    const bool exists=!id.isEmpty() && std::any_of(data.begin(),data.end(),[&](const QJsonValue &p){
        return p.toObject()["id"]==id;
    });
    w.pick->setEnabled(ready && !selecting && !id.isEmpty());
    w.pick->setText(exists ? ui("更新此坑中心","Update center") : ui("在照片上取点","Pick on photo"));
    cancel->setVisible(picking);
    repickPoint->setEnabled(ready && !selecting && w.anchors->currentItem() &&
                            w.catalog.find(w.anchors->currentItem()->data(Qt::UserRole).toString()));
    removePoint->setEnabled(!selecting && w.anchors->currentItem());
    solve->setEnabled(ready && enabled>=required && !selecting && !missing);
    guided->setEnabled(ready && manualCount>0 && !selecting && !missingManual);
    solve->setToolTip(ui("至少需要 %1 个分散的参考点。","Requires at least %1 well-spaced points.").arg(required));
    QString details=ui("%1 个有效参考点 · 最少 %2 个","%1 enabled points · %2 required").arg(enabled).arg(required);
    if (missing) details+="\n"+ui("部分参考点地名缺失，请停用或移除后重试。",
                                 "Some names are missing from the catalog. Disable or remove those points.");
    if (enabled==2) details+="\n"+ui("两点无法判断镜像或独立检验误差。请指定镜像方向，或补充参考点。",
                                     "Two points cannot establish orientation or independently check error. Choose an orientation or add more points.");
    if (w.project.camera) {
        const auto &m=w.project.camera->m;
        const bool mirrored=m[0]*m[4]-m[1]*m[3]<0;
        if (required==2 && mirrored!=mirror->currentData().toBool())
            details+="\n"+ui("所选镜像方向与当前配准不同，重新校准后生效。",
                              "The chosen orientation differs from the current fit. Recalibrate to apply it.");
    }
    count->setText(details);
    if (const auto *f=picking ? w.catalog.find(w.pickedId) : nullptr)
        guide->setText(ui("%1 · 点击地形中心，Esc 取消。","%1 · Click the center. Esc cancels.")
                       .arg(f->display(w.language=="zh_TW" ? "双语（繁体）" : "双语")));
    else if (!id.isEmpty())
        guide->setText(exists ? ui("已有此参考点。按回车重选中心。","Already marked. Press Return to replace its center.")
                              : ui("按回车或双击地名，在照片上取点。","Press Return or double-click a name to mark its center."));
    else if (!w.search->text().trimmed().isEmpty())
        guide->setText(matches->count() ? ui("双击地名取点，或用 ↑ ↓ 选择后按回车。","Double-click a name, or use ↑ ↓ and Return.")
                                       : ui("没有匹配的地名，请试试别名。","No matches. Try an alias."));
    else if (enabled>=required)
        guide->setText(ui("可校准，也可搜索地名继续取点。","Ready to calibrate. Search to add more points."));
    else if (manualCount)
        guide->setText(ui("可尝试辅助识别，手动校准还需 %1 个点。","Try guided recognition or add %1 points for manual calibration.")
                       .arg(required-enabled));
    else guide->setText(ui("搜索地名，按回车选择。还需 %1 个参考点。","Search and press Return to select. %1 more points needed.")
                       .arg(required-enabled));
    review();
}

void Window::addPoint(const QString &id,QPointF p) {
    if (!catalog.find(id) || p.x()<0 || p.y()<0 || p.x()>=project.image.width() || p.y()>=project.image.height()) return;
    change([&]{
        QJsonArray data=project.anchors();
        QJsonObject entry{{"id",id},{"pixel",pair(p)},{"enabled",true},{"source","manual"}};
        for (int i=data.size()-1; i>=0; --i) if (data.at(i).toObject()["id"]==id) data.removeAt(i);
        data.append(entry);
        project.json["anchors"]=data;
    });
    const bool manual=calibration->manual->isChecked();
    search->clear();
    anchors->setCurrentRow(anchors->count()-1);
    if (manual) {
        search->setFocus();
        calibration->reveal(calibration->guided);
    }
    inform(ui("已记录参考点，请重新校准。","Point recorded. Recalibrate to update the labels."));
}

void Window::refreshAnchors() {
    const QSignalBlocker lock(anchors);
    auto &diag=calibration->diagnostics;
    diag.update(project,catalog,scene,calibration->mirror->currentData().toInt());
    canvas->setSuspectAnchor(diag.suspect);
    canvas->setAnchorOffsets(diag.offsets);
    int index=0;
    QString suspectName;
    const auto points=project.anchors();
    for (const auto &item:points) {
        const auto a=item.toObject();
        const auto id=a["id"].toString();
        const auto *feature=catalog.find(id);
        auto name=feature ? feature->display(language=="en" ? "英文" : language=="zh_TW" ? "繁体中文" : "中文") : id;
        const auto pixel=point(a["pixel"]);
        const auto error=diag.errors.at(index);
        auto hint=ui("中心 X %1，Y %2","Center X %1, Y %2").arg(pixel.x(),0,'f',1).arg(pixel.y(),0,'f',1);
        if (!feature) hint+="\n"+ui("地名库中找不到此地形。","This feature is missing from the catalog.");
        if (std::isfinite(error.residual)) hint+="\n"+ui("拟合偏差 %1 px","Fit error %1 px").arg(error.residual,0,'f',2);
        if (std::isfinite(error.check)) hint+="\n"+ui("留出该点后，其他点预测它的偏差为 %1 px。",
            "Prediction error with this point left out: %1 px.").arg(error.check,0,'f',2);
        if (index==diag.suspect) {
            suspectName=feature ? feature->display(language=="zh_TW" ? "双语（繁体）" : "双语") : id;
            hint+="\n"+ui("建议核对该点，必要时停用后重新校准。","Check this point. You can disable it and recalibrate.");
        }
        // A checkbox can synchronously refresh this list. Keep that item alive.
        auto *it=index<anchors->count() ? anchors->item(index) : new QListWidgetItem(anchors);
        it->setText(QString("%1. %2    %3").arg(index+1).arg(name,std::isfinite(error.residual)
                    ? QString("%1 px").arg(error.residual,0,'f',2) : QStringLiteral("—")));
        it->setToolTip(name+"\n"+hint);
        it->setData(Qt::UserRole,id);
        it->setForeground(index==diag.suspect ? QBrush(QColor("#ffb36b")) : QBrush());
        it->setCheckState(a["enabled"].toBool(true) ? Qt::Checked : Qt::Unchecked);
        ++index;
    }
    while (anchors->count()>index) delete anchors->takeItem(anchors->count()-1);
    anchors->setVisible(index!=0);
    if (index) {
        const int height=std::max(anchors->sizeHintForRow(0),anchors->fontMetrics().height()+10);
        anchors->setFixedHeight(std::min(5,index)*height+12);
    }
    const auto info=project.json.value("automatic_recognition").toObject();
    QString text=project.camera ? ui("已配准","Registered") :
        ui("整月和局部照片均可识别。请先核对 UTC。","Check UTC before matching full or cropped lunar photos.");
    if (project.camera) {
        const auto &m=project.camera->m;
        const bool mirrored=m[0]*m[4]-m[1]*m[3]<0;
        text+=" · "+(mirrored ? ui("镜像","Mirrored") : ui("不镜像","Normal"));
        const auto rms=info["rms"].toDouble(info["rms_px"].toDouble(NAN));
        if (std::isfinite(rms)) text+=QString(" · RMS %1 px").arg(rms,0,'f',2);
        const int inliers=info["image_inliers"].toInt();
        const auto names=info["matched_names"].toArray();
        if (inliers>0) text+="\n"+ui("影像内点 %1","Image inliers %1").arg(inliers);
        if (!names.isEmpty())
            text+=(inliers>0 ? " · " : "\n")+ui("地名匹配 %1","Matched names %1").arg(names.size());
    }
    if (!suspectName.isEmpty()) text+="\n"+ui("建议复核参考点 %1 · %2","Check point %1 · %2").arg(diag.suspect+1).arg(suspectName);
    if (project.camera && QDateTime::fromString(project.json.value("utc").toString(),Qt::ISODate)!=
        QDateTime::fromString(project.json.value("geometry").toObject()["utc"].toString(),Qt::ISODate))
        text+="\n"+ui("拍摄时间与已存配准不同。","Capture time differs from the saved calibration.");
    if (info["mask_changed"].toBool()) text+="\n"+ui("排除区域已修改，请重新识别。","Exclusion mask changed. Run recognition again.");
    calibration->report->setText(text);
    calibration->report->setToolTip(info["method"].toString());
    calibration->refresh();
}

void Window::setCandidates(const QList<MNCandidate> &values,int index) {
    auto *panel=calibration;
    const bool retained=&values==&candidates || (!values.isEmpty() && values.constData()==candidates.constData());
    if (!retained) panel->detected=!project.image.isNull() && panel->photo==project.image.cacheKey();
    if (panel->photo!=project.image.cacheKey()) {
        panel->photo=project.image.cacheKey();
        panel->assisted->setChecked(false);
        panel->manual->setChecked(false);
        search->clear();
    }
    if (!retained) {
        panel->detectionSettings=project.json.value("crater_detection").toObject();
        panel->mask=project.json.value("recognition_mask").toObject();
        panel->clearCandidateName();
    }
    candidates=values;
    selectedCandidate=candidates.isEmpty() ? -1 : std::clamp(index,0,int(candidates.size())-1);
    const QSignalBlocker block(detections);
    detections->clear();
    for (int i=0;i<candidates.size();++i)
        candidateItem(new QListWidgetItem(detections),i,candidates.at(i));
    if (!candidates.isEmpty()) {
        const int height=std::max(detections->sizeHintForRow(0),detections->fontMetrics().height()+8);
        detections->setFixedHeight(std::min<int>(3,candidates.size())*height+12);
    }
    if (selectedCandidate>=0) detections->setCurrentRow(selectedCandidate);
    canvas->setCandidates(candidates);
    canvas->selectCandidate(selectedCandidate);
    panel->review();
    if (selectedCandidate>=0 && panel->assisted->isChecked() && tabs->currentIndex()==0)
        panel->reveal(panel->candidateSearch);
}

void Window::editMask(const QJsonObject &op) {
    if (op.isEmpty() && canvas->maskTool()) canvas->setTool(canvas->tool()); // Discard unfinished vertices too.
    change([&]{
        auto mask=project.json.value("recognition_mask").toObject();
        auto operations=mask["operations"].toArray();
        if (op.isEmpty()) operations={};
        else {
            auto count=op["points"].toArray().size();
            for (auto existing : operations) count+=existing.toObject()["points"].toArray().size();
            if (count>16384 || operations.size()>=128 || op["points"].toArray().size()>2048)
                fail(ui("蒙版点数超出限制，请缩短笔画或清空蒙版。","Mask too large. Shorten the stroke or clear the mask."));
            operations.append(op);
        }
        mask["operations"]=operations;
        if (!op.isEmpty() || !mask.contains("enabled")) mask["enabled"]=true;
        writeMask(mask);
    },Update::Values,{},MaskStep::Edit);
}
} // namespace moon
