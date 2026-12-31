// SPDX-License-Identifier: GPL-3.0-or-later
#include "Canvas.h"
#include "Scene.h"
#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDragEnterEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPaintEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <utility>

namespace moon {
namespace {

class WheelGuard final : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject *target, QEvent *event) override {
        if (event->type() != QEvent::Wheel) return false;
        auto control = qobject_cast<QWidget *>(target);
        if (!(qobject_cast<QLineEdit *>(control) || qobject_cast<QAbstractSpinBox *>(control) ||
              qobject_cast<QComboBox *>(control) ||
              qobject_cast<QAbstractButton *>(control) ||
              (qobject_cast<QAbstractSlider *>(control) && !qobject_cast<QScrollBar *>(control))))
            return false;

        // The combo popup's viewport and all scroll bars keep their native scrolling.
        auto wheel = static_cast<QWheelEvent *>(event);
        for (auto parent = control->parentWidget(); parent; parent = parent->parentWidget()) {
            auto area = qobject_cast<QAbstractScrollArea *>(parent);
            if (!area) continue;
            if (wheel->angleDelta().isNull() && !wheel->pixelDelta().isNull()) {
                auto x = area->horizontalScrollBar(), y = area->verticalScrollBar();
                x->setValue(x->value() - wheel->pixelDelta().x());
                y->setValue(y->value() - wheel->pixelDelta().y());
            } else {
                auto viewport = area->viewport();
                QWheelEvent forwarded(viewport->mapFromGlobal(wheel->globalPosition()),
                                      wheel->globalPosition(), wheel->pixelDelta(), wheel->angleDelta(),
                                      wheel->buttons(), wheel->modifiers(), wheel->phase(),
                                      wheel->inverted(), wheel->source(), wheel->pointingDevice());
                QApplication::sendEvent(viewport, &forwarded);
            }
            break;
        }
        event->accept();
        return true;
    }
};

const QColor gold("#e9bc73");
#ifdef Q_OS_MACOS
const QString dragModifier = QStringLiteral("Cmd");
#else
const QString dragModifier = QStringLiteral("Ctrl");
#endif

void drawStroke(QPainter &p, const QPolygonF &path, double radius, QColor color, QRectF exposed = {}) {
    if (path.isEmpty()) return;
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    if (radius == 0) {
        p.drawPolygon(path);
    } else if (path.size() == 1) {
        p.drawEllipse(path.front(), radius, radius);
    } else {
        p.setPen(QPen(color, 2*radius, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        // Replay committed paths intact. Shortening a path can change Qt's
        // antialiasing by one level along the viewport boundary at high zoom.
        if (exposed.isEmpty()) {
            p.drawPolyline(path);
            return;
        }
        // A segment is safely out only if both endpoints are beyond the same
        // edge. Keep one continuous polyline so overlaps retain their alpha.
        const auto box = exposed.adjusted(-radius,-radius,radius,radius);
        auto outside = [&](QPointF a, QPointF b) {
            return (a.x()<box.left() && b.x()<box.left()) || (a.x()>box.right() && b.x()>box.right()) ||
                   (a.y()<box.top() && b.y()<box.top()) || (a.y()>box.bottom() && b.y()>box.bottom());
        };
        int first = 0, last = int(path.size())-1;
        while (first<last && outside(path[first],path[first+1])) ++first;
        if (first==last) return;
        while (last>first+1 && outside(path[last-1],path[last])) --last;
        p.drawPolyline(path.constData()+first,last-first+1);
    }
}

void cross(QPainter &p, QPointF pos, double r) {
    p.drawLine(pos - QPointF(r,0), pos + QPointF(r,0));
    p.drawLine(pos - QPointF(0,r), pos + QPointF(0,r));
}

void marker(QPainter &p, QPointF pos, QColor color, int number = 0) {
    p.setPen(QPen(QColor(0,0,0,180), 3));
    cross(p, pos, 6);
    p.setPen(QPen(color, 1.5));
    cross(p, pos, 6);
    if (!number) return;
    QFont font = p.font();
    font.setPixelSize(11);
    font.setWeight(QFont::DemiBold);
    p.setFont(font);
    const QString text = QString::number(number);
    QRectF box(pos+QPointF(8,-22), QSizeF(p.fontMetrics().horizontalAdvance(text)+9, 17));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15,19,25,205));
    p.drawRoundedRect(box, 4, 4);
    p.setPen(color);
    p.drawText(box, Qt::AlignCenter, text);
}

} // namespace

void protectSettingsFromWheel() {
    if (!qApp || qApp->property("moonWheelGuard").toBool()) return;
    qApp->installEventFilter(new WheelGuard(qApp));
    qApp->setProperty("moonWheelGuard", true);
}

Canvas::Canvas(QWidget *parent) : QWidget(parent), open(new QPushButton(this)), demo(new QPushButton(this)) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAcceptDrops(true);
    settle.setSingleShot(true);
    settle.setInterval(150);
    connect(&settle,&QTimer::timeout,this,[this]{ prepareNextFrame=true; update(); });
    open->setObjectName("welcomeOpen");
    demo->setObjectName("welcomeDemo");
    for (auto button : {open, demo}) button->setCursor(Qt::PointingHandCursor);
    open->setStyleSheet(
        "QPushButton#welcomeOpen { background:#e9bc73; color:#171c24; border:1px solid #e9bc73;"
        " border-radius:7px; padding:0; font-size:14px; font-weight:600; }"
        "QPushButton#welcomeOpen:hover { background:#f8cf8b; }"
        "QPushButton#welcomeOpen:pressed { background:#d8a75a; }"
        "QPushButton#welcomeOpen:focus { border:2px solid #ffe5b6; }");
    demo->setStyleSheet(
        "QPushButton#welcomeDemo { background:#1c222b; color:#e4e8ed; border:1px solid #424b58;"
        " border-radius:7px; padding:0; font-size:14px; font-weight:500; }"
        "QPushButton#welcomeDemo:hover { background:#293240; }"
        "QPushButton#welcomeDemo:pressed { background:#141a22; }"
        "QPushButton#welcomeDemo:focus { border-color:#e9bc73; }");
    connect(open, &QPushButton::clicked, this, &Canvas::openRequested);
    connect(demo, &QPushButton::clicked, this, &Canvas::demoRequested);
    refresh();
}

Canvas::~Canvas() { cancelSharpening(); }

void Canvas::cancelSharpening() {
    prepareNextFrame=false;
    visibleText.clear();
    if (sharpening) {
        // A finished future can already have queued its completion for this view.
        sharpening->disconnect(this);
        sharpening->cancel();
        sharpening->deleteLater();
        sharpening=nullptr;
    }
}

void Canvas::setDocument(const Project *value, Scene *rendered) {
    gesture = Gesture::Idle;
    adjustingLayers = false;
    mode = Tool::Pan;
    selectedLabel.clear();
    dragKey.clear();
    beforeDrag.reset();
    stroke.clear();
    scrollTime.reset();
    settle.stop();
    cancelSharpening();
    maskOverlay = toolBackground = {};
    candidates.clear();
    anchorOffsets.clear();
    selected = suspect = -1;
    space = click = false;
    project = value;
    scene = rendered;
    fitToWindow(Navigation::Initial);
    refresh();
}

void Canvas::setAdjustingLayers(bool value) {
    adjustingLayers=value;
    // A slider can change the appearance of the map, never its viewport.
    // Keep the full photo and text cache, then redraw the exact card on release.
    if (!value) {
        toolBackground={};
        update();
    }
}

void Canvas::refresh(bool sceneChanged) {
    if (sceneChanged) {
        cancelSharpening();
        toolBackground = {};
        // A newly built scene can arrive with small caption images prepared
        // on its worker. Publish them now and refine only the visible ones.
        prepareNextFrame = ready() && showLabels && !settle.isActive() && scene->hasPreviews();
    }
    syncMasks(ready() ? project->json.value("recognition_mask").toObject().value("operations").toArray()
                      : QJsonArray{});
    if (!selectedLabel.isEmpty() && !selection()) selectedLabel.clear();
    if (!ready()) {
        open->setText(ui("打开照片", "Open photo"));
        demo->setText(ui("打开示例", "Open example"));
        layoutWelcome();
    }
    open->setVisible(!ready());
    demo->setVisible(!ready());
    updatePointer();
    update();
}

QRectF Canvas::photoRect() const {
    return ready() ? QRectF(QPointF(), project->image.size()) : QRectF();
}

bool Canvas::inside(QPointF pixel) const {
    return pixel.x() >= 0 && pixel.y() >= 0 &&
           pixel.x() < project->image.width() && pixel.y() < project->image.height();
}

QRectF Canvas::visiblePhotoRect() const {
    if (!ready()) return {};
    return QRectF(photoPoint({}), QSizeF(size())/zoom).intersected(photoRect());
}

void Canvas::centerOn(QPointF pixel) {
    if (!ready() || !inside(pixel)) return;
    fitting = click = false;
    origin = QRectF(rect()).center() - pixel*zoom;
    viewChanged(Navigation::Single);
}

QPointF Canvas::bounded(QPointF view) const {
    QPointF p = photoPoint(view);
    return {std::clamp(p.x(), 0., photoRect().width()), std::clamp(p.y(), 0., photoRect().height())};
}

void Canvas::fit() { fitToWindow(Navigation::Single); }

void Canvas::fitToWindow(Navigation action) {
    fitting = true;
    if (!ready()) return;
    const auto size = photoRect().size();
    zoom = std::min(std::max(1, width()-24)/size.width(), std::max(1, height()-24)/size.height());
    origin = QRectF(rect()).center() - photoRect().center()*zoom;
    viewChanged(action);
    emit zoomChanged(zoom);
}

void Canvas::actualSize() {
    if (!ready()) return;
    // Fit can already be exactly 100%. Lock 1:1 even if the scale won't change.
    fitting = false;
    zoomAt(QRectF(rect()).center(), 1, Navigation::Single);
}
void Canvas::zoomBy(double factor) { zoomAt(QRectF(rect()).center(), zoom*factor, Navigation::Continuous); }

Canvas::View Canvas::view() const {
    return {fitting, showLabels, showMask, zoom, photoPoint(QRectF(rect()).center())};
}

void Canvas::restoreView(const View &state) {
    showLabels=state.labels;
    showMask=state.mask;
    if (!ready() || state.fitting) { fitToWindow(Navigation::Initial); return; }
    fitting=false;
    zoom=state.zoom;
    origin=QRectF(rect()).center()-state.centre*zoom;
    viewChanged(Navigation::Initial);
    emit zoomChanged(zoom);
}

void Canvas::viewChanged(Navigation action) {
    // A single jump (Fit, 1:1 or a control point) can start work immediately.
    // Wait for the last event in a wheel, pan or resize gesture.
    cancelSharpening();
    click = false;
    if (action==Navigation::Continuous) settle.start();
    else {
        settle.stop();
        // An initial resize or restoration can precede the first paint.
        prepareNextFrame=showLabels && !scene->labels.isEmpty() &&
                         (action==Navigation::Single || scene->hasPreviews());
    }
    paintedMasks = 0;
    toolBackground = {};
    update();
}

void Canvas::zoomAt(QPointF view, double target, Navigation action) {
    if (!ready() || !std::isfinite(target) || target == zoom) return;
    if ((target <= .01 && target < zoom) || (target >= 30 && target > zoom)) return;
    if (moving()) finishMove(true);
    fitting = click = false;
    origin = view - photoPoint(view)*target;
    zoom = target;
    if (gesture == Gesture::Panning) {
        pressView = hoverView;
        initialPosition = origin;
    }
    viewChanged(action);
    emit zoomChanged(zoom);
}

void Canvas::resizeEvent(QResizeEvent *event) {
    if (!ready()) {
        layoutWelcome();
    } else if (fitting) {
        fitToWindow(event->oldSize().isValid() ? Navigation::Continuous : Navigation::Initial);
    } else if (event->oldSize().isValid()) {
        origin += QPointF(width()-event->oldSize().width(),height()-event->oldSize().height())/2;
        viewChanged(Navigation::Continuous);
    }
}

double Canvas::trackpadSteps(QWheelEvent *event) {
    if (!scrollTime || event->phase() == Qt::ScrollBegin || event->timestamp() - *scrollTime > 180)
        scrollPixels = 0;
    scrollTime = event->timestamp();
    QPointF delta = event->pixelDelta();
    if (delta.isNull()) delta = QPointF(event->angleDelta()) / 2;
    if (std::abs(delta.y()) <= std::abs(delta.x())) return 0;
    if (!scrollPixels) return delta.y()/120;
    // Suppress incidental touches, then integrate distance regardless of event rate.
    *scrollPixels += delta.y();
    if (std::abs(*scrollPixels) <= 12) return 0;
    const double distance = *scrollPixels;
    scrollPixels.reset();
    return (distance - std::copysign(12., distance))/120;
}

void Canvas::wheelEvent(QWheelEvent *event) {
    event->accept();
    if (event->phase() == Qt::ScrollEnd || event->phase() == Qt::ScrollMomentum) {
        scrollTime.reset();
        return;
    }
    const bool precise = event->phase() != Qt::NoScrollPhase ||
                         event->source() == Qt::MouseEventSynthesizedBySystem ||
                         (event->angleDelta().isNull() && !event->pixelDelta().isNull());
    if (!precise) scrollTime.reset();
    const double steps = precise ? trackpadSteps(event) : event->angleDelta().y()/120.;
    if (steps == 0) return;
    hoverView = event->position();
    zoomAt(hoverView, zoom*std::pow(1.2, steps), Navigation::Continuous);
}

void Canvas::setNavigationOnly(bool value) {
    if (navigating == value) return;
    if (value && (mode!=Tool::Pan || gesture!=Gesture::Idle || !selectedLabel.isEmpty())) setTool(Tool::Pan);
    navigating = value;
    updatePointer();
}

void Canvas::setTool(Tool value) {
    if (value == Tool::Info && (!interactiveLabels() ||
        std::none_of(scene->labels.cbegin(),scene->labels.cend(),[](const Label &label){return label.visible;}))) {
        emit message(ui("请先生成并显示地名标注。","Generate and show the feature labels first."));
        return;
    }
    if (moving()) finishMove(false);
    gesture = Gesture::Idle;
    selectedLabel.clear();
    click = space = false;
    const auto previous = mode;
    mode = value;
    if (!maskTool() && mode != Tool::Region) toolBackground = {};
    stroke.clear();
    if (mode != Tool::Pan) setFocus();
    updatePointer();
    update();
    if (previous != mode) emit toolChanged();
}

void Canvas::setBrushDiameter(double pixels) {
    brushRadius = std::clamp(pixels/2, .5, 4000.);
    update();
}

void Canvas::setShowLabels(bool value) {
    if (value == showLabels) return;
    showLabels = value;
    toolBackground = {};
    if (!value) {
        if (gesture==Gesture::Label) finishMove(false);
        selectedLabel.clear();
        cancelSharpening();
    } else if (ready() && !settle.isActive()) {
        prepareNextFrame=true;
    }
    if (!value && mode == Tool::Info) {
        setTool(Tool::Pan);
        emit cancelled();
    }
    update();
}
void Canvas::setShowMask(bool value) {
    if (value == showMask && (value || !maskTool())) return;
    showMask = value;
    if (!value) maskOverlay = {};
    if (!value && maskTool()) {
        setTool(Tool::Pan);
        emit cancelled();
    }
    update();
}
void Canvas::setShowAnchors(bool value) {
    if (showAnchors != value) { showAnchors = value; update(); }
}
void Canvas::setSuspectAnchor(int index) {
    if (suspect != index) { suspect = index; update(); }
}
void Canvas::setAnchorOffsets(const QList<QLineF> &lines) {
    if (lines!=anchorOffsets) { anchorOffsets=lines; update(); }
}
void Canvas::setShowCandidates(bool value) {
    if (showCandidates != value) { showCandidates = value; updatePointer(); update(); }
}
void Canvas::setCandidateOutlines(bool value) {
    if (value != candidateOutlines) { candidateOutlines = value; updatePointer(); update(); }
}
void Canvas::setCandidateNumbers(bool value) { candidateNumbers = value; update(); }
void Canvas::setCandidates(const QList<MNCandidate> &values) {
    if (mode == Tool::Repick) setTool(Tool::Pan);
    candidates = values;
    selectCandidate(0);
}
void Canvas::selectCandidate(int index) {
    if (mode == Tool::Repick && index != selected) {
        setTool(Tool::Pan);
        emit cancelled();
    }
    selected = index >= 0 && index < candidates.size() ? index : -1;
    updatePointer();
    update();
}

void Canvas::updatePointer() {
    if (!ready()) { unsetCursor(); return; }
    Qt::CursorShape shape = Qt::CrossCursor;
    if (moving() || gesture == Gesture::Panning) shape = Qt::ClosedHandCursor;
    else if (navigating || space) shape = Qt::OpenHandCursor;
    else if (mode==Tool::Pan)
        shape = hovering && candidateAt(hoverView)>=0 ? Qt::PointingHandCursor : Qt::OpenHandCursor;
    else if (mode == Tool::Info) shape = Qt::PointingHandCursor;
    if (cursor().shape()!=shape) setCursor(shape);
}

namespace {
// The welcome view is an illustrative LROC projection, independent of any project.
constexpr Geometry welcomeView{1,0,0, 0,1,0, 0,0,1, .8,.6,0, 384400};

double welcomeRadius(QSize size) {
    return std::clamp(std::min(size.width()*.19, (size.height()-248)*.36), 0., 157.);
}

const QImage &welcomeMoon() {
    static const QImage moon = [] {
        try {
            return atlas(welcomeView, 768);
        } catch (const std::exception &e) {
            qWarning("Moon illustration unavailable: %s", e.what());
            return QImage();
        }
    }();
    return moon;
}
} // namespace

void Canvas::layoutWelcome() {
    const int w = std::clamp((width()-32)/2, 1, 139);
    const int y = std::min(height()-48, qRound(height()*.5 + welcomeRadius(size()) + 52));
    open->setGeometry(width()/2-w-6, y, w, 39);
    demo->setGeometry(width()/2+6, y, w, 39);
}

void Canvas::paintWelcome(QPainter &p) const {
    const int titleY = open->y() - 94;
    const double r = welcomeRadius(size());
    const QPointF center(width()*.5, titleY-r-59);
    QFont f = font();
    if (r >= 36 && !welcomeMoon().isNull()) {
        p.save();
        p.translate(center);
        QRadialGradient glow(QPointF(), r*1.9);
        glow.setColorAt(0, QColor(53,65,80,135));
        glow.setColorAt(.55, QColor(49,60,76,60));
        glow.setColorAt(1, Qt::transparent);
        p.setPen(Qt::NoPen);
        p.setBrush(glow);
        p.drawEllipse(QPointF(), r*1.9, r*1.9);
        p.save();
        QPainterPath limb;
        limb.addEllipse(QPointF(), r, r);
        p.setClipPath(limb);
        const double d = r/.47;
        p.drawImage(QRectF(-d/2, -d/2, d, d), welcomeMoon());
        p.restore();
        p.setPen(QPen(QColor(225,223,206,55), .8));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(), r, r);
        p.setPen(QPen(QColor("#36404b"), .8));
        p.drawEllipse(QPointF(), r+12, r+12);
        for (int i=0; i<120; ++i) {
            const bool major = (i % 10 == 0);
            p.setPen(QPen(i%30==0 ? gold : QColor(105,119,137,major?210:120), major?1:.75));
            p.drawLine(QPointF(0,-r-12), QPointF(0,-r-(i%30==0 ? 24 : major ? 20 : 15)));
            p.rotate(3);
        }

        // Position the callouts with the same finite-distance projection as the editor.
        if (r>=85 && width() >= 2*r+314) {
            Camera camera;
            camera.g = welcomeView;
            f.setPixelSize(12);
            f.setLetterSpacing(QFont::AbsoluteSpacing, .35);
            p.setFont(f);
            auto callout = [&](double lat, double lon, int side, double dy, const QString &name) {
                auto uv = camera.model(surface(lat,lon));
                if (!uv) return;
                QPointF mark = *uv*r, bend(side*(r+25),dy*r);
                QPointF end = bend + QPointF(side*17,0);
                p.setPen(QPen(QColor(0,0,0,115), 2.4));
                p.drawLine(mark,bend);
                p.setPen(QPen(gold, .9));
                p.drawLine(mark,bend);
                p.drawLine(bend,end);
                p.setBrush(QColor("#15191e"));
                p.drawEllipse(mark, 3.5, 3.5);
                p.setPen(QColor("#d4d9df"));
                p.drawText(QRectF(end.x() + (side<0 ? -111 : 7), end.y()-10, 104, 20),
                           Qt::AlignVCenter | (side<0 ? Qt::AlignRight : Qt::AlignLeft), name);
            };
            callout(9.6209,-20.0786,-1,-.56,"Copernicus");
            callout(16.1774,59.1037,1,-.5,"Mare Crisium");
            callout(-43.2958,-11.2153,-1,.79,"Tycho");
        }
        p.restore();
    }
    f = font();
    f.setWeight(QFont::DemiBold);
    f.setPixelSize(29);
    p.setFont(f);
    p.setPen(QColor("#f1f0ec"));
    p.drawText(QRect(0,titleY,width(),40), Qt::AlignCenter, "MoonLabeler");
    f.setWeight(QFont::Normal);
    f.setPixelSize(14);
    p.setFont(f);
    p.setPen(QColor("#a8b3c3"));
    p.drawText(QRect(8,titleY+42,width()-16,40), Qt::AlignHCenter | Qt::TextWordWrap,
               ui("拖入月面照片或 .moonlabel 工程", "Drop a lunar photo or .moonlabel project here"));
}

// At fractional DPI the logical edge can bisect a device pixel. The opaque
// canvas must replace that pixel, not blend with stale contents.
static void fillCanvas(QPainter &p,const QRect &area) {
    p.setRenderHint(QPainter::Antialiasing,false);
    p.fillRect(area,QColor("#11151b"));
    p.setRenderHint(QPainter::Antialiasing);
}

void Canvas::paintEvent(QPaintEvent *event) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    if (!ready()) {
        fillCanvas(p,rect());
        paintWelcome(p);
        return;
    }
    // Rubber-banding and moving the brush only change the overlay. Keep the
    // composited photo at display size for the duration of the editing tool.
    const bool continuous = settle.isActive() || sharpening || prepareNextFrame;
    const auto pixels = size()*devicePixelRatioF();
    if (!continuous && (maskTool() || mode == Tool::Region) && qint64(pixels.width())*pixels.height() <= 16777216) {
        if (toolBackground.isNull() || toolBackground.size() != pixels ||
            toolBackground.devicePixelRatio() != devicePixelRatioF()) {
            toolBackground = QImage(pixels,QImage::Format_RGB32);
            if (!toolBackground.isNull()) {
                toolBackground.setDevicePixelRatio(devicePixelRatioF());
                QPainter cache(&toolBackground);
                cache.setRenderHints(p.renderHints());
                paintBackground(cache);
            }
        }
    } else toolBackground = {};
    if (toolBackground.isNull()) paintBackground(p);
    else p.drawImage(QPointF(),toolBackground);

    if (showMask && !masks.isEmpty()) {
        // prepareCaptions may have found everything cached. In that case
        // this paint is already the last frame, including on Retina displays.
        const auto ratio = settle.isActive() || sharpening ? 1. : devicePixelRatioF();
        if (maskOverlay.isNull() || maskOverlay.size() != size()*ratio ||
            maskOverlay.devicePixelRatio() != ratio || paintedMasks != masks.size())
            renderMask(ratio);
        p.drawImage(QPointF(), maskOverlay);
    }
    paintGuides(p);
    paintTool(p,event->rect());
}

void Canvas::paintBackground(QPainter &p) {
    fillCanvas(p,rect());
    const bool prepare=std::exchange(prepareNextFrame,false);
    const auto visible = visiblePhotoRect();
    if (visible.isEmpty()) return;
    p.save();
    p.translate(origin);
    p.scale(zoom,zoom);
    // clipBoundingRect() does not include the paint device's implicit clip.
    // Tell the scene which captions can reach the viewport, including AA edges.
    const double pad = 1/zoom;
    const auto view=visible.adjusted(-pad,-pad,pad,pad).intersected(photoRect());
    p.setClipRect(view);
    if (prepare && showLabels) {
        sharpening=scene->prepareCaptions(p.deviceTransform(),view,this,visibleText);
        if (sharpening) connect(sharpening,&QFutureWatcherBase::finished,this,[this,job=sharpening] {
            if (sharpening!=job) return;
            sharpening=nullptr;
            update();
        });
    }
    const bool motion = settle.isActive() || (moving() && hoverView!=pressView);
    scene->paint(p,showLabels,motion || sharpening || adjustingLayers,!motion);
    p.restore();
}

void Canvas::syncMasks(const QJsonArray &operations) {
    if (operations == maskOperations) return;
    // Decode photo-space paths only on edits. An append preserves both the
    // paths and the raster; replacing or undoing a painted stroke needs replay.
    qsizetype kept = 0;
    while (kept<operations.size() && kept<maskOperations.size() &&
           operations.at(kept)==maskOperations.at(kept)) ++kept;
    if (kept<paintedMasks) paintedMasks = 0;
    if (operations.isEmpty()) maskOverlay = {};
    masks.resize(kept);
    masks.reserve(operations.size());
    for (auto i=kept; i<operations.size(); ++i) {
        const auto op = operations.at(i).toObject();
        const auto kind = op.value("kind").toString();
        const auto points = op.value("points").toArray();
        auto &mask = masks.emplaceBack();
        mask.path.reserve(points.size());
        for (const auto &v : points) mask.path << point(v);
        mask.erase = kind=="erase";
        const double r = kind=="polygon" ? 0 : op.value("radius").toDouble();
        mask.radius = r;
        mask.bounds = mask.path.boundingRect().adjusted(-r,-r,r,r);
    }
    maskOperations = operations;
}

void Canvas::renderMask(qreal ratio) {
    // Keep the preview separate from the recognition raster. Displaying a disabled
    // mask and erasing over overlapping strokes must remain possible.
    const auto pixels = size()*ratio;
    if (maskOverlay.size() != pixels || maskOverlay.devicePixelRatio() != ratio) {
        maskOverlay = {};
        paintedMasks = 0;
    }
    const auto visible = visiblePhotoRect();
    const double pad = 2/zoom;
    const auto exposed = visible.adjusted(-pad,-pad,pad,pad);
    auto reaches = [&](const MaskStroke &mask) { return exposed.intersects(mask.bounds); };
    if (!paintedMasks && (visible.isEmpty() || std::none_of(masks.cbegin(),masks.cend(),reaches))) {
        maskOverlay = {};
        return;
    }
    if (maskOverlay.isNull()) {
        maskOverlay = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        if (maskOverlay.isNull()) return;
        maskOverlay.setDevicePixelRatio(ratio);
    }
    if (!paintedMasks) maskOverlay.fill(Qt::transparent);
    QPainter p(&maskOverlay);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(origin);
    p.scale(zoom,zoom);
    p.setClipRect(photoRect());
    for (; paintedMasks < masks.size(); ++paintedMasks) {
        const auto &mask = masks.at(paintedMasks);
        if (!reaches(mask)) continue;
        p.setCompositionMode(mask.erase ? QPainter::CompositionMode_Clear : QPainter::CompositionMode_Source);
        drawStroke(p,mask.path,mask.radius,QColor(255,60,65,98));
    }
}

void Canvas::paintGuides(QPainter &p) const {
    p.save();
    p.setClipRect(QRectF(origin, photoRect().size()*zoom));
    if (const auto *label = selection()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#88baf3"),1));
        p.drawRoundedRect(QRectF(viewPoint(label->bounds.topLeft()),label->bounds.size()*zoom),3,3);
        if (gesture == Gesture::Label) {
            // Art styles suppress these locators in the finished map.
            p.setPen(QPen(gold,1,Qt::DashLine));
            if (!label->leader.isNull())
                p.drawLine(viewPoint(label->leader.p1()),viewPoint(label->leader.p2()));
            p.drawEllipse(viewPoint(label->anchor),3,3);
            if (!label->rim.isEmpty()) {
                p.save();
                p.translate(origin);
                p.scale(zoom,zoom);
                p.setPen(QPen(gold,1/zoom,Qt::DashLine));
                p.drawPath(label->rim);
                p.restore();
            }
        }
    }
    const auto visible = QRectF(rect()).adjusted(-42,-26,12,26);
    if (showAnchors) {
        p.setPen(QPen(QColor("#ffb36b"),1.5,Qt::DashLine));
        for (const auto &line:anchorOffsets)
            p.drawLine(viewPoint(line.p1()),viewPoint(line.p2()));
        const auto anchors = project->anchors();
        for (int i = 0; i < anchors.size(); ++i) {
            const auto anchor = anchors.at(i).toObject();
            const auto center = viewPoint(point(anchor.value("pixel")));
            if (!visible.contains(center)) continue;
            const auto color = i == suspect ? QColor("#ffb36b") :
                               anchor.value("enabled").toBool(true) ? QColor("#92f3af") : QColor("#a7afb9");
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(color, i == suspect ? 2 : 1));
            p.drawEllipse(center, 8, 8);
            marker(p, center, color, i+1);
        }
    }
    if (reviewing()) {
        auto draw = [&](int index) {
            const auto &c = candidates.at(index);
            const QPointF center = viewPoint({c.x,c.y});
            const bool active = index == selected;
            const auto color = active ? gold : QColor("#79c8cf");
            if ((active || candidateOutlines) && c.method != 4) {
                const auto r = std::max(c.major,c.minor)*zoom;
                if (visible.adjusted(-r,-r,r,r).contains(center)) {
                    p.save();
                    p.translate(center);
                    p.rotate(c.angle);
                    p.setBrush(Qt::NoBrush);
                    p.setPen(QPen(color,active ? 1.8 : 1.));
                    p.drawEllipse(QPointF(),c.major*zoom,c.minor*zoom);
                    p.restore();
                }
            }
            if (visible.contains(center)) marker(p,center,color,active || candidateNumbers ? index+1 : 0);
        };
        for (int i=0; i<candidates.size(); ++i) if (i != selected) draw(i);
        if (selected >= 0) draw(selected);
    }
    p.restore();
}

void Canvas::paintTool(QPainter &p, QRectF dirty) const {
    if (gesture == Gesture::Region) {
        const auto area = QRectF(viewPoint(initialPosition),viewPoint(bounded(hoverView))).normalized();
        p.save();
        p.setPen(QPen(gold,1.5,Qt::DashLine));
        p.setBrush(QColor(233,188,115,36));
        p.drawRect(area);
        p.restore();
        return;
    }
    if (!maskTool() || space || gesture==Gesture::Panning) return;
    p.save();
    p.translate(origin);
    p.scale(zoom,zoom);
    p.setClipRect(photoRect());
    const QPointF cursor = gesture==Gesture::Brush ? bounded(hoverView) : photoPoint(hoverView);
    if (brush()) {
        const double pad = 2/zoom;
        const auto exposed = QRectF(photoPoint(dirty.topLeft()),photoPoint(dirty.bottomRight()))
                             .adjusted(-pad,-pad,pad,pad);
        drawStroke(p,stroke,brushRadius,mode == Tool::Erase ? QColor(255,255,255,100) : QColor(255,60,65,98),exposed);
        if (hovering) {
            p.setBrush(Qt::NoBrush);
            for (int width : {3,1}) {
                p.setPen(QPen(width == 3 ? QColor(0,0,0,170) : QColor(Qt::white), width/zoom));
                p.drawEllipse(cursor,brushRadius,brushRadius);
            }
        }
    } else if (!stroke.isEmpty()) {
        QPolygonF path = stroke;
        if (hovering) path << bounded(hoverView);
        p.setPen(QPen(gold,1/zoom));
        p.setBrush(QColor(255,60,65,98));
        p.drawPolygon(path);
        p.setBrush(gold);
        for (const auto &pos : stroke) p.drawEllipse(pos,3/zoom,3/zoom);
    }
    p.restore();
}

bool Canvas::interactiveLabels() const {
    return ready() && !navigating && showLabels && project->style().value("label_opacity").toDouble(1)>0;
}

const Label *Canvas::selection() const {
    if (selectedLabel.isEmpty() || !interactiveLabels()) return nullptr;
    for (const auto &label : std::as_const(scene->labels))
        if (label.visible && label.id==selectedLabel) return &label;
    return nullptr;
}

QString Canvas::labelAt(QPointF view) const {
    return interactiveLabels() && inside(photoPoint(view))
        ? scene->hit(photoPoint(view)) : QString();
}

bool Canvas::onOverview(QPointF pixel) const {
    const auto box = scene->map.overviewRect();
    if (!box.contains(pixel)) return false;
    QPainterPath card;
    card.addRoundedRect(1,1,318,364,12,12);
    return card.contains((pixel-box.topLeft())*(320/box.width()));
}

bool Canvas::beginMove(QPointF pixel) {
    // Hit-test in paint order. The overview covers labels, and labels cover
    // the legend. Transparent corners of the overview pass through.
    const bool overview = onOverview(pixel);
    if (!overview) {
        selectedLabel = labelAt(pressView);
        if (const auto *label = selection()) {
            gesture = Gesture::Label;
            dragKey = selectedLabel;
            initialPosition = label->position;
            beforeDrag = std::make_unique<Label>(*label);
            return true;
        }
    }
    const auto box = overview ? scene->map.overviewRect() : scene->map.legendRect();
    if (!box.contains(pixel)) return false;
    gesture = Gesture::Decoration;
    dragKey = overview ? QStringLiteral("overview_position") : QStringLiteral("legend_position");
    initialPosition = box.topLeft();
    return true;
}

void Canvas::dragTo(QPointF view) {
    const QPointF topLeft = initialPosition + (view - pressView)/zoom;
    if (gesture == Gesture::Decoration) scene->map.moveDecoration(dragKey,topLeft);
    else scene->move(dragKey,topLeft);
    update();
}

void Canvas::finishMove(bool commit) {
    if (!moving()) return;
    const bool labelDrag = gesture == Gesture::Label;
    gesture = Gesture::Idle;
    const auto key = std::exchange(dragKey, QString());
    QPointF finalPosition = initialPosition;
    if (labelDrag) {
        if (!commit) selectedLabel.clear();
        for (auto &label : scene->labels) {
            if (label.id != key) continue;
            finalPosition = label.position;
            if (!commit || finalPosition == initialPosition) {
                label = *beforeDrag;
                if (finalPosition != initialPosition) scene->updateGridCaptions();
            }
            break;
        }
        beforeDrag.reset();
    } else {
        finalPosition = (key == "legend_position" ? scene->map.legendRect() : scene->map.overviewRect()).topLeft();
        if (!commit) scene->map.moveDecoration(key,initialPosition);
    }
    updatePointer();
    update();
    // Exactly one undo step for a drag. Only the window changes the project.
    if (!commit || finalPosition == initialPosition) return;
    if (labelDrag) emit labelMoved(key,finalPosition);
    else emit decorationMoved(key,finalPosition);
}

int Canvas::candidateAt(QPointF view) const {
    if (!reviewing() || candidates.isEmpty() || !inside(photoPoint(view))) return -1;
    int best = -1;
    double distance2 = 12*12, edgeDistance = 5;
    int edge = -1;
    for (int i=0; i<candidates.size(); ++i) {
        const auto &c = candidates.at(i);
        const auto delta = view-viewPoint({c.x,c.y});
        const double d2 = QPointF::dotProduct(delta,delta);
        if (d2 < distance2) {
            distance2 = d2;
            best = i;
        }
        if (best >= 0 || (!candidateOutlines && i != selected) || c.method == 4 ||
            c.major <= 0 || c.minor <= 0) continue;
        const double outer = std::max(c.major,c.minor)*zoom+edgeDistance;
        const double inner = std::max(0.,std::min(c.major,c.minor)*zoom-edgeDistance);
        if (d2>outer*outer || d2<inner*inner) continue;
        // Check the displayed ellipse in its own coordinate frame. Use a
        // constant screen-space tolerance at every zoom, even for small rims.
        const auto v = QTransform().rotate(-c.angle).map(delta);
        const auto r = std::hypot(v.x()/c.major,v.y()/c.minor)/zoom;
        const auto d = std::sqrt(d2);
        const auto error = std::abs(d-d/r);
        if (error < edgeDistance) {
            edgeDistance = error;
            edge = i;
        }
    }
    return best >= 0 ? best : edge;
}

void Canvas::labelMenu(QString id, QPoint global) {
    auto menu = new QMenu(this);
    connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);
    menu->addAction(ui("查看地形介绍","Feature details"), this, [this,id]{ emit detailsRequested(id); });
    menu->addAction(ui("修改文字","Edit text"), this, [this,id]{ emit renameRequested(id); });
    menu->addAction(ui("隐藏标注","Hide label"), this, [this,id]{ emit hideRequested(id); });
    menu->popup(global);
}

void Canvas::updateBrush(QPointF previousHover) {
    const double r = brushRadius*zoom + 3; // include the cursor outline and AA
    auto footprint = [r](QPointF p) { return QRectF(p.x()-r,p.y()-r,2*r,2*r); };
    auto dirty = footprint(previousHover).united(footprint(hoverView));
    // The last accepted sample may precede several sub-two-pixel moves.
    if (!stroke.isEmpty()) dirty |= footprint(viewPoint(stroke.constLast()));
    update(dirty.intersected(QRectF(rect())).toAlignedRect());
}

void Canvas::appendPoint(QPointF view, bool final) {
    QPointF next = bounded(view);
    if (!stroke.isEmpty()) {
        if (next == stroke.back()) return;
        if (!final && QLineF(next,stroke.back()).length()*zoom < 2) return;
    }
    if (stroke.size() >= 2048) {
        if (mode == Tool::Polygon) {
            emit message(ui("多边形最多可有 2048 个顶点。","A polygon can have up to 2048 vertices."));
            return;
        }
        // Simplify freehand input in place without losing its start or end.
        for (int i=1; i<1024; ++i) stroke[i] = stroke[2*i];
        stroke.resize(1024);
        update(); // earlier segments changed too
    }
    stroke << next;
    if (mode == Tool::Polygon) update();
}

void Canvas::commitStroke() {
    if (stroke.isEmpty() || (mode == Tool::Polygon && stroke.size()<3)) return;
    auto count = stroke.size();
    for (const auto &mask : std::as_const(masks)) count += mask.path.size();
    if (masks.size() >= 128 || count > 16384) {
        stroke.clear();
        update();
        emit message(ui("排除区域已达到工程上限，请先撤销或清空。","Mask limit reached. Undo or clear strokes first."));
        return;
    }
    QJsonArray points;
    for (auto p : std::as_const(stroke)) points.append(pair(p));
    QJsonObject operation{{"points",points}};
    if (mode == Tool::Polygon) {
        operation["kind"] = "polygon";
    } else {
        operation["kind"] = mode == Tool::Erase ? "erase" : "paint";
        operation["radius"] = brushRadius;
    }
    stroke.clear();
    update();
    emit maskAdded(operation);
}

void Canvas::mousePressEvent(QMouseEvent *event) {
    if (!ready()) return;
    event->accept();
    if (gesture != Gesture::Idle) { click=false; return; }
    setFocus(Qt::MouseFocusReason);
    pressButton = event->button();
    click = !navigating;
    const auto previousHover = hovering ? hoverView : event->position();
    hovering = true;
    hoverView = pressView = event->position();
    const auto pixel = photoPoint(pressView);
    if (event->button() == Qt::RightButton) {
        if (mode == Tool::Polygon) commitStroke();
        else if (!navigating && (mode == Tool::Pan || mode == Tool::Info)) gesture = Gesture::Menu;
        return;
    }
    if (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton) return;
    if (pressButton==Qt::LeftButton && !space && !selectedLabel.isEmpty()) {
        selectedLabel.clear();
        update();
    }
    if (!space && pressButton==Qt::LeftButton && !inside(pixel) &&
        (mode==Tool::Pick || mode==Tool::Repick)) return;
    if (!navigating && !space && event->button() == Qt::LeftButton && inside(pixel)) {
        if (mode == Tool::Pick || mode == Tool::Repick) {
            const auto action = mode;
            const int index = selected;
            setTool(Tool::Pan);
            if (action == Tool::Pick) emit picked(pixel);
            else if (index >= 0) emit candidateRepicked(index,pixel);
            return;
        }
        if (mode == Tool::Region) {
            gesture = Gesture::Region;
            initialPosition = pixel;
            update();
            return;
        }
        if (mode == Tool::Polygon) {
            if (stroke.size() >= 3 && QLineF(stroke.front(),pixel).length()*zoom <= 7) commitStroke();
            else appendPoint(pressView,true);
            return;
        }
        if (brush()) {
            gesture = Gesture::Brush;
            updateBrush(previousHover);
            appendPoint(pressView);
            return;
        }
        // Qt maps ControlModifier to Command on macOS and Ctrl on Windows.
        if (event->modifiers().testFlag(Qt::ControlModifier) && beginMove(pixel)) {
            updatePointer();
            update();
            return;
        }
    }
    if (space || event->button() == Qt::MiddleButton ||
        (mode == Tool::Info && event->modifiers() != Qt::NoModifier)) click = false;
    gesture = Gesture::Panning;
    initialPosition = origin;
    updatePointer();
}

void Canvas::mouseMoveEvent(QMouseEvent *event) {
    if (!ready()) return;
    const auto previousHover = hovering || moving() ? hoverView : event->position();
    hoverView = event->position();
    hovering = true;
    const auto delta = hoverView - pressView;
    if (delta.manhattanLength() >= QApplication::startDragDistance()) click = false;
    if (moving()) {
        if (event->modifiers().testFlag(Qt::ControlModifier) && event->buttons().testFlag(Qt::LeftButton)) {
            if (previousHover!=hoverView) dragTo(hoverView);
        } else {
            finishMove(true);
        }
    } else if (gesture != Gesture::Idle && !event->buttons().testFlag(pressButton)) {
        // A release can be lost when another window steals the mouse grab.
        if (gesture == Gesture::Brush) stroke.clear();
        gesture = Gesture::Idle;
        click = false;
        updatePointer();
        update();
    } else if (gesture == Gesture::Panning && !click) {
        fitting = false;
        origin = initialPosition + delta;
        viewChanged(Navigation::Continuous);
    } else if (gesture == Gesture::Brush || (gesture == Gesture::Idle && brush())) {
        updateBrush(previousHover);
        if (gesture == Gesture::Brush) appendPoint(hoverView);
    } else if (maskTool() || gesture == Gesture::Region) {
        update();
    } else if (gesture==Gesture::Idle && mode==Tool::Pan && showCandidates && !candidates.isEmpty()) {
        updatePointer();
    }
}

void Canvas::mouseReleaseEvent(QMouseEvent *event) {
    if (!ready() || gesture == Gesture::Idle) return;
    if (event->button() != pressButton) { click=false; return; }
    if (moving()) {
        finishMove(true);
        return;
    }
    const auto previous = gesture;
    const auto view = event->position();
    hoverView = view;
    gesture = Gesture::Idle;
    updatePointer();
    if (previous == Gesture::Region) {
        const auto area = QRectF(initialPosition,bounded(view)).normalized();
        if (area.width() < 1 || area.height() < 1) {
            update();
            emit message(ui("拖动框选找坑区域，Esc 取消。","Drag to search an area. Esc cancels."));
            return;
        }
        setTool(Tool::Pan);
        emit regionPicked(area);
        return;
    }
    if (previous == Gesture::Brush) {
        appendPoint(view, true);
        commitStroke();
        return;
    }
    if (!click || (view-pressView).manhattanLength() >= QApplication::startDragDistance()) return;
    if (previous == Gesture::Menu || (previous == Gesture::Panning && mode == Tool::Info)) {
        const QString id = labelAt(view);
        if (id.isEmpty() || id != labelAt(pressView)) return;
        if (previous == Gesture::Menu) labelMenu(id,event->globalPosition().toPoint());
        else if (event->modifiers() == Qt::NoModifier) emit detailsRequested(id);
    } else if (previous == Gesture::Panning && mode == Tool::Pan) {
        const int index = candidateAt(view);
        if (index >= 0 && index == candidateAt(pressView)) {
            selectCandidate(index);
            emit candidateSelected(index);
        }
    }
}

void Canvas::mouseDoubleClickEvent(QMouseEvent *event) {
    if (!ready() || navigating || event->button() != Qt::LeftButton || space) return;
    if (mode == Tool::Polygon) {
        if (photoRect().contains(photoPoint(event->position()))) appendPoint(event->position());
        commitStroke();
    } else if (mode == Tool::Pan && candidateAt(event->position()) < 0 &&
               !onOverview(photoPoint(event->position()))) {
        const auto id = labelAt(event->position());
        if (!id.isEmpty()) emit renameRequested(id);
    }
}

bool Canvas::event(QEvent *event) {
    if (event->type() == QEvent::ToolTip && ready() && !navigating && !space &&
        mode == Tool::Pan && gesture == Gesture::Idle) {
        auto *help = static_cast<QHelpEvent *>(event);
        const int index = candidateAt(help->pos());
        const auto pixel = photoPoint(help->pos());
        QString tip;
        if (index >= 0) {
            const auto &c = candidates.at(index);
            tip=ui("候选 %1 · 中心 (%2, %3)\n点击选中，请核对坑缘和地名。",
                "Candidate %1 · center (%2, %3)\nClick to select. Check the rim and name.")
                .arg(index+1).arg(c.x,0,'f',1).arg(c.y,0,'f',1);
        } else if (onOverview(pixel)) {
            tip=ui("按住 %1 拖动照片区域示意图","Hold %1 to drag the overview.").arg(dragModifier);
        } else if (!labelAt(help->pos()).isEmpty()) {
            tip=ui("按住 %1 拖动地名，双击改名，右键查看地形介绍。\n选中后按退格键隐藏。",
                   "Hold %1 to drag a label. Double-click to rename or right-click for details.\n"
                   "Press Backspace to hide the selected label.").arg(dragModifier);
        } else if (scene->map.legendRect().contains(pixel)) {
            tip=ui("按住 %1 拖动图例","Hold %1 to drag the legend.").arg(dragModifier);
        }
        if (!tip.isEmpty()) {
            QToolTip::showText(help->globalPos(),tip,this);
            return true;
        }
    }
    if (event->type() == QEvent::ShortcutOverride && ready()) {
        const auto *pressed = static_cast<QKeyEvent *>(event);
        const auto key = pressed->key();
        if ((key == Qt::Key_Escape && (gesture != Gesture::Idle || mode != Tool::Pan || selection())) ||
            (key == Qt::Key_Backspace && pressed->modifiers()==Qt::NoModifier && selection()) ||
            (mode == Tool::Polygon && (key == Qt::Key_Enter || key == Qt::Key_Return || key == Qt::Key_Backspace))) {
            event->accept();
            return true;
        }
    }
    return QWidget::event(event);
}

bool Canvas::panByKey(int key) {
    // Match the keyboard scrolling of the original graphics view. A fitted
    // image has no scroll range, and unrelated keys pass through to QWidget.
    if (!ready() || gesture!=Gesture::Idle) return false;
    QPointF next = origin;
    const QSizeF extent = photoRect().size()*zoom;
    if (key==Qt::Key_Left || key==Qt::Key_Right) {
        if (extent.width()<=width()) return false;
        const int step = std::max(1,width()/20);
        next.setX(std::clamp(origin.x()+(key==Qt::Key_Left ? step : -step),width()-extent.width(),0.));
    } else if (key==Qt::Key_Up || key==Qt::Key_Down || key==Qt::Key_PageUp || key==Qt::Key_PageDown) {
        if (extent.height()<=height()) return false;
        const int step = key==Qt::Key_PageUp || key==Qt::Key_PageDown ? height() : std::max(1,height()/20);
        const bool up = key==Qt::Key_Up || key==Qt::Key_PageUp;
        next.setY(std::clamp(origin.y()+(up ? step : -step),height()-extent.height(),0.));
    } else return false;
    if (origin!=next) {
        origin=next;
        fitting=false;
        viewChanged(Navigation::Continuous);
    }
    return true;
}

void Canvas::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape && ready()) {
        if (moving()) {
            finishMove(false);
        } else if (!stroke.isEmpty()) {
            gesture = Gesture::Idle;
            stroke.clear();
            update();
        } else {
            setTool(Tool::Pan);
            emit cancelled();
        }
    } else if (event->key() == Qt::Key_Space) {
        if (gesture==Gesture::Brush || event->isAutoRepeat()) return;
        space = true;
        updatePointer();
        update();
    } else if (mode == Tool::Polygon && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        commitStroke();
    } else if (mode == Tool::Polygon && event->key() == Qt::Key_Backspace) {
        if (!stroke.isEmpty()) stroke.removeLast();
        update();
    } else if (event->key()==Qt::Key_Backspace && event->modifiers()==Qt::NoModifier &&
               gesture==Gesture::Idle && selection()) {
        const auto id=std::exchange(selectedLabel,QString());
        update();
        emit hideRequested(id);
    } else if (event->modifiers()==Qt::NoModifier && panByKey(event->key())) {
        event->accept();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void Canvas::keyReleaseEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Control) {
        finishMove(true);
    } else if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        space = false;
        updatePointer();
        update();
    } else {
        QWidget::keyReleaseEvent(event);
    }
}

void Canvas::focusOutEvent(QFocusEvent *event) {
    finishMove(true);
    if (gesture == Gesture::Brush) stroke.clear();
    gesture = Gesture::Idle;
    space = click = false;
    updatePointer();
    update();
    QWidget::focusOutEvent(event);
}

void Canvas::leaveEvent(QEvent *) {
    hovering = false;
    updatePointer();
    if (brush() || mode == Tool::Polygon) update();
}

void Canvas::dragEnterEvent(QDragEnterEvent *event) {
    const auto urls = event->mimeData()->urls();
    if (!urls.isEmpty() && urls.front().isLocalFile()) event->acceptProposedAction();
}

void Canvas::dropEvent(QDropEvent *event) {
    const auto urls = event->mimeData()->urls();
    if (!urls.isEmpty() && urls.front().isLocalFile()) {
        event->acceptProposedAction();
        emit fileDropped(urls.front().toLocalFile());
    }
}

} // namespace moon
