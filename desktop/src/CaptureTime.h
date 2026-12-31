// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Window.h"
#include <QtWidgets>
#include <algorithm>
#include <array>
#include <utility>

namespace moon {

// Keep a single UTC value for projects, the calendar and both settings pages.
// The six visible parts are a draft. Editing a year or moving between parts
// must not normalize a leap day or invalidate a calibration midway through entry.
class CaptureTime final : public QWidget {
    enum Part { Year, Month, Day, Hour, Minute, Second, Count };
    std::array<QLineEdit *,Count> parts{};
    QToolButton *toggle = nullptr;
    QLabel *error = nullptr;
    int milliseconds = 0;
    int invalidPart = Year;
    bool advancing = false;
    bool mouseFocus = false;

    static QString digits(int n, int part) {
        return QString::number(n).rightJustified(part==Year ? 4 : 2,'0');
    }

    bool inRange(int part) const {
        const auto value=parts[part]->text();
        if (value.isEmpty()) return false;
        const int n=value.toInt();
        if (part==Year) return n>=utc->minimumDate().year() && n<=utc->maximumDate().year();
        if (part==Month) return n>=1 && n<=12;
        if (part==Day) return n>=1 && n<=31;
        return n<=(part==Hour ? 23 : 59);
    }

    void pad(int part) {
        if (inRange(part) && parts[part]->text().size()<parts[part]->maxLength())
            parts[part]->setText(digits(parts[part]->text().toInt(),part));
    }

    void select(int part) {
        if (part>=Hour) toggle->setChecked(true);
        parts[part]->setFocus(Qt::TabFocusReason);
        parts[part]->selectAll();
    }

    void report(const QString &message) {
        error->setText(message);
        error->setVisible(!message.isEmpty());
    }

    void summary(QTime time) {
        toggle->setText(ui("具体时间","Time")+" · UTC "+time.toString("HH:mm:ss"));
    }

    QDateTime draft(bool complete) {
        for (int i=0; i<Count; ++i) {
            if (parts[i]->text().size()!=parts[i]->maxLength()) {
                invalidPart=i;
                report(complete ? ui("请完整填写日期和 UTC 时间。","Enter the full date and UTC time.") : QString{});
                return {};
            }
        }
        auto value=[this](int i){ return parts[i]->text().toInt(); };
        const QDate day(value(Year),value(Month),value(Day));
        if (!day.isValid() || day<utc->minimumDate() || day>utc->maximumDate()) {
            invalidPart=!inRange(Year) ? Year : !inRange(Month) ? Month : Day;
            report(ui("日期无效，请检查年月日。","Check the year, month and day."));
            return {};
        }
        const QTime time(value(Hour),value(Minute),value(Second),milliseconds);
        if (!time.isValid()) {
            invalidPart=!inRange(Hour) ? Hour : !inRange(Minute) ? Minute : Second;
            report(ui("UTC 时间无效，请检查时分秒。","Check the UTC hour, minute and second."));
            return {};
        }
        report({});
        summary(time);
        return {day,time,QTimeZone::UTC};
    }

    void setDate(QDate date) {
        parts[Year]->setText(digits(date.year(),Year));
        parts[Month]->setText(digits(date.month(),Month));
        parts[Day]->setText(digits(date.day(),Day));
    }

    void setTime(QTime time) {
        parts[Hour]->setText(digits(time.hour(),Hour));
        parts[Minute]->setText(digits(time.minute(),Minute));
        parts[Second]->setText(digits(time.second(),Second));
        milliseconds=time.msec();
        summary(time);
    }

    void advance(int part) {
        if (part==Second || (part==Day && !toggle->isChecked())) return;
        select(part+1);
        advancing=true;
    }

    // Paste an entire timestamp from any part, without passing a long string
    // through the two/four-character QLineEdit limit. Unzoned values are UTC.
    void paste(int part) {
        const auto text=QApplication::clipboard()->text().trimmed().normalized(QString::NormalizationForm_KC);
        if (text.isEmpty()) return;
        static const QRegularExpression numeric("^[0-9]+$");
        if (text.size()<=parts[part]->maxLength() && numeric.match(text).hasMatch()) {
            parts[part]->setText(digits(text.toInt(),part));
            if (part==Second) milliseconds=0;
            draft(false);
            if (inRange(part)) advance(part);
            return;
        }
        static const QRegularExpression pattern(
            R"(^(?:([0-9]{4})[-/.年 ]([0-9]{1,2})[-/.月 ]([0-9]{1,2})日?|([0-9]{4})([0-9]{2})([0-9]{2}))?)"
            R"((?:\s*[Tt]?([0-9]{1,2}):?([0-9]{2})(?::?([0-9]{2})(?:\.([0-9]{1,3}))?)?)?)"
            R"((?:\s*(?:Z|UTC|([+-])([0-9]{2}):?([0-9]{2})))?$)",QRegularExpression::CaseInsensitiveOption);
        const auto match=pattern.match(text);
        auto has=[&](int n){return match.capturedStart(n)>=0;};
        auto number=[&](int n){return match.capturedView(n).toInt();};
        if (!match.hasMatch() || (!has(1) && !has(4) && !has(7)) ||
            (has(11) && (!has(7) || number(13)>59 || number(12)*60+number(13)>14*60))) {
            report(ui("请粘贴年月日、UTC 时间或完整时间戳。","Paste a date, UTC time or full timestamp."));
            return;
        }
        if (has(1) || has(4)) {
            const int first=has(1) ? 1 : 4;
            for (int i=Year;i<=Day;++i) parts[i]->setText(digits(number(first+i),i));
        }
        if (has(7)) {
            parts[Hour]->setText(digits(number(7),Hour));
            parts[Minute]->setText(digits(number(8),Minute));
            if (has(9)) {
                parts[Second]->setText(digits(number(9),Second));
                milliseconds=match.captured(10).leftJustified(3,'0').toInt();
            }
        }
        auto stamp=draft(true);
        if (!stamp.isValid()) { select(invalidPart); return; }
        if (has(11)) {
            const int minutes=number(12)*60+number(13);
            stamp=stamp.addSecs((match.captured(11)=="+" ? -60 : 60)*minutes);
            if (stamp.date()<utc->minimumDate() || stamp.date()>utc->maximumDate()) {
                reset();
                report(ui("超出可用日期范围。","Date outside the supported range."));
                return;
            }
        }
        utc->setDateTime(stamp);
        reset();
        parts[part]->selectAll();
    }

    void menu(int part,QPoint global) {
        // The standard QLineEdit paste action truncates a timestamp before
        // validation. Offer the same whole-value paste as Ctrl/Cmd+V.
        auto *line=parts[part];
        QMenu menu(this);
        menu.addAction(ui("撤销","Undo"),line,&QLineEdit::undo)->setEnabled(line->isUndoAvailable());
        menu.addAction(ui("重做","Redo"),line,&QLineEdit::redo)->setEnabled(line->isRedoAvailable());
        menu.addSeparator();
        menu.addAction(ui("剪切","Cut"),line,&QLineEdit::cut)->setEnabled(line->hasSelectedText());
        menu.addAction(ui("复制","Copy"),line,&QLineEdit::copy)->setEnabled(line->hasSelectedText());
        menu.addAction(ui("粘贴","Paste"),this,[this,part] { paste(part); })
            ->setEnabled(!QApplication::clipboard()->text().isEmpty());
        menu.addSeparator();
        menu.addAction(ui("全选","Select all"),line,&QLineEdit::selectAll);
        menu.exec(global);
    }

    bool eventFilter(QObject *object,QEvent *event) override {
        auto found=std::find(parts.begin(),parts.end(),object);
        if (found==parts.end()) return false;
        auto *field=*found;
        const int part=int(found-parts.begin());
        switch (event->type()) {
        case QEvent::FocusIn:
            field->selectAll();
            advancing=false;
            mouseFocus=static_cast<QFocusEvent *>(event)->reason()==Qt::MouseFocusReason;
            break;
        case QEvent::MouseButtonPress:
            advancing=false;
            if (std::exchange(mouseFocus,false) && static_cast<QMouseEvent *>(event)->button()==Qt::LeftButton)
                return true; // Keep the initial selection. A second click moves the caret.
            break;
        case QEvent::ContextMenu:
            menu(part,static_cast<QContextMenuEvent *>(event)->globalPos());
            return true;
        case QEvent::FocusOut:
            pad(part);
            draft(!error->isHidden());
            break;
        case QEvent::Wheel: {
            // Route through the same protected settings control as the disclosure.
            QApplication::sendEvent(toggle,event);
            return true;
        }
        case QEvent::ShortcutOverride:
            // A pending edit takes precedence over the panel's Esc shortcut
            // for cancelling a reference point pick.
            if (static_cast<QKeyEvent *>(event)->key()==Qt::Key_Escape &&
                (!error->isHidden() || draft(false)!=utc->dateTime())) {
                event->accept();
                return true;
            }
            break;
        case QEvent::KeyPress: {
            auto *key=static_cast<QKeyEvent *>(event);
            mouseFocus=false;
            if (key->matches(QKeySequence::Paste)) { paste(part); return true; }
            const bool fresh=std::exchange(advancing,false);
            if (key->key()==Qt::Key_Escape) { reset(); field->selectAll(); return true; }
            if (key->key()==Qt::Key_Return || key->key()==Qt::Key_Enter) {
                if (finish()) field->selectAll();
                else select(invalidPart);
                return true;
            }
            if (key->modifiers() & (Qt::ControlModifier|Qt::MetaModifier|Qt::AltModifier)) break;
            if (key->key()==Qt::Key_Up || key->key()==Qt::Key_Down) {
                const int value=field->text().toInt()+(key->key()==Qt::Key_Up ? 1 : -1);
                if (value>=0 && value<=(part==Year ? 9999 : 99)) {
                    const auto old=field->text();
                    field->setText(digits(value,part));
                    if (!inRange(part)) field->setText(old);
                    else if (part==Second) milliseconds=0;
                    draft(false);
                    field->selectAll();
                }
                return true;
            }
            if (part>Year && ((key->key()==Qt::Key_Backspace && field->text().isEmpty()) ||
                (key->key()==Qt::Key_Left && field->cursorPosition()==0))) {
                select(part-1);
                return true;
            }
            if (key->text().size()!=1) break;
            const auto ch=key->text().front();
            if (QStringLiteral("-/.: Tt").contains(ch)) {
                if (!fresh && part<Second) { pad(part); select(part+1); }
                return true;
            }
            if (ch.isDigit() && part==Day && !toggle->isChecked() && !field->hasSelectedText() &&
                field->cursorPosition()==2 && inRange(Day)) {
                select(Hour);
                parts[Hour]->insert(key->text());
                return true;
            }
            break;
        }
        default: break;
        }
        return false;
    }

public:
    QDateTimeEdit *utc;
    CaptureTime(const QString &prefix,const QString &caption,const QString &language) {
        utc=new QDateTimeEdit(this);
        utc->setObjectName(prefix);
        utc->setTimeZone(QTimeZone::UTC);
        utc->setDisplayFormat("yyyy-MM-dd HH:mm:ss");
        utc->setKeyboardTracking(false);
        utc->hide();
        auto *box=new QVBoxLayout(this);
        box->setContentsMargins(0,0,0,0);
        box->setSpacing(5);
        auto *dateRow=new QHBoxLayout;
        dateRow->setSpacing(4);
        box->addLayout(dateRow);
        dateRow->addWidget(new QLabel(caption));
        error=note({});
        error->setObjectName(prefix+"Error");
        error->setStyleSheet("color:#ffb08e");
        box->addWidget(error);
        auto *details=section(box,{},false,&toggle);
        toggle->setObjectName(prefix+"TimeToggle");
        auto *timeRow=new QHBoxLayout;
        timeRow->setSpacing(4);
        details->addLayout(timeRow);
        timeRow->addWidget(new QLabel("UTC"));
        const QStringList names{"Year","Month","Day","Hour","Minute","Second"};
        const QStringList suffixes{ui("年","Y"),ui("月","M"),ui("日","D"),ui("时","h"),ui("分","m"),ui("秒","s")};
        const auto hint=ui("可连续输入年月日和时分秒，或粘贴 2026-08-31 21:37:42。未注明时区时按 UTC 处理。只改时分会保留秒数。北京时间可粘贴带 +08:00 的完整时间。",
                           "Type YYYYMMDDhhmmss or paste 2026-08-31 21:37:42. Unzoned times are UTC. Editing hours and minutes keeps the seconds. Include an offset such as +08:00 for local time.");
        toggle->setToolTip(hint);
        for (int i=0;i<Count;++i) {
            auto *line=parts[i]=new QLineEdit;
            line->setObjectName(prefix+names[i]);
            line->setAccessibleName(caption+" "+ui(suffixes[i],names[i])+(i>=Hour ? " UTC" : ""));
            line->setToolTip(hint);
            line->setAlignment(Qt::AlignCenter);
            line->setMaxLength(i==Year ? 4 : 2);
            line->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]*"),line));
            line->setMinimumWidth(i==Year ? 55 : 39);
            line->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
            line->installEventFilter(this);
            connect(line,&QLineEdit::textEdited,this,[this,i] {
                if (i==Second) milliseconds=0;
                draft(false);
                if (parts[i]->text().size()==parts[i]->maxLength() && inRange(i)) advance(i);
            });
            auto *row=i<Hour ? dateRow : timeRow;
            row->addWidget(line,i==Year ? 2 : 1);
            row->addWidget(new QLabel(suffixes[i]));
            if (i>Year) setTabOrder(parts[i-1],line);
        }
        auto *choose=new QPushButton;
        choose->setObjectName(prefix+"CalendarButton");
        choose->setIcon(QIcon::fromTheme("x-office-calendar",QIcon(":/ui/down.xpm")));
        choose->setAccessibleName(ui("选择日期","Choose date"));
        choose->setToolTip(choose->accessibleName());
        choose->setFixedWidth(30);
        choose->setStyleSheet("QPushButton { padding:5px; } QPushButton::menu-indicator { image:none; width:0; }");
        auto *popup=new QMenu(choose);
        auto *calendar=new QCalendarWidget;
        calendar->setObjectName(prefix+"Calendar");
        calendar->setLocale(QLocale(language));
        calendar->setDateRange(utc->minimumDate(),utc->maximumDate());
        calendar->setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
        QTextCharFormat weekend;
        weekend.setForeground(QColor("#f7af96"));
        calendar->setWeekdayTextFormat(Qt::Saturday,weekend);
        calendar->setWeekdayTextFormat(Qt::Sunday,weekend);
        const QPixmap arrow(":/ui/down.xpm");
        for (const auto &name:{"qt_calendar_prevmonth","qt_calendar_nextmonth"}) {
            if (auto *button=calendar->findChild<QToolButton *>(name)) {
                const bool previous=button->objectName()=="qt_calendar_prevmonth";
                button->setIcon(QIcon(arrow.transformed(QTransform().rotate(previous ? 90 : -90))));
            }
        }
        calendar->setStyleSheet(R"(
            QCalendarWidget #qt_calendar_navigationbar { background:#232d39; }
            QCalendarWidget QToolButton { background:transparent; padding:5px; border:none; color:#edf0f4; }
            QCalendarWidget QToolButton:enabled:hover { background:#374252; }
            QCalendarWidget QToolButton#qt_calendar_monthbutton { padding-right:20px; }
            QCalendarWidget QToolButton::menu-indicator {
                image:url(:/ui/down.xpm); subcontrol-origin:padding; subcontrol-position:right center;
                right:5px; width:10px; height:7px;
            }
            QCalendarWidget QAbstractItemView { background:#151b22; alternate-background-color:#232d39;
                color:#edf0f4; selection-background-color:#e9bc73; selection-color:#211e19; }
            QCalendarWidget QAbstractItemView:disabled { color:#8393a7; }
        )");
        auto *action=new QWidgetAction(popup);
        action->setDefaultWidget(calendar);
        popup->addAction(action);
        choose->setMenu(popup);
        dateRow->addWidget(choose);
        connect(popup,&QMenu::aboutToShow,this,[this,calendar] {
            const auto value=draft(false);
            calendar->setSelectedDate(value.isValid() ? value.date() : utc->date());
            calendar->showSelectedDate();
        });
        auto picked=[this,popup](QDate date) { popup->hide(); setDate(date); finish(); };
        connect(calendar,&QCalendarWidget::clicked,this,picked);
        connect(calendar,&QCalendarWidget::activated,this,picked);
        auto *restore=new QPushButton(ui("恢复默认 15:00:00 UTC","Reset to 15:00:00 UTC"));
        restore->setObjectName(prefix+"TimeReset");
        details->addWidget(restore);
        connect(restore,&QPushButton::clicked,this,[this] { setTime(QTime(15,0)); finish(); });
        connect(toggle,&QToolButton::toggled,this,[this](bool shown) { if (!shown) finish(); });
        connect(utc,&QDateTimeEdit::dateTimeChanged,this,[this] { reset(); });
        connect(qApp,&QApplication::focusChanged,this,[this](QWidget *from,QWidget *to) {
            if (from && to && isAncestorOf(from) && !isAncestorOf(to) && to->window()==window() &&
                isVisible() && isEnabled())
                finish();
        });
        reset();
    }

    void reset() {
        advancing=false;
        setDate(utc->date());
        setTime(utc->time());
        report({});
    }

    bool finish() {
        for (int i=0;i<Count;++i) pad(i);
        const auto stamp=draft(true);
        if (!stamp.isValid()) return false;
        if (stamp!=utc->dateTime()) utc->setDateTime(stamp);
        return true;
    }

    void focusError() { select(invalidPart); }

    QString iso() const {
        return utc->dateTime().toUTC().toString(utc->time().msec() ? Qt::ISODateWithMs : Qt::ISODate);
    }
};
} // namespace moon
