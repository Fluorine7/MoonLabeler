// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CanvasTests.h"
#include "Window.h"
#include <QtTest/QtTest>
#include <QtWidgets>

inline void testCaptureTime(const moon::Project &demo) {
    using namespace moon;
    Window window;
    window.resize(1080,590);
    auto *tabs=window.findChild<QTabWidget *>("panels");
    auto *simulation=window.findChild<QToolButton *>("terrainUtcTimeToggle");
    auto *simSecond=window.findChild<QLineEdit *>("terrainUtcSecond");
    auto *toggle=window.findChild<QToolButton *>("utcTimeToggle");
    auto *year=window.findChild<QLineEdit *>("utcYear");
    auto *month=window.findChild<QLineEdit *>("utcMonth");
    auto *day=window.findChild<QLineEdit *>("utcDay");
    auto *hour=window.findChild<QLineEdit *>("utcHour");
    auto *minute=window.findChild<QLineEdit *>("utcMinute");
    auto *second=window.findChild<QLineEdit *>("utcSecond");
    auto *error=window.findChild<QLabel *>("utcError");
    auto *restore=window.findChild<QPushButton *>("utcTimeReset");
    auto *choose=window.findChild<QPushButton *>("utcCalendarButton");
    auto *recognize=window.findChild<QPushButton *>("recognize");
    auto *compute=window.findChild<QPushButton *>("calculateGeometry");
    auto *review=window.findChild<QToolButton *>("craterReview");
    QVERIFY(tabs && simulation && simSecond && toggle && year && month && day && hour && minute && second);
    QVERIFY(error && restore && choose && choose->menu() && recognize && compute && review);
    auto utc=[&] { return QDateTime::fromString(window.document().json["utc"].toString(),Qt::ISODate).toUTC(); };
    auto type=[](QLineEdit *field,const QString &text) {
        QVERIFY(field->isVisible() && field->hasFocus());
        QCOMPARE(field->selectedText(),field->text());
        QTest::keyClicks(field,text);
    };

    // The reference page owns the time until a photograph is opened.
    tabs->setCurrentIndex(2);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(simulation->isVisible() && !simulation->isChecked() && !simSecond->isVisible());
    QTest::mouseClick(simulation,Qt::LeftButton);
    simSecond->setFocus(Qt::TabFocusReason);
    type(simSecond,"56");
    QTest::keyClick(simSecond,Qt::Key_Return);
    QCOMPARE(utc().time(),QTime(15,0,56));
    QCOMPARE(second->text(),QString("56"));
    QVERIFY(!window.isWindowModified());

    QVERIFY(window.open(resource("demo.moonlabel")));
    tabs->setCurrentIndex(0);
    const auto initial=window.document().json;
    const auto original=QDateTime::fromString(demo.json["utc"].toString(),Qt::ISODate).toUTC();
    QCOMPARE(utc(),original);
    QVERIFY(toggle->isVisible() && !toggle->isChecked() && !hour->isVisible());
    QVERIFY(toggle->text().contains(original.time().toString("HH:mm:ss")));
    QTest::mouseClick(toggle,Qt::LeftButton);
    review->setChecked(true);
    auto *area=tabs->currentWidget()->findChild<QScrollArea *>();
    QVERIFY(area);
    auto *bar=area->verticalScrollBar();
    QTRY_VERIFY(bar->maximum()>22);
    for (auto *field:{year,month,day,hour,minute,second}) {
        const auto text=field->text();
        for (bool focused:{false,true}) {
            (focused ? field : field==year ? second : year)->setFocus(Qt::TabFocusReason);
            QCOMPARE(field->hasFocus(),focused);
            bar->setValue(0);
            canvas_tests::wheel(field,-120);
            QVERIFY(bar->value()>0);
            QCOMPARE(field->text(),text);
            bar->setValue(0);
            canvas_tests::wheel(field,0,-22,Qt::ScrollUpdate);
            QCOMPARE(bar->value(),22);
            QCOMPARE(field->text(),text);
        }
    }
    bar->setValue(0);
    QCOMPARE(window.document().json,initial);

    // A partial date and an impossible leap day must preserve registration.
    QTest::mouseClick(year,Qt::LeftButton);
    type(year,"202");
    QTest::keyClick(year,Qt::Key_Return);
    QVERIFY(error->isVisible() && year->hasFocus());
    compute->click();
    QVERIFY(tabs->isEnabled());
    QCOMPARE(window.document().json,initial);
    type(year,"2025");
    type(month,"02");
    type(day,"29");
    QVERIFY(error->isVisible());
    recognize->click();
    QVERIFY(tabs->isEnabled() && day->hasFocus() && window.document().camera);
    QCOMPARE(window.document().json,initial);
    year->setFocus(Qt::TabFocusReason);
    type(year,"2024");
    type(month,"02");
    type(day,"29");
    type(hour,"21");
    type(minute,"32");
    type(second,"56");
    QVERIFY(!error->isVisible());
    QCOMPARE(window.document().json,initial);
    QTest::keyClick(second,Qt::Key_Return);
    QCOMPARE(utc(),QDateTime(QDate(2024,2,29),QTime(21,32,56),QTimeZone::UTC));
    QVERIFY(!window.document().camera && toggle->text().contains("21:32:56"));

    const auto leapDay=window.document().json;
    for (auto *field:{hour,minute,second}) {
        field->setFocus(Qt::TabFocusReason);
        type(field,field==hour ? "24" : "60");
        QTest::keyClick(field,Qt::Key_Return);
        QVERIFY(error->isVisible() && field->hasFocus());
        QCOMPARE(window.document().json,leapDay);
        QTest::keyClick(field,Qt::Key_Escape);
        QVERIFY(!error->isVisible());
    }
    hour->setFocus(Qt::TabFocusReason);
    type(hour,"7");
    QTest::keyClick(hour,Qt::Key_Tab);
    QCOMPARE(hour->text(),QString("07"));
    type(minute,"4");
    QTest::keyClick(minute,Qt::Key_Return);
    QCOMPARE(minute->text(),QString("04"));
    QCOMPARE(utc().time(),QTime(7,4,56));

    // Open the same calendar non-modally so the test can activate a day.
    choose->menu()->popup(choose->mapToGlobal(choose->rect().bottomLeft()));
    auto *calendar=choose->menu()->findChild<QCalendarWidget *>("utcCalendar");
    QVERIFY(calendar);
    QCOMPARE(calendar->selectedDate(),QDate(2024,2,29));
    calendar->activated(QDate(2024,3,1));
    QVERIFY(!choose->menu()->isVisible());
    QCOMPARE(utc().date(),QDate(2024,3,1));
    QCOMPARE(utc().time(),QTime(7,4,56));
    QCOMPARE(day->text(),QString("01"));

    // The offscreen platform has its own clipboard. Never overwrite the
    // user's system clipboard when running the GUI tests interactively.
    if (QGuiApplication::platformName()=="offscreen") {
        auto *clipboard=QApplication::clipboard();
        const auto clear=qScopeGuard([clipboard]{ clipboard->clear(); });
        month->setFocus(Qt::TabFocusReason);
        clipboard->setText("2026-10-11T00:34:56.125+08:00");
        QTest::keySequence(month,QKeySequence::Paste);
        QCOMPARE(utc(),QDateTime(QDate(2026,10,10),QTime(16,34,56,125),QTimeZone::UTC));
        clipboard->setText("21:37");
        QTest::keySequence(month,QKeySequence::Paste);
        QCOMPARE(utc().time(),QTime(21,37,56,125));
        QCOMPARE(second->text(),QString("56"));
        clipboard->setText("2024/02/29");
        QTest::keySequence(month,QKeySequence::Paste);
        QCOMPARE(utc(),QDateTime(QDate(2024,2,29),QTime(21,37,56,125),QTimeZone::UTC));
        clipboard->setText("20250229");
        QTest::keySequence(month,QKeySequence::Paste);
        QVERIFY(error->isVisible() && day->hasFocus());
        QCOMPARE(utc().date(),QDate(2024,2,29));
        QTest::keyClick(day,Qt::Key_Escape);
        clipboard->setText("20261231225533");
        QTest::keySequence(day,QKeySequence::Paste);
        QCOMPARE(utc(),QDateTime(QDate(2026,12,31),QTime(22,55,33),QTimeZone::UTC));
    }
    const auto date=utc().date();
    QTest::mouseClick(restore,Qt::LeftButton);
    QCOMPARE(utc().date(),date);
    QCOMPARE(utc().time(),QTime(15,0));
    QTest::mouseClick(toggle,Qt::LeftButton);
    QVERIFY(!hour->isVisible() && toggle->text().contains("15:00:00"));

    // The user can keep typing after the day even when time was collapsed.
    // No partially typed year/month or intermediate date may commit.
    const auto saved=utc();
    year->setFocus(Qt::TabFocusReason);
    type(year,"2028");
    type(month,"02");
    type(day,"29");
    QVERIFY(day->hasFocus() && !toggle->isChecked());
    QTest::keyClicks(day,"1");
    QVERIFY(toggle->isChecked() && hour->hasFocus());
    QCOMPARE(hour->text(),QString("1"));
    QTest::keyClicks(hour,"3");
    type(minute,"09");
    type(second,"57");
    QCOMPARE(utc(),saved);
    QTest::keyClick(second,Qt::Key_Return);
    QCOMPARE(utc(),QDateTime(QDate(2028,2,29),QTime(13,9,57),QTimeZone::UTC));
}
