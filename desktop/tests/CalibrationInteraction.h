// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "LanguageActions.h"
#include "Window.h"
#include <QtTest/QtTest>
#include <QtWidgets>

inline void testCalibrationInteraction(const moon::Project &demo) {
    using namespace moon;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(demo.anchors().size()>=2);
    Project sample=demo;
    sample.json["anchors"]=QJsonArray{demo.anchors().at(0),demo.anchors().at(1)};
    sample.json["automatic_recognition"]=QJsonObject{
        {"method","Legacy fit"},{"rms_px",3.25},{"image_inliers",53},
        {"matched_names",QJsonArray{"Copernicus","Tycho"}}
    };
    sample.save(temp.filePath("legacy.moonlabel"));
    Window window;
    QVERIFY(window.open(sample.filePath));
    window.resize(1100,600);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *tabs=window.findChild<QTabWidget *>("panels");
    auto *canvas=window.findChild<Canvas *>("canvas");
    auto *report=window.findChild<QLabel *>("registrationStatus");
    auto *search=window.findChild<QLineEdit *>("featureSearch");
    auto *hits=window.findChild<QListWidget *>("featureResults");
    auto *manual=window.findChild<QToolButton *>("manualCalibration");
    auto *mirror=window.findChild<QComboBox *>("mirror");
    auto *solve=window.findChild<QPushButton *>("calibrate");
    auto *count=window.findChild<QLabel *>("pointCount");
    QVERIFY(tabs && canvas && report && search && hits && manual && mirror && solve && count);
    QVERIFY(report->text().contains("3.25 px") && report->text().contains("53"));
    QCOMPARE(report->toolTip(),QString("Legacy fit"));
    const auto json=window.document().json;
    // The Find shortcut must remain active outside the calibration tab.
    tabs->setCurrentIndex(2);
    canvas->setFocus();
    QTest::keySequence(canvas,QKeySequence::Find);
    QCOMPARE(tabs->currentIndex(),0);
    QVERIFY(manual->isChecked() && search->hasFocus());
    QTest::keyClicks(search,"Vaisala");
    QVERIFY(hits->count());
    QVERIFY(!solve->isEnabled());
    mirror->setCurrentIndex(1);
    QVERIFY(solve->isEnabled());
    QVERIFY(count->text().contains(ui("两点","Two points")));
    mirror->setCurrentIndex(2);
    QCOMPARE(window.document().json,json);

    auto *mask=window.findChild<QToolButton *>("maskSection");
    auto *assist=window.findChild<QToolButton *>("craterReview");
    auto *options=window.findChild<QToolButton *>("detectionSettings");
    auto *scroll=tabs->currentWidget()->findChild<QScrollArea *>();
    QVERIFY(mask && assist && options && scroll);
    mask->setChecked(true);
    assist->setChecked(true);
    options->setChecked(true);
    QTRY_VERIFY(scroll->verticalScrollBar()->maximum()>0);
    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    QVERIFY(!window.isWindowModified());
    QVERIFY(window.open(demo.imagePath));
    QApplication::processEvents();
    QVERIFY(!mask->isChecked() && !manual->isChecked() && !assist->isChecked() && !options->isChecked());
    QVERIFY(search->text().isEmpty() && !hits->count());
    QCOMPARE(mirror->currentData().toInt(),-1);
    QCOMPARE(scroll->verticalScrollBar()->value(),0);
    QVERIFY(!window.isWindowModified());

    auto *use=window.findChild<QCheckBox *>("useLocation");
    auto *lat=window.findChild<QDoubleSpinBox *>("latitude");
    auto *lon=window.findChild<QDoubleSpinBox *>("longitude");
    QVERIFY(use && lat && lon && !use->isChecked() && !lat->isVisible());
    use->click();
    QVERIFY(lat->isVisible() && lon->isVisible());
    lat->setValue(31.23456);
    lon->setValue(-119.34567);
    const auto site=window.document().json.value("observer");
    QCOMPARE(site.toObject().value("latitude").toDouble(),31.23456);
    QCOMPARE(site.toObject().value("longitude").toDouble(),-119.34567);
    use->click();
    QVERIFY(!lat->isVisible() && !lon->isVisible());
    QVERIFY(window.document().json.value("observer").toObject().value("latitude").isNull());
    use->click();
    QCOMPARE(window.document().json.value("observer"),site);

    auto *enable=window.findChild<QCheckBox *>("maskEnabled");
    auto *brush=window.findChild<QPushButton *>("maskBrush");
    auto *done=window.findChild<QPushButton *>("finishMask");
    auto *status=window.findChild<QLabel *>("maskStatus");
    QVERIFY(enable && brush && done && status);
    mask->setChecked(true);
    enable->setChecked(false);
    brush->click();
    QVERIFY(brush->isChecked() && enable->isChecked() && done->isEnabled());
    QCOMPARE(canvas->tool(),Canvas::Tool::Paint);
    QVERIFY(canvas->view().mask && !status->text().isEmpty());
    done->click();
    QVERIFY(!brush->isChecked() && !done->isEnabled());
    QCOMPARE(canvas->tool(),Canvas::Tool::Pan);
    auto *low=window.findChild<QSpinBox *>("min_radius");
    auto *high=window.findChild<QSpinBox *>("max_radius");
    auto *summary=window.findChild<QLabel *>("radiusSummary");
    auto *find=window.findChild<QPushButton *>("detectCraters");
    auto *area=window.findChild<QPushButton *>("selectCraterArea");
    QVERIFY(low && high && summary && find && area);
    assist->setChecked(true);
    low->setValue(high->value());
    QVERIFY(!find->isEnabled() && !area->isEnabled());
    high->setValue(271);
    QVERIFY(find->isEnabled() && area->isEnabled() && summary->text().contains("271"));

    // A search is an editable draft until a name is explicitly chosen.
    // Replacing the suggestion rows must preserve both native undo and the
    // cursor. Moving to another candidate must discard even a zero-hit query.
    QImage photo(520,360,QImage::Format_RGB32);
    photo.fill(QColor(72,72,72));
    QPainter p(&photo);
    p.setPen(QPen(QColor(215,215,215),3));
    for (int x:{130,390}) p.drawEllipse(QPoint(x,180),35,35);
    p.end();
    const auto path=temp.filePath("review.png");
    QVERIFY(photo.save(path));
    Window review;
    QVERIFY(review.open(path));
    review.show();
    QVERIFY(QTest::qWaitForWindowExposed(&review));
    auto *page=review.centralWidget();
    auto *reviewTabs=page->findChild<QTabWidget *>("panels");
    auto *toggle=page->findChild<QToolButton *>("craterReview");
    auto *detect=page->findChild<QPushButton *>("detectCraters");
    auto *names=page->findChild<QComboBox *>("candidateSearch");
    auto *confirm=page->findChild<QPushButton *>("confirmCandidate");
    auto *list=page->findChild<QListWidget *>("candidates");
    QVERIFY(reviewTabs && toggle && detect && names && confirm && list);
    toggle->setChecked(true);
    detect->click();
    QTRY_VERIFY_WITH_TIMEOUT(reviewTabs->isEnabled(),10000);
    QCOMPARE(list->count(),2);
    auto *edit=names->lineEdit();
    edit->setFocus();
    QTest::keyClicks(edit,"Coper");
    QVERIFY(names->count()>0 && !confirm->isEnabled());
    QCOMPARE(names->currentIndex(),-1);
    QVERIFY(edit->isUndoAvailable());
    edit->undo();
    QVERIFY(edit->text().isEmpty() && !confirm->isEnabled());
    edit->redo();
    QCOMPARE(edit->text(),QString("Coper"));
    edit->setCursorPosition(2);
    QTest::keyClicks(edit,"z");
    QCOMPARE(edit->text(),QString("Cozper"));
    QCOMPARE(edit->cursorPosition(),3);
    QCOMPARE(names->count(),0);
    list->setCurrentRow(1);
    QVERIFY(edit->text().isEmpty() && !confirm->isEnabled());

    // A language switch retains the actual detection parameters, regardless
    // of whether a later edit made the candidates stale.
    const auto previous=QSettings().value("locale");
    const auto originalLanguage=language_actions::checked(review);
    QVERIFY(!originalLanguage.isEmpty());
    const auto languages=language_actions::codes();
    auto currentLanguage=languages.indexOf(originalLanguage);
    const auto restore=qScopeGuard([&] {
        if (previous.isValid()) QSettings().setValue("locale",previous);
        else QSettings().remove("locale");
        setLanguage(originalLanguage);
    });
    for (bool stale:{false,true}) {
        auto *sensitivity=page->findChild<QSpinBox *>("sensitivity");
        QVERIFY(sensitivity);
        if (stale) sensitivity->setValue(sensitivity->value()+1);
        currentLanguage=(currentLanguage+1)%languages.size();
        QVERIFY(language_actions::select(review,languages.at(currentLanguage)));
        page=review.centralWidget();
        auto *status=page->findChild<QLabel *>("craterStatus");
        auto *kept=page->findChild<QListWidget *>("candidates");
        QVERIFY(status && kept);
        QCOMPARE(kept->count(),2);
        QCOMPARE(kept->currentRow(),1);
        QCOMPARE(status->text()==ui("设置或蒙版已修改，请重新检测。","Settings or mask changed. Run detection again."),stale);
        QCOMPARE(page->findChildren<QShortcut *>("findControlPoint").size(),1);
    }
}
