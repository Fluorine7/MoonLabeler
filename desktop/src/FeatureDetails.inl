// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside namespace moon in Window.cpp.

QString featureTypeLabel(const QString &kind) {
    // USGS records may include a comma-separated plural. Keep the original
    // designation for unrecognised types from newer catalogues.
    static const QHash<QString,QString> labels{
        {"Albedo Feature","反照率特征"}, {"Astronaut-named features","宇航员命名地形"},
        {"Catena","坑链"}, {"Crater","环形山"}, {"Dorsum","月脊"}, {"Lacus","月湖"},
        {"Landing Site","着陆点"}, {"Mare","月海"}, {"Mons","山与山脉"}, {"Oceanus","月洋"},
        {"Palus","月沼"}, {"Planitia","平原"}, {"Promontorium","月岬"}, {"Rima","月溪"},
        {"Rupes","月崖"}, {"Satellite Feature","附属地形"}, {"Sinus","月湾"},
        {"Statio","着陆基地"}, {"Vallis","月谷"}
    };
    const auto key = labels.value(kind.section(',',0,0).trimmed());
    return key.isEmpty() ? kind : ui(key);
}

void Window::details(const QString &id) {
    const auto *feature = catalog.find(id);
    if (!feature) return;
    if (canvas->tool() == Canvas::Tool::Info) {
        canvas->setTool(Canvas::Tool::Pan);
        inform({});
        sync();
    }
    if (featureDialog) featureDialog->close();
    auto *dialog = new QDialog(this);
    featureDialog = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("featureDetails");
    dialog->setWindowTitle(ui("地形介绍"));
    dialog->setMinimumWidth(420);
    dialog->setStyleSheet(R"(
        QDialog#featureDetails { background:#1d242d; }
        QLabel#featureDetailsName { color:#f2ca8e; font-size:20px; font-weight:600; }
        QLabel#featureField, QLabel#noteLabel { color:#aebaca; }
        QLabel#noteLabel { font-size:12px; }
        QLabel#subheading { font-weight:600; }
    )");
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20,16,20,16);
    layout->setSpacing(10);
    auto label = [](const QString &value, const QString &role = {}) {
        auto *field = new QLabel;
        field->setObjectName(role);
        field->setTextFormat(Qt::PlainText);
        field->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        field->setWordWrap(true);
        field->setText(value);
        return field;
    };
    // A manually edited photo label must not change the catalogue identity.
    const auto localName = [this](const Feature &f) {
        return f.display(language == "en" ? "英文" : language == "zh_TW" ? "繁体中文" : "中文");
    };
    const auto caption = localName(*feature);
    layout->addWidget(label(caption,"featureDetailsName"));
    if (caption != feature->name) layout->addWidget(label(feature->name,"noteLabel"));
    layout->addSpacing(4);

    auto *facts = new QFormLayout;
    facts->setRowWrapPolicy(QFormLayout::WrapLongRows);
    facts->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    facts->setLabelAlignment(Qt::AlignLeading | Qt::AlignTop);
    facts->setHorizontalSpacing(18);
    facts->setVerticalSpacing(7);
    auto fact = [&](const QString &key, const QString &value) {
        facts->addRow(label(ui(key),"featureField"),label(value));
    };
    layout->addLayout(facts);
    fact("地形类别",featureTypeLabel(feature->kind));
    const auto &name = feature->name;
    if (feature->kind == "Satellite Feature" && name.size() > 2 && name.at(name.size()-2) == ' '
        && name.back() >= 'A' && name.back() <= 'Z') {
        const auto base = name.chopped(2);
        for (const auto &parent : std::as_const(catalog.features)) {
            if (parent.kind != "Crater, craters" || parent.name != base) continue;
            const auto title = localName(parent);
            fact("所属主坑",title == parent.name ? title : title + " · " + parent.name);
            break;
        }
    }
    if (feature->diameter > 0) fact("目录直径",QString::number(feature->diameter,'f',2) + " km");
    fact("中心坐标",QString("%1° %2   %3° %4")
            .arg(std::abs(feature->lat),0,'f',2).arg(feature->lat < 0 ? "S" : "N")
            .arg(std::abs(feature->lon),0,'f',2).arg(feature->lon < 0 ? "W" : "E"));

    const auto record = catalog.details.value(id).toObject();
    QUrl source;
    if (feature->landing()) {
        const auto date = record.value("landing_date_utc").toString();
        if (!date.isEmpty()) fact("着陆日期（UTC）",date);
        source = QUrl("https://nssdc.gsfc.nasa.gov/planetary/lunar/lunar_artifact_impacts.html");
    } else {
        const auto year = record.value("approval_year").toInt();
        if (year > 0) fact("IAU 批准年份",QString::number(year));
        const auto origin = record.value("origin").toString();
        if (!origin.isEmpty()) {
            layout->addSpacing(4);
            layout->addWidget(label(ui("命名由来"),"subheading"));
            layout->addWidget(label(origin,"featureDetailsOrigin"));
            layout->addWidget(label(ui("IAU / USGS 地名录原文"),"noteLabel"));
        }
        // Catalogue updates supply names and facts, never a navigable URL.
        static const QRegularExpression numericId(QRegularExpression::anchoredPattern("[0-9]+"));
        if (numericId.match(id).hasMatch()) source = QUrl("https://planetarynames.wr.usgs.gov/Feature/" + id);
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto *close = buttons->button(QDialogButtonBox::Close);
    close->setText(ui("关闭"));
    close->setDefault(true);
    connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::reject);
    if (!source.isEmpty()) {
        auto *visit = buttons->addButton(ui(feature->landing() ? "查看 NASA 来源" : "查看 USGS 条目"),
                                         QDialogButtonBox::ActionRole);
        visit->setObjectName("featureDetailsSource");
        visit->setAutoDefault(false);
        visit->setToolTip(source.toDisplayString());
        connect(visit,&QPushButton::clicked,dialog,[this,source] {
            if (!QDesktopServices::openUrl(source))
                inform(ui("无法打开链接","Could not open link") + "  " + source.toDisplayString());
        });
    }
    layout->addSpacing(4);
    layout->addWidget(buttons);
    dialog->resize(470,layout->totalHeightForWidth(470));
    dialog->show();
}
