// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "LabelFonts.h"
#include <QtWidgets>
#include <algorithm>
#include <utility>

namespace moon {
namespace {
struct Preset { const char *name, *id, *palette, *paletteTitle; int elevation,contours; };
constexpr Preset presets[] = {
    {"原始标注","standard","terrain","地形色",35,65},
    {"中世纪风","manuscript","antique","靛蓝与古金",72,48},
    {"旷野地形图","topographic","wilderness","旷野橄榄棕",100,75},
    {"蓝晒星图","cyanotype","cyanotype","普鲁士蓝",90,55},
    {"铜版图录","copperplate","copperplate","铜橙与青绿",90,50},
    {"水墨朱砂","inkwash","inkwash","墨灰与暖白",78,62},
    {"红警地形图","redalert","redalert","草绿与沙土",100,32},
    {"月面地形图集","relief_atlas","relief_atlas","蓝青与赭石",96,72}
};

int percent(double fraction) {
    return int(std::nearbyint(fraction*100.));
}

// Returning to the displayed value must not round a legacy project's more
// precise font sizes, layer opacities or reorder its type filter.
bool sameSetting(const QString &key, const QJsonValue &stored, const QJsonValue &selected) {
    if (stored==selected) return true;
    if (key=="kind" && selected.isArray()) {
        const auto values=stored.isString() ? QJsonArray{stored} : stored.toArray();
        const auto chosen=selected.toArray();
        return values.size()==chosen.size() && std::all_of(values.begin(),values.end(),
            [&](const QJsonValue &kind){return chosen.contains(kind);});
    }
    if (!stored.isDouble() || !selected.isDouble()) return false;
    if (key=="font_percent" || key=="font_step_percent") {
        const double shown=QString::number(stored.toDouble(),'f',2).toDouble();
        return selected.toDouble()==std::clamp(shown,key=="font_percent" ? .05 : 0.,8.);
    }
    return key.endsWith("_opacity") && percent(stored.toDouble())==percent(selected.toDouble());
}

QColor chooseColor(QWidget *parent,const QString &title,const QColor &initial) {
    QColorDialog dialog(parent);
    // Switching from the native picker can recreate the controls on macOS.
    // Set the project colour after selecting the translatable Qt picker.
    dialog.setOption(QColorDialog::DontUseNativeDialog);
    dialog.setCurrentColor(initial);
    dialog.setObjectName("annotationColorDialog");
    dialog.setWindowTitle(title);
    const QHash<QString,QString> captions{
        {"Basic colors",ui("基本颜色")},{"Custom colors",ui("自定义颜色")},
        {"Hue:",ui("色相：")},{"Sat:",ui("饱和度：")},{"Val:",ui("明度：")},
        {"Red:",ui("红：")},{"Green:",ui("绿：")},{"Blue:",ui("蓝：")},
        {"HTML:",ui("颜色代码：")},{"Alpha channel:",ui("不透明度：")},
        {"Pick Screen Color",ui("拾取屏幕颜色")},{"Add to Custom Colors",ui("添加到自定义颜色")},
        {"OK",ui("确定")},{"Cancel",ui("取消")}
    };
    auto translate=[&](auto *control){
        const auto caption=captions.constFind(control->text().remove('&'));
        if (caption!=captions.cend()) control->setText(*caption);
    };
    for (auto *label:dialog.findChildren<QLabel *>()) translate(label);
    for (auto *button:dialog.findChildren<QAbstractButton *>()) translate(button);
    return dialog.exec()==QDialog::Accepted ? dialog.selectedColor() : QColor{};
}

QSpinBox *sliderEditor(QSlider *slider,const QString &id,const QString &name,const QString &suffix={}) {
    auto *editor=new QSpinBox;
    editor->setObjectName(id);
    editor->setRange(slider->minimum(),slider->maximum());
    editor->setKeyboardTracking(false);
    editor->setSuffix(suffix);
    editor->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    editor->setFixedWidth(suffix.isEmpty() ? 72 : 82);
    editor->setAccessibleName(name);
    slider->setAccessibleName(name);
    QObject::connect(editor,&QSpinBox::valueChanged,slider,&QSlider::setValue);
    QObject::connect(slider,&QSlider::valueChanged,editor,&QSpinBox::setValue);
    return editor;
}

void stageValue(QJsonObject &pending,const QJsonObject &current,const QString &key,const QJsonValue &value) {
    const auto original=(current.contains(key) ? current : Project::styleDefaults()).value(key);
    if (sameSetting(key,original,value)) pending.remove(key);
    else pending.insert(key,value);
}
}


QJsonObject Window::annotationStyle() const {
    auto style=project.style();
    for (auto i=pendingStyle.constBegin();i!=pendingStyle.constEnd();++i) style.insert(i.key(),i.value());
    return style;
}

void Window::stageStyle(const QJsonObject &updates) {
    if (syncing || task || project.image.isNull()) return;
    const auto current=project.style();
    for (auto i=updates.constBegin();i!=updates.constEnd();++i)
        stageValue(pendingStyle,current,i.key(),i.value());
    // The caption list describes the applied document until regeneration.
    sync(false);
}

void Window::applyStyle() {
    if (task || !project.camera) return;
    auto style=annotationStyle();
    if (pendingStyle.contains("font_percent"))
        style["font_size"]=std::max(6,int(std::nearbyint(std::min(project.image.width(),project.image.height())*
                                               style.value("font_percent").toDouble()/100.)));
    const auto keys=pendingStyle.keys();
    const bool repaintOnly=!keys.isEmpty() && std::all_of(keys.cbegin(),keys.cend(),[](const QString &key){
        return key=="contour_interval" || key=="elevation_palette" ||
               key=="contour_opacity" || key=="elevation_opacity";
    });
    const bool terrain=style.value("contour_enabled").toBool() || style.value("elevation_enabled").toBool();
    const auto message=terrain ? ui("正在生成地图…","Preparing map…") : ui("正在排布标注…","Placing labels…");
    run(message,[this,style,repaintOnly,base=scene.map](const Project &snapshot,MNTask *token) {
        Result result;
        if (mn_task_cancelled(token)) return result;
        auto next=snapshot;
        next.json["style"]=style;
        Scene prepared;
        prepared.map=base;
        prepared.map.refresh(next);
        if (mn_task_cancelled(token)) return result;
        if (!repaintOnly) {
            prepared.rebuild(next,catalog);
            prepared.warmPreviews(token);
        }
        // Publish both objects together. A failed or cancelled job leaves
        // the old scene, undo stack and staged settings intact.
        result.accept=[this,style,repaintOnly,prepared=std::move(prepared)]() mutable {
            pendingStyle={};
            auto publish=[&] {
                if (repaintOnly) scene.map=std::move(prepared.map);
                else {
                    prepared.saveRims(project);
                    scene=std::move(prepared);
                }
            };
            if (project.style()==style) {
                // Explicit regeneration with unchanged settings has no undo step.
                publish();
                canvas->refresh();
                sync();
            } else {
                change([&]{ project.json["style"]=style; publish(); },
                       repaintOnly ? Update::Light : Update::Prepared);
            }
            inform(ui("已重新生成标注","Labels regenerated"));
        };
        return result;
    },true);
}


QWidget *Window::annotationPanel() {
    QVBoxLayout *layout;
    auto *header = new QWidget;
    auto *head = new QVBoxLayout(header);
    head->setContentsMargins(15,13,15,0);
    summary = new QLabel;
    summary->setObjectName("count");
    auto *apply = button(ui("重新生成标注","Regenerate labels"),[this]{ applyStyle(); },"apply");
    apply->setToolTip(ui("应用本页的标注与地图设置，保留手工修改的名称和位置。"));
    onSync([this,apply]{ apply->setEnabled(project.camera.has_value()); });
    head->addWidget(row({apply,summary}));
    auto *pending=note(ui("设置已改，需重新生成","Settings changed. Regenerate to apply."));
    pending->setObjectName("pendingStyle");
    onSync([this,pending]{pending->setVisible(!pendingStyle.isEmpty());});
    auto *tab = page(layout,header);

    // All controls store project-format values independent of the UI language.
    auto flag = [this](QVBoxLayout *box,const QString &name,const QString &key,bool def=false,Update mode=Update::Layout){
        auto *b=toggle(name,[this,key,def]{return annotationStyle().value(key).toBool(def);},
                       [this,key,mode,def](bool value){
            if (mode==Update::Layout) stageStyle({{key,value}});
            else {
                const bool onlyStaged=!pendingStyle.take(key).isUndefined() && project.style().value(key).toBool(def)==value;
                if (onlyStaged) { sync(false); return; }
                change([&]{project.setStyle(key,value);},mode);
            }
        });
        b->setObjectName(key);
        if (box) box->addWidget(b);
        return b;
    };
    auto choice = [this](QVBoxLayout *box,const QString &name,const QString &key,const QList<QPair<QString,QVariant>> &items) {
        auto *cb=selector(items,[this,key,def=items.first().second]{
            const auto v=annotationStyle().value(key);
            if (v.isUndefined()) return def;
            if (key=="grid_spacing") return QVariant(v.toInt());
            return v.toVariant();
        },[this,key](QVariant value){
            stageStyle({{key,QJsonValue::fromVariant(value)}});
        });
        cb->setObjectName(key);
        field(box,name,cb);
        return cb;
    };
    auto number=[this](const QString &key,int decimals,double low,double high,double step,double def,const QString &suffix){
        auto *box=new QDoubleSpinBox;
        box->setObjectName(key);
        box->setDecimals(decimals);
        box->setRange(low,high);
        box->setSingleStep(step);
        box->setSuffix(suffix);
        box->setKeyboardTracking(false);
        onSync([this,box,key,def]{box->setValue(annotationStyle().value(key).toDouble(def));});
        connect(box,&QDoubleSpinBox::valueChanged,this,[this,key](double value){
            stageStyle({{key,value}});
        });
        return box;
    };
    auto opacity=[this,pending](QVBoxLayout *box,const QString &name,const QString &key,double def){
        auto *slider=new QSlider(Qt::Horizontal);
        slider->setObjectName(key);
        slider->setRange(0,100);
        auto *editor=sliderEditor(slider,key+"_value",name,"%");
        const auto tip=key=="label_opacity"
            ? ui("实时调整文字和描边。引线、坑缘和地图保持不变。",
                 "Change text and halo opacity without affecting leaders, rims or the map.")
            : ui("首次应用后，拖动立即更新图层不透明度；滚轮只滚动面板。");
        slider->setToolTip(tip);
        editor->setToolTip(tip);
        onSync([this,slider,key,def]{slider->setValue(percent(annotationStyle().value(key).toDouble(def)));});
        const auto prefix=key.section('_',0,0)+"_";
        connect(slider,&QSlider::valueChanged,this,[this,pending,key,prefix](int value){
            if (syncing || task || project.image.isNull()) return;
            if (key!="label_opacity") {
                // Stage a layer's opacity with its source/interval/palette.
                // Do not scan other panels or rebuild the list during a drag.
                bool staged=pendingStyle.contains("art_style");
                for (auto i=pendingStyle.constBegin(); !staged && i!=pendingStyle.constEnd(); ++i)
                    staged=i.key()!=key && i.key().startsWith(prefix);
                if (staged) stageValue(pendingStyle,project.style(),key,value/100.);
                else pendingStyle.remove(key);
                pending->setVisible(!pendingStyle.isEmpty());
                if (staged) return;
            }
            change([&]{project.setStyle(key,value/100.);},Update::Light,key);
        });
        field(box,name,row({slider,editor}));
    };
    auto color=[this](QVBoxLayout *box,const QString &caption,const QString &key,const QString &def){
        auto *b=button({},[this,caption,key,def]{
            const auto selected=chooseColor(this,caption,QColor(annotationStyle().value(key).toString(def)));
            if (selected.isValid()) stageStyle({{key,selected.name()}});
        },key);
        onSync([this,b,key,def]{
            const auto value=annotationStyle().value(key).toString(def);
            if (b->text()==value) return;
            QPixmap swatch(16,16);
            swatch.fill(QColor(value));
            b->setIcon(QIcon(swatch));
            b->setText(value);
        });
        field(box,caption,b);
    };
    auto *art = new QComboBox;
    art->setObjectName("art_style");
    art->setToolTip(ui("艺术样式会同时打开高程着色和等高线，细节在“地图图层”中调整。"));
    for (const auto &preset:presets) art->addItem(ui(preset.name),preset.id);
    onSync([this,art]{art->setCurrentIndex(std::max(0,art->findData(annotationStyle().value("art_style").toString("standard"))));});
    connect(art,&QComboBox::activated,this,[this](int i){
        if (i<0 || i>=int(std::size(presets))) return;
        const auto &preset = presets[i];
        QJsonObject updates{{"art_style",preset.id},{"elevation_enabled",i!=0},
                            {"contour_enabled",i!=0},{"map_light_mask",i!=0}};
        if (i) {
            updates["elevation_palette"]=preset.palette;
            updates["elevation_opacity"]=preset.elevation/100.;
            updates["contour_opacity"]=preset.contours/100.;
        } else {
            updates["terminator_enabled"]=false;
            updates["grid_spacing"]=0;
        }
        stageStyle(updates);
    });
    field(layout,ui("艺术样式","Style"),art);
    auto *languageChoice=choice(layout,ui("名称语言","Names"),"language",{
        {ui("双语（简体）"),"双语"},{ui("双语（繁体）"),"双语（繁体）"},{ui("简体中文"),"中文"},
        {ui("繁体中文"),"繁体中文"},{ui("英语"),"英文"}});
    languageChoice->setToolTip(ui("中文译名未收录时显示官方原名。繁体选项由简体译名经 OpenCC 转换。"));
    auto *font=number("font_percent",2,.05,8,.1,1.8,"%");
    font->setToolTip(ui("最大字号按照片短边计算；递减为 0 时所有目标使用此字号。调整后点击重新生成标注。"));
    font->setAccessibleName(ui("字号（短边比例）"));
    auto *count=number("max_labels",0,1,1000,1,200,"");
    count->setAccessibleName(ui("最多显示"));
    layout->addWidget(row({new QLabel(ui("字号","Size")),font,new QLabel(ui("数量","Limit")),count}));
    auto *follow=flag(nullptr,ui("沿地形排列名称","Follow landform shapes"),"follow_feature_paths");
    follow->setToolTip(ui("月溪、山脉等沿地形走向排字，普通与艺术样式共用。路径过短、弯折过急或资料不足时保留普通标注；字号最多缩小 35%。修改后点击重新生成标注。"));
    head->addWidget(row({follow,pending}));
    auto *onlyNames=flag(layout,ui("仅标注受光地形","Label illuminated features only"),"illuminated_only",true,Update::Light);
    auto *onlyMap=flag(layout,ui("地图仅覆盖受光区域","Restrict map to illuminated areas"),"map_light_mask",false,Update::Light);
    onlyNames->setToolTip(ui("检查照片上的坑体与坑缘明暗，保留亮坑缘、暗坑底；避免日期计算误删可见地形。"));
    onlyMap->setToolTip(ui("按照片明暗限制高程、等高线和经纬网。地名和晨昏线分别控制。",
                          "Limit elevation, contours and the grid by photo brightness. Names and the terminator have separate controls."));
    auto *threshold=new QSlider(Qt::Horizontal);
    threshold->setObjectName("map_light_threshold");
    threshold->setRange(0,255);
    auto *value=sliderEditor(threshold,"lightReadout",ui("受光阈值","Threshold"));
    threshold->setToolTip(ui("地名与地图共用照片亮度阈值；调高减少受光范围，调低扩大。拖动只切换显隐，保留标签位置。"));
    value->setToolTip(threshold->toolTip());
    auto *automatic = button(ui("自动","Auto"),[this]{
        if (project.style().value("map_light_threshold").isDouble())
            change([this]{project.setStyle("map_light_threshold","auto");},Update::Light);
    },"automaticLight");
    automatic->setCheckable(true);
    automatic->setToolTip(ui("重新使用照片自动估计的受光阈值。"));
    connect(automatic,&QPushButton::clicked,this,[this,automatic]{
        automatic->setChecked(!project.style().value("map_light_threshold").isDouble());
    });
    onSync([this,threshold,value,automatic,onlyNames,onlyMap]{
        const auto level=project.style().value("map_light_threshold");
        threshold->setValue(level.toInt(scene.map.automaticLevel()));
        value->setValue(threshold->value());
        const auto s=annotationStyle();
        const bool hasMap=s["grid_spacing"].toInt() || s["elevation_enabled"].toBool() || s["contour_enabled"].toBool();
        onlyMap->setEnabled(hasMap);
        const bool active=onlyNames->isChecked() || (hasMap && onlyMap->isChecked());
        threshold->setEnabled(active);
        value->setEnabled(active);
        automatic->setEnabled(active && !project.image.isNull());
        automatic->setChecked(!level.isDouble());
    });
    connect(threshold,&QSlider::valueChanged,this,[this,automatic](int level){
        if (syncing) return;
        automatic->setChecked(false);
        change([&]{project.setStyle("map_light_threshold",level);},Update::Light,"map_light_threshold");
    });
    field(layout,ui("受光阈值","Threshold"),row({threshold,value,automatic}));
    opacity(layout,ui("文字不透明度","Text opacity"),"label_opacity",1.);
    auto *overview=flag(layout,ui("照片区域示意图","Show overview"),"overview_enabled",false,Update::Light);
    overview->setToolTip(ui("按工程的月相、天平动和月轴方向显示整月，边框表示取景范围；按住 Cmd / Ctrl 拖动，位置随工程保存。"));
    auto *info=button(ui("地形介绍","Feature details"),[this]{
        const bool start=canvas->tool()!=Canvas::Tool::Info;
        const bool visible=canvas->view().labels && project.style()["label_opacity"].toDouble(1)>0 &&
            std::any_of(scene.labels.cbegin(),scene.labels.cend(),[](const auto &entry){return entry.visible;});
        if (start && !visible) {
            inform(ui("请先生成并显示地名标注。","Generate and show annotations first."));
            sync();
            return;
        }
        canvas->setTool(start ? Canvas::Tool::Info : Canvas::Tool::Pan);
        if (start) canvas->setFocus();
        inform(start ? ui("请点选照片上的地名标注，按 Esc 退出。","Click a label. Press Esc to finish.") : QString());
        sync();
    });
    info->setObjectName("featurePickButton");
    info->setToolTip(ui("点击后，在照片上点一个地名标注。"));
    info->setCheckable(true);
    auto refreshInfo=[this,info]{
        bool active=canvas->tool()==Canvas::Tool::Info;
        info->setChecked(active);
        info->setText(active ? ui("退出点选","Exit inspection") : ui("地形介绍","Feature details"));
    };
    connect(canvas,&Canvas::toolChanged,info,refreshInfo);
    onSync(refreshInfo);
    auto *browse=button(ui("查看标签","Browse labels"),[]{},"browseLabels");
    head->addWidget(row({info,browse}));

    auto *content=section(layout,ui("标注内容","Features"));
    field(content,ui("最小直径","Minimum diameter"),number("min_diameter",2,0,3000,1,40," km"));
    auto *sites=flag(content,ui("显示着陆点","Show landing sites"),"show_landing_sites");
    sites->setToolTip(ui("按公开坐标标注，使用小档字号。勾选后点击重新生成标注。"));
    color(content,ui("着陆点颜色","Landing site color"),"landing_color","#79d9ef");
    QToolButton *typeToggle;
    auto *kinds=section(content,ui("地形类别","Feature types"),false,&typeToggle);
    typeToggle->setObjectName("featureTypes");
    auto *all=panelCheckBox(ui("全部","All"));
    all->setObjectName("allKinds");
    all->setToolTip(ui("取消全选后，可单独勾选地形类别。","Uncheck All to pick individual feature types."));
    kinds->addWidget(all);
    auto setKinds=[this,kinds,all]{
        if (syncing) return;
        if (all->isChecked()) { stageStyle({{"kind","全部"}}); return; }
        QStringList chosen;
        for (int i=1;i<kinds->count();++i) {
            const auto *item=static_cast<QCheckBox *>(kinds->itemAt(i)->widget());
            if (item->isChecked()) chosen.append(item->property("kind").toString());
        }
        chosen.sort();
        stageStyle({{"kind",QJsonArray::fromStringList(chosen)}});
    };
    connect(all,&QCheckBox::toggled,this,setKinds);
    onSync([this,kinds,all,typeToggle,setKinds,buttons=QHash<QString,QCheckBox *>{},
            snapshot=QList<Feature>{},image=qint64(-1)]() mutable {
        const auto filter=annotationStyle().value("kind");
        const bool every=filter.isUndefined() || filter=="全部";
        auto selected=filter.toArray();
        if (!every && filter.isString()) selected.append(filter);
        const bool newPhoto=project.image.cacheKey()!=image;
        if (newPhoto || snapshot.constData()!=catalog.features.constData()) {
            image=project.image.cacheKey();
            snapshot=catalog.features;
            QSet<QString> types;
            for (const auto &feature:std::as_const(snapshot))
                if (!feature.landing()) types.insert(feature.kind);
            for (const auto &kind:selected) types.insert(kind.toString());
            for (auto it=buttons.begin(); it!=buttons.end();) {
                if (types.contains(it.key()) || (!newPhoto && it.value()->isChecked())) { ++it; continue; }
                kinds->removeWidget(it.value());
                it.value()->hide();
                it.value()->deleteLater();
                it=buttons.erase(it);
            }
            QStringList names=types.values();
            names.sort();
            for (const auto &kind:names) {
                if (buttons.contains(kind)) continue;
                auto *item=panelCheckBox(featureTypeLabel(kind));
                item->setObjectName("kind-"+kind);
                item->setProperty("kind",kind);
                kinds->addWidget(item);
                buttons.insert(kind,item);
                connect(item,&QCheckBox::toggled,this,setKinds);
            }
        }
        all->setChecked(every);
        QStringList names;
        for (auto it=buttons.cbegin();it!=buttons.cend();++it) {
            auto *item=it.value();
            item->setEnabled(!every);
            // "All" temporarily disables the subset without destroying it.
            if (!every || newPhoto) item->setChecked(selected.contains(it.key()));
            if (item->isChecked()) names<<item->text();
        }
        names.sort();
        const auto selection=every ? ui("全部","All") :
            names.isEmpty() ? ui("未选择","None") : ui("已选 %1 类","%1 selected").arg(names.size());
        typeToggle->setText(ui("地形类别","Feature types")+" · "+selection);
        typeToggle->setToolTip(every || names.isEmpty() ? selection : names.join('\n'));
    });


    auto *text=section(layout,ui("文字样式","Typography"));
    auto *families=new QComboBox;
    families->setObjectName("font_family");
    families->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    families->setMinimumContentsLength(10);
    families->setView(new QListView(families));
    families->setMaxVisibleItems(14);
    families->addItem(ui("默认字体","Default font"),QString{});
    auto installed=QFontDatabase::families();
    installed.sort(Qt::CaseInsensitive);
    for (const auto &family:std::as_const(installed))
        if (!QFontDatabase::isPrivateFamily(family)) families->addItem(family,family);
    const int installedCount=families->count();
    onSync([this,families,installedCount]{
        const auto requested=annotationStyle().value("font_family").toString();
        if (families->count()>installedCount && families->itemData(installedCount)!=requested)
            families->removeItem(installedCount);
        int index=requested.isEmpty() ? 0 : families->findData(requested);
        if (index<0) {
            index=families->count();
            families->addItem(ui("%1（未安装）","%1 (not installed)").arg(requested),requested);
        }
        families->setCurrentIndex(index);
        families->setToolTip(index==installedCount
            ? ui("本机未安装 %1。当前使用内置字体，工程仍保留原字体名称。",
                 "%1 is unavailable. The bundled font is shown and the requested family is preserved.").arg(requested)
            : ui("选择本机字体。缺少的字符用默认字体显示；选好后点击重新生成标注。"));
    });
    connect(families,&QComboBox::currentIndexChanged,this,[this,families](int index){
        if (index>=0) stageStyle({{"font_family",families->itemData(index).toString()}});
    });
    field(text,ui("字体","Font"),families);
    text->addWidget(button(ui("恢复默认字体","Default font"),[this]{stageStyle({{"font_family",""}});},"defaultFont"));
    choice(text,ui("字重","Weight"),"font_weight",{{ui("粗体","Bold"),"bold"},{ui("常规","Regular"),"normal"}});
    color(text,ui("文字与引线颜色","Text and leader color"),"color","#f5f5f2");
    auto *step=number("font_step_percent",2,0,8,.05,.3,"%");
    step->setToolTip(ui("每档从最大字号中减去指定的百分点。设为 0 使用统一字号，最小为原图 6 像素。",
                        "Subtract this many percentage points per tier. Set 0 for one size. Minimum 6 image pixels."));
    field(text,ui("字号递减","Size step"),step);
    auto *hint=note({});
    hint->setObjectName("fontSizes");
    text->addWidget(hint);
    onSync([this,hint]{
        const auto style=annotationStyle();
        const auto maximum=style["font_percent"].toDouble(1.8),step=style["font_step_percent"].toDouble(.3);
        QStringList sizes,percentages;
        for (int i=0;i<(step>0 ? 3 : 1);++i) {
            const auto ratio=std::max(.05,maximum-step*i);
            const auto pixels=std::min(project.image.width(),project.image.height())*ratio/100.;
            const auto rounded=std::nearbyint(std::nearbyint(pixels*1e9)/1e9);
            sizes<<QString::number(int(std::clamp(rounded,6.,4096.)));
            percentages<<QString::number(ratio,'f',2)+"%";
        }
        const auto title=step>0 ? ui("大 / 中 / 小","Large / medium / small") : ui("统一字号","Uniform size");
        hint->setText(title+"   "+percentages.join(" / ")+"\n"+ui("原图字号","Image font sizes")+"   "+sizes.join(" / ")+" px");
        hint->setVisible(style["art_style"].toString("standard")=="standard");
    });

    auto *placement=section(layout,ui("排版与坑缘圈","Layout and crater rims"));
    auto *optimize=flag(placement,ui("自动避让","Avoid overlap"),"optimize_layout",true);
    optimize->setToolTip(ui("重要地形先排，普通标注让位；避让标签、中心和引线。保留手动拖动的位置。"));
    auto *outlines=flag(placement,ui("大坑显示坑缘圈","Show large crater rims"),"crater_outlines",true);
    outlines->setToolTip(ui("直径至少 35 km 且在照片中足够大的环形山显示轮廓，小坑保留短引线。"));
    auto *shape=choice(placement,ui("轮廓形状","Outline"),"crater_outline_shape",
                       {{ui("椭圆","Ellipse"),"ellipse"},{ui("坑缘轮廓（手绘风）"),"terrain"}});
    shape->setToolTip(ui("按高程提取不规则坑缘。数据不足时显示目录参考圈。",
                        "Trace the rim from elevation data, using the catalog outline if a trace is unavailable."));
    auto *outlineStatus=note(ui("部分坑缘未能从高程中提取，仍显示目录参考圈。"));
    outlineStatus->setObjectName("outlineStatus");
    placement->addWidget(outlineStatus);
    onSync([this,outlineStatus]{
        const auto style=project.style();
        bool missing=false;
        if (style["crater_outline_shape"]=="terrain" && style["crater_outlines"].toBool(true) &&
            style["art_style"].toString("standard")=="standard") {
            const auto rims=project.json.value("terrain_rims").toObject();
            const auto relief=project.json.value("annotation_relief").toObject().value("rims").toObject();
            for (const auto &label:std::as_const(scene.labels)) {
                if (!label.rim.isEmpty() && !rims.contains(label.id) && !relief.contains(label.id)) {
                    missing=true;
                    break;
                }
            }
        }
        outlineStatus->setVisible(missing);
    });


    QToolButton *mapToggle;
    auto *layers=section(layout,ui("地图图层","Map layers"),false,&mapToggle);
    mapToggle->setObjectName("mapLayers");
    auto *mapDem=new QPushButton(ui("导入高程","Import DEM"));
    mapDem->setObjectName("mapDEM");
    mapDem->setCursor(Qt::PointingHandCursor);
    mapDem->setToolTip(ui("导入本地 LBL、IMG 或 NPZ 高程数据。","Import a local LBL, IMG or NPZ elevation model."));
    auto *builtin=button(ui("使用内置 LOLA","Use bundled LOLA"),[this]{importElevation({});},"mapBuiltinDEM");
    auto *source=note({});
    source->setObjectName("mapElevationSource");
    layers->addWidget(source);
    layers->addWidget(row({mapDem,builtin}));
    onSync([this,builtin,source]{
        const auto path=project.json.value("terrain").toObject().value("dem_path").toString();
        builtin->setEnabled(!path.isEmpty());
        source->setText(path.isEmpty() ? ui("高程数据 · 内置 LOLA","Elevation · Bundled LOLA")
                                      : ui("高程数据 · %1","Elevation · %1").arg(QFileInfo(path).fileName()));
        source->setToolTip(path);
    });
    choice(layers,ui("经纬网","Grid"),"grid_spacing",{{ui("关闭","Off"),0},{"10°",10},{"15°",15},{"30°",30}});
    opacity(layers,ui("经纬网不透明度","Grid opacity"),"grid_opacity",.45);
    flag(layers,ui("高程着色","Elevation"),"elevation_enabled");
    QList<QPair<QString,QVariant>> palettes;
    for (const auto &preset:presets) palettes.append({ui(preset.paletteTitle),preset.palette});
    choice(layers,ui("配色","Palette"),"elevation_palette",palettes);
    opacity(layers,ui("高程不透明度","Elevation opacity"),"elevation_opacity",.35);
    flag(layers,ui("等高线","Contours"),"contour_enabled");
    auto *interval=choice(layers,ui("等高距","Interval"),"contour_interval",
                          {{ui("自动","Auto"),"auto"},{"250 m",.25},{"500 m",.5},{"1 km",1.},{"2 km",2.}});
    interval->setToolTip(ui("按真实月面高程生成，每五条加粗；细节受 DEM 分辨率限制。"));
    opacity(layers,ui("等高线不透明度","Contour opacity"),"contour_opacity",.65);
    flag(layers,ui("晨昏线","Terminator"),"terminator_enabled");
    choice(layers,ui("依据","Source"),"terminator_source",{{ui("照片估计","Photo"),"photo"},
           {ui("工程时间","Ephemeris"),"ephemeris"}});
    opacity(layers,ui("晨昏线不透明度","Line opacity"),"terminator_opacity",1.);
    auto *warning=note(ui("未找到可靠的明暗边界。可改用工程时间。","Could not detect the terminator. Try Ephemeris."));
    onSync([this,warning]{warning->setVisible(scene.map.terminatorUnreliable());});
    layers->addWidget(warning);
    auto *mapInfo=note(ui("当前照片范围内没有可用高程，请更换 DEM 或关闭高程和等高线。",
                          "No heights here. Change the DEM or disable elevation and contours."));
    layers->addWidget(mapInfo);
    onSync([this,mapInfo,interval]{
        const auto style=project.style();
        const bool missing=scene.map.elevationMissing();
        const bool automatic=style["contour_enabled"].toBool() && !style["contour_interval"].isDouble();
        mapInfo->setVisible(missing);
        auto title=ui("自动","Auto");
        if (automatic && !missing && scene.map.contourInterval()>0)
            title+=QString(" (%1 km)").arg(scene.map.contourInterval());
        interval->setItemText(0,title);
    });

    // Resolve the control list once. No searches or layout work while dragging.
    auto controls=QHash<QString,QWidget *>();
    for (auto *widget : tab->findChildren<QWidget *>())
        if (!widget->objectName().isEmpty()) controls.insert(widget->objectName(),widget);
    onSync([this,controls]{
        const auto style=annotationStyle();
        const bool original=style["art_style"].toString("standard")=="standard";
        const bool heights=style["elevation_enabled"].toBool(),lines=style["contour_enabled"].toBool();
        const bool term=style["terminator_enabled"].toBool();
        for (auto key : {"font_family","defaultFont","font_weight","font_step_percent","color","crater_outlines"})
            controls[key]->setEnabled(original);
        controls["landing_color"]->setEnabled(original && style["show_landing_sites"].toBool());
        controls["crater_outline_shape"]->setEnabled(original && style["crater_outlines"].toBool(true));
        controls["overview_enabled"]->setEnabled(project.camera.has_value());
        for (auto key : {"grid_opacity","grid_opacity_value"}) controls[key]->setEnabled(style["grid_spacing"].toInt()>0);
        for (auto key : {"elevation_palette","elevation_opacity","elevation_opacity_value"}) controls[key]->setEnabled(heights);
        for (auto key : {"contour_interval","contour_opacity","contour_opacity_value"}) controls[key]->setEnabled(lines);
        for (auto key : {"terminator_source","terminator_opacity","terminator_opacity_value"}) controls[key]->setEnabled(term);
    });

    QToolButton *listToggle;
    auto *list=section(layout,ui("标签列表","Labels"),true,&listToggle);
    listToggle->setObjectName("labelList");
    auto *status=note({});
    status->setObjectName("labelStatus");
    list->addWidget(status);
    filter=new QLineEdit;
    filter->setObjectName("labelFilter");
    filter->setClearButtonEnabled(true);
    filter->setPlaceholderText(ui("筛选标签","Filter labels"));
    list->addWidget(filter);
    connect(browse,&QPushButton::clicked,this,[this,listToggle,tab]{
        listToggle->setChecked(true);
        filter->setFocus();
        QTimer::singleShot(0,tab,[this,tab]{
            if (auto *area=tab->findChild<QScrollArea *>()) area->ensureWidgetVisible(labels);
        });
    });
    labels=new QListWidget;
    labels->setObjectName("labels");
    labels->setFixedHeight(238);
    labels->setUniformItemSizes(true);
    list->addWidget(labels);
    connect(filter,&QLineEdit::textChanged,this,[this]{refreshLabels();});
    connect(labels,&QListWidget::itemChanged,this,[this](QListWidgetItem *item){
        if (syncing) return;
        const auto id=item->data(Qt::UserRole).toString();
        const auto hidden=item->checkState()!=Qt::Checked;
        change([&]{
            project.edit(id,"hidden",hidden);
            if (!hidden) project.edit(id,"force",true);
        },Update::Layout);
    });
    connect(labels,&QListWidget::itemDoubleClicked,this,[this](QListWidgetItem *item){rename(item->data(Qt::UserRole).toString());});
    auto current=[this]{return labels->selectedItems().isEmpty() ? QString() : labels->selectedItems().first()->data(Qt::UserRole).toString();};
    nameEditor=button(ui("改名","Rename"),[this,current]{rename(current());},"renameLabel");
    nameDetails=button(ui("查看地形介绍","Show details"),[this,current]{details(current());},"labelDetails");
    list->addWidget(row({nameEditor,nameDetails}));
    connect(labels,&QListWidget::itemSelectionChanged,this,[this,current]{
        nameEditor->setEnabled(!current().isEmpty());
        nameDetails->setEnabled(!current().isEmpty());
    });
    list->addWidget(note(ui("按住 Ctrl 或 ⌘ 拖动标签、图例或示意图。双击地名可编辑文字。",
                            "Ctrl or ⌘ drag a label, legend or overview. Double-click a name to edit it.")));
    auto replaceEdits=[this](const QJsonObject &edits) {
        if (edits==project.edits()) return;
        run(ui("正在排布标注…","Placing labels…"),[this,edits,base=scene.map](const Project &snapshot,MNTask *token) {
            Result result;
            if (mn_task_cancelled(token)) return result;
            auto next=std::make_shared<Document>();
            next->project=snapshot;
            next->project.json["labels"]=edits;
            next->scene.map=base;
            next->scene.rebuild(next->project,catalog);
            if (mn_task_cancelled(token)) return result;
            next->scene.saveRims(next->project);
            next->scene.warmPreviews(token);
            // Reflow affects the applied artwork only. Keep the user's
            // unapplied style and the mask associated with this registration.
            result.accept=[this,next]{
                acceptPrepared(std::move(*next),false);
                sync();
                inform(ui("已重新生成标注","Labels regenerated"));
            };
            return result;
        },true);
    };
    auto *reflow=button(ui("重新自动排布标签","Reset label positions"),[this,replaceEdits]{
        auto edits=project.edits();
        for (const auto &id:edits.keys()) {
            auto label=edits.value(id).toObject();
            if (!label.contains("position")) continue;
            label.remove("position");
            if (label.isEmpty()) edits.remove(id);
            else edits[id]=label;
        }
        replaceEdits(edits);
    },"reflowLabels");
    reflow->setToolTip(ui("重排当前标注的位置，保留改名和隐藏状态；其他待修改设置不生效。"));
    list->addWidget(reflow);
    auto *reset=button(ui("重置手工编辑","Reset manual edits"),[replaceEdits]{
        replaceEdits({});
    },"resetLabels");
    reset->setToolTip(ui("恢复地名、默认位置和可见性，清除手工编辑。"));
    list->addWidget(reset);
    auto *update=button({},[this]{updateCatalog();},"updateCatalog");
    list->addWidget(update);
    onSync([this,update,snapshot=QList<Feature>{}]() mutable {
        if (snapshot.constData()==catalog.features.constData()) return;
        snapshot=catalog.features;
        const auto count=std::count_if(snapshot.cbegin(),snapshot.cend(),[](const Feature &f){return !f.landing();});
        update->setText(ui("更新 USGS 地名（现有 %1 项）","Update USGS names (%1 entries)").arg(QLocale().toString(qlonglong(count))));
    });
    return tab;
}

void Window::refreshLabels(bool visibilityOnly) {
    constexpr int nameRole=Qt::UserRole+1, statusRole=Qt::UserRole+2;
    enum RowStatus { Visible, Hidden, Overlap, Unlit };
    QSignalBlocker lock(labels);
    const auto selected=labels->selectedItems();
    const auto selectedId=selected.isEmpty() ? QString() : selected.first()->data(Qt::UserRole).toString();
    int restored=-1,total=0,index=0,omitted=0;
    const auto query=filter->text().trimmed();
    const bool artistic=project.style().value("art_style").toString("standard")!="standard";
    const auto overlap=ui("避让收起","Overlap"),unlit=ui("未受光","Unlit");
    for (const auto &entry:std::as_const(scene.labels)) {
        total+=entry.visible;
        const int status=entry.hidden ? Hidden : !entry.placed ? Overlap : entry.visible ? Visible : Unlit;
        omitted+=status==Overlap;
        auto *item=index<labels->count() ? labels->item(index) : nullptr;
        QString name;
        if (visibilityOnly) {
            // Threshold changes preserve order, spelling and the active filter.
            // Walk the matching subsequence and only repaint changed rows.
            if (!item || item->data(Qt::UserRole)!=entry.id) continue;
            ++index;
            if (item->data(statusRole).toInt()==status) continue;
            name=item->data(nameRole).toString();
        } else {
            // Uppercase typography is confined to the artwork.
            const auto *feature=artistic ? catalog.find(entry.id) : nullptr;
            name=feature ? editableName(*feature) : entry.text;
            if (!name.contains(query,Qt::CaseInsensitive)) continue;
            if (entry.id==selectedId) restored=index;
            if (!item) item=new QListWidgetItem(labels);
            ++index;
            if (item->data(Qt::UserRole)!=entry.id) item->setData(Qt::UserRole,entry.id);
            if (item->data(nameRole)!=name) item->setData(nameRole,name);
            item->setCheckState(entry.hidden ? Qt::Unchecked : Qt::Checked);
        }
        if (status==Overlap) name+="   ·   "+overlap;
        else if (status==Unlit) name+="   ·   "+unlit;
        if (item->text()!=name) item->setText(name);
        item->setData(statusRole,status);
        item->setForeground(entry.visible ? QColor("#e0e5ed") : QColor("#99a5b5"));
    }
    if (!visibilityOnly) {
        while (labels->count()>index) delete labels->takeItem(labels->count()-1);
        if (!selectedId.isEmpty() && labels->currentRow()!=restored) labels->setCurrentRow(restored);
        nameEditor->setEnabled(restored>=0);
        nameDetails->setEnabled(restored>=0);
    }
    const auto visible=QString::number(total)+ui(" 个可见"," visible");
    summary->setText(visible);
    if (auto *status=labels->parentWidget()->findChild<QLabel *>("labelStatus",Qt::FindDirectChildrenOnly)) {
        const auto hidden=omitted ? ui(" · 避让隐藏 %1 个"," · %1 omitted for overlap").arg(omitted) : QString{};
        status->setText(visible+hidden);
    }
}
} // namespace moon
